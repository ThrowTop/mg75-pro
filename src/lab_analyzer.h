#pragma once

#include "keymap.h"
#include "mg75.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <format>
#include <numeric>
#include <string>
#include <vector>

namespace mg75 {

struct LabEventLine {
    std::uint64_t id = 0;
    std::string text;
    std::uint8_t tone = 0; // 0=secondary, 1=green (intent/active), 2=purple (socd), 3=orange (warn/direct)

    bool operator==(const LabEventLine&) const = default;
};

struct LabSnapshot {
    double pollHz = 0.0;

    // Velocity & Intent verifier
    std::size_t focusKeyIdx = 46;
    double liveVelMmS = 0.0;
    double peakVelMmS = 0.0;
    double peakEarlyVelMmS = 0.0; // 100..600 um zone
    int intentEarlyCount = 0;
    int normalFallbackCount = 0;
    int rtRepressCount = 0;
    int intentSlowCount = 0; // fired early although the host saw a press well below the velocity gate
    int intentMinUm = 0;
    int intentMedUm = 0;
    int intentMaxUm = 0;
    int normalMedUm = 0;
    std::vector<LabEventLine> intentEvents;

    // Firmware trigger report (cmd 0x1E, App V1.1.10+): the keyboard's own verdict per press
    bool fwReportActive = false;
    int fwNormalCount = 0;
    int fwIntentCount = 0;
    int fwRtCount = 0;
    int fwRtFastCount = 0;
    int fwIntentSlowCount = 0; // reported as Intent with a reported speed below the key's gate
    int fwIntentMedUm = 0;
    int fwNormalMedUm = 0;
    std::vector<LabEventLine> fwEvents;

    // SOCD overlap & transition analyzer
    std::size_t socdKeyAIdx = 46;
    std::size_t socdKeyBIdx = 48;
    int overlapFlips = 0;
    int directFlips = 0;
    int neutralGaps = 0;
    int longDualHolds = 0;
    double ovMinMs = 0.0;
    double ovMedMs = 0.0;
    double ovMeanMs = 0.0;
    double ovMaxMs = 0.0;
    double ovStdevMs = 0.0;
    // 20 bins of 0.5 ms (0.0..10.0 ms, last bin catches >= 9.5 ms)
    std::array<int, 20> ovHistBins{};
    std::vector<LabEventLine> socdEvents;

    bool operator==(const LabSnapshot&) const = default;
};

// Stateful high-resolution analyzer driven directly on LiveMonitor's worker thread
// (~500-800 Hz USB HS telemetry + steady_clock timestamps).
class LabAnalyzer {
public:
    LabAnalyzer() {
        wasAtRest_.fill(true);
    }

    void configure(std::size_t focusKey, std::size_t socdA, std::size_t socdB,
        const std::array<KeyConfig, keyCount>& keys) {
        focusKey_ = focusKey < keyCount ? focusKey : 46;
        if (socdA != socdA_ || socdB != socdB_) {
            socdA_ = socdA < keyCount ? socdA : 46;
            socdB_ = socdB < keyCount ? socdB : 48;
            hasPrevPair_ = false;
            prevState_ = 0;
            prev2State_ = 0;
            hasPrev2_ = false;
            rawKeyDown_.fill(false);
        }
        keyConfigs_ = keys;
    }

    void resetStats() {
        peakVel_ = 0.0;
        peakEarlyVel_ = 0.0;
        liveVel_ = 0.0;
        intentEarlyCount_ = 0;
        normalFallbackCount_ = 0;
        rtRepressCount_ = 0;
        intentSlowCount_ = 0;
        intentDepths_.clear();
        normalDepths_.clear();
        intentEvents_.clear();

        fwNormalCount_ = 0;
        fwIntentCount_ = 0;
        fwRtCount_ = 0;
        fwRtFastCount_ = 0;
        fwIntentSlowCount_ = 0;
        fwIntentDepths_.clear();
        fwNormalDepths_.clear();
        fwEvents_.clear();

        overlapFlips_ = 0;
        directFlips_ = 0;
        neutralGaps_ = 0;
        longDualHolds_ = 0;
        microOverlaps_.clear();
        ovHist_.fill(0);
        socdEvents_.clear();
        hasPrevPair_ = false;
        hasPrev2_ = false;
        rawKeyDown_.fill(false);
        dirty_ = true;
    }

    // Feed a kernel WM_INPUT (Raw Input) keyboard event at full 8 kHz (0.125 ms) resolution.
    // Returns true if an SOCD flip/gap/hold was recorded.
    bool feedRawKeyEvent(double tMs, std::size_t keyIdx, bool isDown) {
        if (keyIdx != socdA_ && keyIdx != socdB_)
            return false;
        if (rawKeyDown_[keyIdx] == isDown)
            return false; // ignore OS auto-repeat
        rawKeyDown_[keyIdx] = isDown;

        if (tStartMs_ <= 0.0)
            tStartMs_ = tMs;
        const double relS = (tMs - tStartMs_) / 1000.0;
        const std::uint8_t curPair =
            static_cast<std::uint8_t>((rawKeyDown_[socdA_] ? 1u : 0u) | (rawKeyDown_[socdB_] ? 2u : 0u));
        return processSocdPairState(tMs, relS, curPair);
    }

    // Feed one telemetry sample with steady_clock milliseconds `tMs`. Returns true if
    // any summary metric or event list changed.
    bool feed(double tMs, const TelemetryFrame& f) {
        bool changed = dirty_;
        dirty_ = false;

        // 1. Sample rate tracking (rolling 0.5 s window)
        if (rateWindowStartMs_ <= 0.0)
            rateWindowStartMs_ = tMs;
        ++rateSamples_;
        const double rateDt = tMs - rateWindowStartMs_;
        if (rateDt >= 500.0) {
            const double hz = (rateSamples_ * 1000.0) / rateDt;
            if (std::abs(hz - pollHz_) > 3.0) {
                pollHz_ = hz;
                changed = true;
            }
            rateWindowStartMs_ = tMs;
            rateSamples_ = 0;
        }

        if (tStartMs_ <= 0.0)
            tStartMs_ = tMs;
        const double relS = (tMs - tStartMs_) / 1000.0;

        // 2. Per-key velocity & Intent Trigger actuation classification
        for (std::size_t i = 0; i < keyCount; ++i) {
            if (!keymap[i].configurable)
                continue;
            const std::uint16_t depth = f.depthUm[i];
            const bool phys = (f.pressState[i] != 0 && f.pressState[i] != 0x0B);

            // Append to per-key 16-sample depth history
            auto& h = hist_[i];
            h.samples[h.head] = {tMs, depth};
            h.head = (h.head + 1) & 15u;
            if (h.count < 16)
                ++h.count;

            // Compute ~2.0-5.0 ms downward velocity for focus key (or on actuation edge)
            const bool rising = phys && !prevPhys_[i];
            if (i == focusKey_ || rising) {
                double vEst = 0.0;
                for (std::size_t back = 1; back < h.count; ++back) {
                    const std::size_t idx = (h.head + 16u - 1u - back) & 15u;
                    const double dt = tMs - h.samples[idx].tMs;
                    if (dt >= 2.0) {
                        vEst = (double(depth) - double(h.samples[idx].depthUm)) / dt; // um/ms == mm/s
                        break;
                    }
                }
                if (i == focusKey_) {
                    const double clampedV = std::max(0.0, vEst);
                    if (std::abs(clampedV - liveVel_) >= 2.0 || (clampedV == 0.0 && liveVel_ != 0.0)) {
                        liveVel_ = clampedV;
                        changed = true;
                    }
                    if (clampedV > peakVel_) {
                        peakVel_ = clampedV;
                        changed = true;
                    }
                    if (depth >= 100 && depth <= 600 && clampedV > peakEarlyVel_) {
                        peakEarlyVel_ = clampedV;
                        changed = true;
                    }
                }
                // The host Intent guess only runs without the firmware trigger report, which
                // replaces it (cmd 0x1E, App V1.1.10+).
                if (rising && !fwReportActive_) {
                    const auto& kc = keyConfigs_[i];
                    const int actUm = int(kc.actUm);
                    std::string tag;
                    std::uint8_t tone = 0;
                    if (!wasAtRest_[i]) {
                        ++rtRepressCount_;
                        tag = "RT RE-PRESS";
                        tone = 3;
                    } else if (int(depth) < actUm - 150) {
                        // Fired well above the actuation point: only Intent should do that, and only
                        // when the press was at least as fast as the gate. The host speed comes from
                        // ~500 Hz filtered depth, so allow a 2x margin before calling it wrong.
                        const double savedMm = (actUm - int(depth)) / 1000.0;
                        const int gate = kc.intentVThresh();
                        if (kc.intentEnabled() && std::max(0.0, vEst) * 2.0 >= gate) {
                            ++intentEarlyCount_;
                            intentDepths_.push_back(int(depth));
                            tag = std::format("INTENT EARLY (-{:.2f} mm)", savedMm);
                            tone = 1;
                        } else {
                            ++intentSlowCount_;
                            tag = kc.intentEnabled()
                                ? std::format("EARLY BUT SLOW (-{:.2f} mm, gate {} mm/s) — unexpected", savedMm, gate)
                                : std::format("EARLY, INTENT OFF (-{:.2f} mm) — unexpected", savedMm);
                            tone = 3;
                        }
                    } else {
                        ++normalFallbackCount_;
                        normalDepths_.push_back(int(depth));
                        tag = std::format("NORMAL (~{:.2f} mm)", actUm / 1000.0);
                        tone = 0;
                    }
                    pushEvent(intentEvents_,
                        std::format("t={:6.2f}s  [{:<5s}] @ {:.2f} mm ({:4d} um)  v~{:4.0f} mm/s  -> {}", relS,
                            keymap[i].name, depth / 1000.0, int(depth), std::max(0.0, vEst), tag),
                        tone);
                    wasAtRest_[i] = false;
                    changed = true;
                }
            }

            if (depth == 0 && !phys)
                wasAtRest_[i] = true;
            prevPhys_[i] = phys;
        }

        // 3. SOCD pair transitions are fed at true 8 kHz via feedRawKeyEvent (WM_INPUT);
        //    only fall back to polled osPressed if Raw Input is unavailable.
        if (!useRawInputForSocd_) {
            const std::uint8_t curPair =
                static_cast<std::uint8_t>((f.osPressed[socdA_] ? 1u : 0u) | (f.osPressed[socdB_] ? 2u : 0u));
            if (processSocdPairState(tMs, relS, curPair))
                changed = true;
        }

        return changed;
    }

    void setRawInputActive(bool active) { useRawInputForSocd_ = active; }

    void setTriggerReportActive(bool active) {
        if (fwReportActive_ != active) {
            fwReportActive_ = active;
            dirty_ = true;
        }
    }

    // One firmware trigger-report entry (cmd 0x1E), oldest first. Its speed is measured by
    // the firmware itself, so an Intent entry below the key's gate is not host polling error.
    // It is counted apart. On App V1.1.10 the reported speed is re-measured one scan after the
    // trigger, so such an entry is usually a logging artifact; from App V1.1.11 Intent/rt_fast
    // entries carry the confirming check's speed and one below the gate is a real anomaly
    // (docs/firmware-contract.md §2, "cmd 0x1E Intent below its gate answer"). The Lab view
    // explains which applies.
    void feedTrigger(double tMs, const TriggerEntry& e) {
        if (tStartMs_ <= 0.0)
            tStartMs_ = tMs;
        const double relS = (tMs - tStartMs_) / 1000.0;
        const auto idx = findKeyByMatrix(e.row, e.col);
        const char* name = idx ? keymap[*idx].name : "?";
        const KeyConfig kc = idx ? keyConfigs_[*idx] : KeyConfig{};
        std::string tag;
        std::uint8_t tone = 0;
        switch (TriggerReason(e.reason)) {
        case TriggerReason::Normal:
            ++fwNormalCount_;
            fwNormalDepths_.push_back(e.rawUm);
            tag = "normal";
            break;
        case TriggerReason::Intent: {
            const int gate = kc.intentVThresh();
            if (kc.intentEnabled() && e.vMmS < gate) {
                ++fwIntentSlowCount_;
                tag = std::format("INTENT, REPORTED v < GATE {} mm/s — check", gate);
                tone = 3;
            } else {
                ++fwIntentCount_;
                fwIntentDepths_.push_back(e.rawUm);
                tag = "intent";
                tone = 1;
            }
            break;
        }
        case TriggerReason::Rt:
            ++fwRtCount_;
            tag = "rt";
            break;
        case TriggerReason::RtFast:
            ++fwRtFastCount_;
            tag = "rt_fast";
            break;
        default:
            tag = std::format("reason {}", int(e.reason));
            tone = 3;
            break;
        }
        pushEvent(fwEvents_,
            std::format("t={:6.2f}s  [{:<5s}] @ {:.2f} mm ({:4d} um)  v={:4d} mm/s  -> {}", relS, name,
                e.rawUm / 1000.0, int(e.rawUm), int(e.vMmS), tag),
            tone);
        dirty_ = true;
    }

    bool takeDirty() {
        const bool d = dirty_;
        dirty_ = false;
        return d;
    }

    LabSnapshot snapshot() const {
        LabSnapshot s;
        s.pollHz = pollHz_;
        s.focusKeyIdx = focusKey_;
        s.liveVelMmS = liveVel_;
        s.peakVelMmS = peakVel_;
        s.peakEarlyVelMmS = peakEarlyVel_;
        s.intentEarlyCount = intentEarlyCount_;
        s.normalFallbackCount = normalFallbackCount_;
        s.rtRepressCount = rtRepressCount_;
        s.intentSlowCount = intentSlowCount_;
        if (!intentDepths_.empty()) {
            auto v = intentDepths_;
            std::sort(v.begin(), v.end());
            s.intentMinUm = v.front();
            s.intentMedUm = v[v.size() / 2];
            s.intentMaxUm = v.back();
        }
        if (!normalDepths_.empty()) {
            auto v = normalDepths_;
            std::sort(v.begin(), v.end());
            s.normalMedUm = v[v.size() / 2];
        }
        s.intentEvents.assign(intentEvents_.begin(), intentEvents_.end());

        s.fwReportActive = fwReportActive_;
        s.fwNormalCount = fwNormalCount_;
        s.fwIntentCount = fwIntentCount_;
        s.fwRtCount = fwRtCount_;
        s.fwRtFastCount = fwRtFastCount_;
        s.fwIntentSlowCount = fwIntentSlowCount_;
        s.fwIntentMedUm = median(fwIntentDepths_);
        s.fwNormalMedUm = median(fwNormalDepths_);
        s.fwEvents.assign(fwEvents_.begin(), fwEvents_.end());

        s.socdKeyAIdx = socdA_;
        s.socdKeyBIdx = socdB_;
        s.overlapFlips = overlapFlips_;
        s.directFlips = directFlips_;
        s.neutralGaps = neutralGaps_;
        s.longDualHolds = longDualHolds_;
        s.ovHistBins = ovHist_;
        if (!microOverlaps_.empty()) {
            auto v = microOverlaps_;
            std::sort(v.begin(), v.end());
            s.ovMinMs = v.front();
            s.ovMedMs = v[v.size() / 2];
            s.ovMaxMs = v.back();
            const double sum = std::accumulate(v.begin(), v.end(), 0.0);
            s.ovMeanMs = sum / double(v.size());
            if (v.size() >= 2) {
                double sq = 0.0;
                for (double x : v)
                    sq += (x - s.ovMeanMs) * (x - s.ovMeanMs);
                s.ovStdevMs = std::sqrt(sq / double(v.size() - 1));
            }
        }
        s.socdEvents.assign(socdEvents_.begin(), socdEvents_.end());
        return s;
    }

private:
    struct Sample {
        double tMs = 0.0;
        std::uint16_t depthUm = 0;
    };
    struct KeyHistory {
        std::array<Sample, 16> samples{};
        std::size_t head = 0;
        std::size_t count = 0;
    };

    void pushEvent(std::deque<LabEventLine>& q, std::string text, std::uint8_t tone) {
        q.push_front(LabEventLine{nextEventId_++, std::move(text), tone});
        while (q.size() > 30)
            q.pop_back();
    }

    bool processSocdPairState(double tMs, double relS, std::uint8_t curPair) {
        if (!hasPrevPair_) {
            hasPrevPair_ = true;
            prevState_ = curPair;
            prevStateTMs_ = tMs;
            return false;
        }
        if (curPair == prevState_)
            return false;

        bool changed = false;
        const double durMs = tMs - prevStateTMs_;
        const char* nA = keymap[socdA_].name;
        const char* nB = keymap[socdB_].name;

        if ((prevState_ == 1 && curPair == 2) || (prevState_ == 2 && curPair == 1)) {
            ++directFlips_;
            const char* dir = prevState_ == 1 ? nA : nB;
            const char* dst = curPair == 1 ? nA : nB;
            pushEvent(socdEvents_, std::format("t={:6.2f}s  {} -> {}  DIRECT (0.00 ms overlap)", relS, dir, dst), 3);
            changed = true;
        } else if (hasPrev2_) {
            const bool flipAB = (prev2State_ == 1 && curPair == 2);
            const bool flipBA = (prev2State_ == 2 && curPair == 1);
            if (flipAB || flipBA) {
                const char* src = flipAB ? nA : nB;
                const char* dst = flipAB ? nB : nA;
                if (prevState_ == 3) {
                    if (durMs <= 35.0) {
                        ++overlapFlips_;
                        microOverlaps_.push_back(durMs);
                        const std::size_t bin = std::min<std::size_t>(19, static_cast<std::size_t>(durMs / 0.5));
                        ++ovHist_[bin];
                        pushEvent(socdEvents_,
                            std::format("t={:6.2f}s  {} -> {}  overlap = {:5.2f} ms", relS, src, dst, durMs), 2);
                    } else {
                        ++longDualHolds_;
                        pushEvent(socdEvents_,
                            std::format("t={:6.2f}s  {} -> {}  BOTH-HOLD = {:5.1f} ms", relS, src, dst, durMs), 2);
                    }
                    changed = true;
                } else if (prevState_ == 0) {
                    ++neutralGaps_;
                    pushEvent(socdEvents_,
                        std::format("t={:6.2f}s  {} -> {}  gap = {:5.2f} ms (neutral)", relS, src, dst, durMs), 0);
                    changed = true;
                }
            }
        }

        prev2State_ = prevState_;
        hasPrev2_ = true;
        prevState_ = curPair;
        prevStateTMs_ = tMs;
        return changed;
    }

    std::size_t focusKey_ = 46;
    std::size_t socdA_ = 46;
    std::size_t socdB_ = 48;
    std::array<KeyConfig, keyCount> keyConfigs_{};
    std::array<KeyHistory, keyCount> hist_{};
    std::array<bool, keyCount> prevPhys_{};
    std::array<bool, keyCount> wasAtRest_{};

    double tStartMs_ = 0.0;
    double rateWindowStartMs_ = 0.0;
    int rateSamples_ = 0;
    double pollHz_ = 0.0;

    double liveVel_ = 0.0;
    double peakVel_ = 0.0;
    double peakEarlyVel_ = 0.0;
    int intentEarlyCount_ = 0;
    int normalFallbackCount_ = 0;
    int rtRepressCount_ = 0;
    int intentSlowCount_ = 0;
    std::vector<int> intentDepths_;
    std::vector<int> normalDepths_;
    std::deque<LabEventLine> intentEvents_;

    bool fwReportActive_ = false;
    int fwNormalCount_ = 0;
    int fwIntentCount_ = 0;
    int fwRtCount_ = 0;
    int fwRtFastCount_ = 0;
    int fwIntentSlowCount_ = 0;
    std::vector<int> fwIntentDepths_;
    std::vector<int> fwNormalDepths_;
    std::deque<LabEventLine> fwEvents_;

    static int median(std::vector<int> v) {
        if (v.empty())
            return 0;
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    }

    bool useRawInputForSocd_ = false;
    std::array<bool, keyCount> rawKeyDown_{};
    bool hasPrevPair_ = false;
    bool hasPrev2_ = false;
    std::uint8_t prevState_ = 0;
    std::uint8_t prev2State_ = 0;
    double prevStateTMs_ = 0.0;
    int overlapFlips_ = 0;
    int directFlips_ = 0;
    int neutralGaps_ = 0;
    int longDualHolds_ = 0;
    std::vector<double> microOverlaps_;
    std::array<int, 20> ovHist_{};
    std::deque<LabEventLine> socdEvents_;

    std::uint64_t nextEventId_ = 1;
    bool dirty_ = false;
};

} // namespace mg75
