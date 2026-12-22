#pragma once

#include "mg75.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace mg75 {

// Recording behind the press graph: the depth of one key, or of both keys of a SOCD pair, plus the
// key-down / key-up events the PC received. Its clock stops while the keys rest, so the graph holds
// the last presses instead of scrolling them away.
struct TraceSample {
    enum Flag : std::uint8_t {
        Pressed = 1, // the firmware has the key actuated, before SOCD
        Output = 2,  // the PC sees the key down, after SOCD
        Intent = 4,  // this press was fired by a velocity check (cmd 0x1E: intent or rt_fast)
    };
    double t = 0; // ms on the trace clock
    std::array<std::uint16_t, 2> depthUm{};
    std::array<std::uint8_t, 2> flags{};
};

struct TraceEvent {
    double t = 0;
    int side = 0;
    bool down = false;
};

// One change of direction in a pair, as the PC received it.
struct TraceSwitch {
    int from = 0;
    bool overlap = false; // both down for `ms`; otherwise neither was down for `ms`
    double ms = 0;
};

struct TraceSnapshot {
    std::array<int, 2> keys{-1, -1}; // keymap indices; the second is -1 for a key without a partner
    std::vector<TraceSample> samples;
    std::vector<TraceEvent> events;
    std::vector<double> breaks; // where a rest was cut out
    double now = 0;

    bool pair() const { return keys[1] >= 0; }

    std::optional<TraceSwitch> lastSwitch() const {
        std::optional<TraceSwitch> last;
        std::array<bool, 2> down{};
        int firstDown = -1, lastUp = -1;
        double bothSince = 0, upAt = 0;
        for (const auto& e : events) {
            const int other = 1 - e.side;
            if (e.down) {
                if (down[other]) {
                    firstDown = other;
                    bothSince = e.t;
                } else if (lastUp == other && !cutBetween(upAt, e.t)) {
                    last = TraceSwitch{other, false, e.t - upAt};
                }
            } else {
                if (down[other] && firstDown == e.side)
                    last = TraceSwitch{e.side, true, e.t - bothSince};
                firstDown = -1;
                lastUp = down[other] ? -1 : e.side;
                upAt = e.t;
            }
            down[e.side] = e.down;
        }
        return last;
    }

private:
    bool cutBetween(double a, double b) const {
        return std::any_of(breaks.begin(), breaks.end(), [&](double t) { return t >= a && t <= b; });
    }
};

class PressTrace {
public:
    static constexpr double keepMs = 5000;
    static constexpr double restMs = 250; // rest shown after the last movement
    static constexpr int restUm = 50;     // shallower than this counts as resting

    // Keeps the recording when the keys are the same.
    void configure(int keyA, int keyB) {
        if (data_.keys == std::array{keyA, keyB})
            return;
        *this = PressTrace{};
        data_.keys = {keyA, keyB};
    }

    // True when the graph changed.
    bool feed(double tMs, const TelemetryFrame& f) {
        TraceSample s;
        bool moving = false;
        for (std::size_t i = 0; i < 2; ++i) {
            if (data_.keys[i] < 0)
                continue;
            const auto k = static_cast<std::size_t>(data_.keys[i]);
            const bool pressed = f.pressState[k] != 0 && f.pressState[k] != 0x0B;
            s.depthUm[i] = f.depthUm[k];
            if (!pressed)
                intent_[i] = false;
            s.flags[i] = static_cast<std::uint8_t>((pressed ? TraceSample::Pressed : 0) |
                                                   (f.osPressed[k] ? TraceSample::Output : 0) |
                                                   (intent_[i] ? TraceSample::Intent : 0));
            moving = moving || s.depthUm[i] > restUm || s.flags[i] != 0;
        }
        const auto t = clock(tMs, moving);
        if (!t)
            return false;
        s.t = *t;
        data_.samples.push_back(s);
        prune();
        return true;
    }

    // A key-down or key-up from Raw Input, which is far better timed than the depth samples.
    // Auto-repeat sends more key-downs; only changes count.
    bool feedOutput(double tMs, std::size_t key, bool down) {
        for (int i = 0; i < 2; ++i) {
            if (data_.keys[i] < 0 || static_cast<std::size_t>(data_.keys[i]) != key || outputDown_[i] == down)
                continue;
            outputDown_[i] = down;
            data_.events.push_back({*clock(tMs, true), i, down});
            return true;
        }
        return false;
    }

    // The firmware says a velocity check fired the newest press of this key. The report comes up to
    // ~10 ms after the press, so mark that press from its start; a short tap may be over already.
    void markIntent(std::size_t key) {
        for (std::size_t i = 0; i < 2; ++i) {
            if (data_.keys[i] < 0 || static_cast<std::size_t>(data_.keys[i]) != key)
                continue;
            auto it = data_.samples.rbegin();
            const auto end = data_.samples.rend();
            const auto pressed = [i](const TraceSample& s) { return (s.flags[i] & TraceSample::Pressed) != 0; };
            intent_[i] = it != end && pressed(*it);
            while (it != end && !pressed(*it) && data_.now - it->t < 60)
                ++it;
            for (; it != end && pressed(*it); ++it)
                it->flags[i] |= TraceSample::Intent;
        }
    }

    TraceSnapshot snapshot() const {
        TraceSnapshot s;
        s.keys = data_.keys;
        s.samples.assign(data_.samples.begin(), data_.samples.end());
        s.events.assign(data_.events.begin(), data_.events.end());
        s.breaks.assign(data_.breaks.begin(), data_.breaks.end());
        s.now = data_.now;
        return s;
    }

private:
    std::optional<double> clock(double tMs, bool moving) {
        if (moving) {
            if (paused_) {
                if (!data_.samples.empty())
                    data_.breaks.push_back(data_.now);
                offset_ = tMs - data_.now - 4; // about one resting poll
                paused_ = false;
            }
            lastMove_ = tMs;
        } else if (paused_ || tMs - lastMove_ > restMs) {
            paused_ = true;
            return std::nullopt;
        }
        data_.now = std::max(data_.now, tMs - offset_);
        return data_.now;
    }

    void prune() {
        const double from = data_.now - keepMs;
        while (!data_.samples.empty() && data_.samples.front().t < from)
            data_.samples.pop_front();
        while (!data_.breaks.empty() && data_.breaks.front() < from)
            data_.breaks.pop_front();
        // The state at the left edge comes from the events before it, so drop those later.
        while (data_.events.size() > 256)
            data_.events.pop_front();
    }

    struct {
        std::array<int, 2> keys{-1, -1};
        std::deque<TraceSample> samples;
        std::deque<TraceEvent> events;
        std::deque<double> breaks;
        double now = 0;
    } data_;
    std::array<bool, 2> intent_{};
    std::array<bool, 2> outputDown_{};
    bool paused_ = true;
    double offset_ = 0;
    double lastMove_ = 0;
};

// Made-up A/D strafing with 4 ms SOCD overlaps, for tests and for looking at the graph without
// touching the keyboard.
inline TraceSnapshot demoTrace() {
    const auto a = *findKeyByHid(0x04), d = *findKeyByHid(0x07);
    PressTrace trace;
    trace.configure(int(a), int(d));
    const auto depth = [](double t, double from, double to) { // press at `from`, let go at `to`
        const double in = std::clamp((t - from) / 28.0, 0.0, 1.0), out = std::clamp((t - to) / 34.0, 0.0, 1.0);
        return static_cast<std::uint16_t>(3400 * (in * in * (3 - 2 * in)) * (1 - out * out * (3 - 2 * out)));
    };
    std::array<bool, 2> wasPressed{}, wasDown{};
    int winner = -1;
    double tail = 0;
    for (double t = 1; t < 1900; t += 2) {
        TelemetryFrame f;
        std::array<bool, 2> pressed{}, down{};
        for (int k = 0; k < 2; ++k) {
            const auto key = k == 0 ? a : d;
            std::uint16_t um = 0;
            for (int n = 0; n < 5; ++n) {
                const double from = 60 + 340 * n + 170 * k;
                um = std::max(um, depth(t, from, from + 172));
            }
            pressed[k] = um >= 700;
            f.depthUm[key] = um;
            f.pressState[key] = pressed[k] ? 1 : 0;
        }
        const int next = pressed[0] && pressed[1] ? (f.depthUm[a] >= f.depthUm[d] ? 0 : 1) : pressed[0] ? 0 : pressed[1] ? 1 : -1;
        if (next != winner) {
            tail = winner >= 0 && next >= 0 ? t + 4 : 0;
            winner = next;
        }
        for (int k = 0; k < 2; ++k) {
            down[k] = winner == k || (winner == 1 - k && t < tail);
            const auto key = k == 0 ? a : d;
            f.osPressed[key] = down[k];
            if (down[k] != wasDown[k])
                trace.feedOutput(t, key, down[k]);
        }
        trace.feed(t, f);
        for (int k = 0; k < 2; ++k)
            if (pressed[k] && !wasPressed[k] && int(t / 340) % 2 == 0)
                trace.markIntent(k == 0 ? a : d);
        wasPressed = pressed;
        wasDown = down;
    }
    return trace.snapshot();
}

} // namespace mg75
