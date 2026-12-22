#pragma once

#include "keymap.h"
#include "macro_dsl.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mg75 {

inline constexpr std::uint16_t vendorId = 0x1CA5;
inline constexpr std::uint16_t productId = 0x0807;
inline constexpr std::uint16_t vendorUsagePage = 0xFFA0;
inline constexpr std::uint16_t calGoodSpan = 620; // Firmware threshold 0x26C in sub_804BF10

// Firmware version as major*10000 + minor*100 + patch ("App V1.1.9" -> 10109); 0 if unparsable.
inline int parseAppVersion(std::string_view text) {
    const auto v = text.find('V');
    if (v == std::string_view::npos)
        return 0;
    int parts[3] = {0, 0, 0};
    int idx = 0;
    bool any = false;
    for (std::size_t i = v + 1; i < text.size() && idx < 3; ++i) {
        const char c = text[i];
        if (c >= '0' && c <= '9') {
            parts[idx] = parts[idx] * 10 + (c - '0');
            any = true;
        } else if (c == '.') {
            ++idx;
        } else {
            break;
        }
    }
    return any ? parts[0] * 10000 + parts[1] * 100 + parts[2] : 0;
}
inline constexpr int appV119 = 10109; // raw ADC toggle, 16 macro slots, macro engine v2
inline constexpr int appV1110 = 10110; // cmd 0x1E trigger report, 0xF600|slot layer macros, cmd 0x21 rw 3/4
inline constexpr int appV1111 = 10111; // sel 5 + 2000 "RT below actuation only"; cmd 0x1E reports decision speed

// sel 5 on App V1.1.11+: `+ 2000` sets "RT below actuation only"; the rest is Intent rt_fast_um
// (20..999 on, anything else off). docs/firmware-contract.md §3 "App V1.1.11 additions".
inline constexpr std::uint16_t sel5RtBelowActFlag = 2000;
inline constexpr bool sel5HasRtBelowAct(std::uint16_t sel5) { return sel5 >= sel5RtBelowActFlag && sel5 <= 3500; }
inline constexpr std::uint16_t sel5RtFastUm(std::uint16_t sel5) {
    const std::uint16_t rt = sel5HasRtBelowAct(sel5) ? static_cast<std::uint16_t>(sel5 - sel5RtBelowActFlag) : sel5;
    return (rt >= 20 && rt <= 999) ? rt : 0;
}
inline constexpr std::uint16_t encodeSel5(bool rtBelowAct, std::uint16_t rtFastUm) {
    const std::uint16_t rt = (rtFastUm >= 20 && rtFastUm <= 999) ? rtFastUm : 1000;
    return static_cast<std::uint16_t>(rt + (rtBelowAct ? sel5RtBelowActFlag : 0));
}

enum class ActMode : std::uint8_t { Global = 0x00, Fixed = 0x10, RapidTrigger = 0x20 };

struct KeyConfig {
    std::uint8_t mode = 0;        // high nibble: 0x00 Global, 0x10 Fixed, 0x20 RT; low nibble: KeyType 0..9
    std::uint16_t actUm = 2000;   // sel 4 (100..3400 um)
    std::uint16_t sel5 = 1000;    // App V1.1.6 Intent rt_fast_um (20..999; 1000=OFF); V1.1.11 +2000 = RT below act only
    std::uint16_t sel6 = 2000;    // App V1.1.6 Intent 2000 + v_thresh_mm_s (2005..3500; 2000=OFF)
    std::uint16_t sel7 = 3000;    // App V1.1.6 Intent d_min_um (50..2000; 3000=OFF)
    std::uint16_t rtPressUm = 300;   // sel 20 (10..2000 um)
    std::uint16_t rtReleaseUm = 300; // sel 21 (10..2000 um)
    std::uint16_t topDzUm = 200;     // sel 22 (0..1000 um)
    std::uint16_t botDzUm = 200;     // sel 23 (0..1000 um)
    std::uint8_t rsPairHid = 0;      // cmd 0x2D paired HID code (when KeyType == 9)
    std::uint16_t mapStd = 0;        // sel 0: Layer 0 (Standard) 16-bit internal keycode
    std::uint16_t mapFn = 0x0001;    // sel 1: Layer 1 (FN) 16-bit internal keycode (0x0001 = Transparent)

    std::uint8_t keyType() const { return mode & 0x0Fu; }
    ActMode actMode() const {
        const auto hi = mode & 0x30u;
        return hi == 0x20u ? ActMode::RapidTrigger : hi == 0x10u ? ActMode::Fixed : ActMode::Global;
    }
    bool intentEnabled() const {
        const auto kt = keyType();
        return kt != 1 && kt != 2 && sel7 >= 50 && sel7 <= 2000 && sel6 >= 2005 && sel6 <= 3500;
    }
    std::uint16_t intentDMinUm() const { return intentEnabled() ? sel7 : 600; }
    std::uint16_t intentVThresh() const { return intentEnabled() ? static_cast<std::uint16_t>(sel6 - 2000) : 80; }
    std::uint16_t intentRtFastUm() const { return intentEnabled() ? sel5RtFastUm(sel5) : 0; }
    // App V1.1.11+ only (the app never writes the flag to older firmware). DKS/MPT keys use
    // sel 5/6/7 as travel points, so the flag does not exist there.
    bool rtBelowActOnly() const {
        const auto kt = keyType();
        return kt != 1 && kt != 2 && sel5HasRtBelowAct(sel5);
    }

    bool operator==(const KeyConfig&) const = default;
};

struct SocdPair {
    std::uint8_t keyA = 0x04;     // HID usage code (e.g. A)
    std::uint8_t keyB = 0x07;     // HID usage code (e.g. D)
    std::uint8_t mode = 4;        // 0=LIP, 1=B-prio, 2=A-prio, 3=Neutral, 4=Custom Depth+Overlap
    std::uint8_t delay = 8;       // ov_min in 125 us ticks (mode 4) or ms (stock)
    std::uint8_t flags = 0x2A;    // mode 4: bit0=customKc, bit1=bothCancel, bits7..2=hyst/10um
    std::uint16_t kcA = 64;       // mode 4 (bit0==0): lo=ov_max ticks, hi=dist (0=tri, 1=uniform)
    std::uint16_t kcB = 0;

    bool bothCancel() const { return (flags & 0x02u) != 0; }
    int hystUm() const {
        const int u = (flags >> 2) & 0x3F;
        return (u == 0 ? 10 : u) * 10;
    }
    int ovMinTicks() const { return delay; }
    int ovMaxTicks() const {
        if ((flags & 1u) != 0)
            return delay;
        const int m = kcA & 0xFF;
        return m > delay ? m : delay;
    }
    bool uniformDist() const { return (flags & 1u) == 0 && ((kcA >> 8) & 0xFF) == 1; }

    bool operator==(const SocdPair&) const = default;
};

// The Static effect shows entry r[46] of the seven B,G,R,FF colours at r[9..36]; entry 7 is a
// rainbow across the columns. FN+] steps through them. `block` starts at r[5].
inline constexpr std::uint32_t rainbowColor = 0x1000000;
constexpr std::uint32_t staticColor(std::span<const std::uint8_t> block) {
    const std::size_t i = block[41] & 7u;
    if (i == 7)
        return rainbowColor;
    const auto c = block.subspan(4 + i * 4, 3);
    return (std::uint32_t(c[2]) << 16) | (std::uint32_t(c[1]) << 8) | c[0];
}

struct GlobalConfig {
    std::string firmwareVersion;
    int pollingRateIdx = 0; // 0=8000, 1=4000, 2=2000, 3=1000, 4=500, 5=250, 6=125
    int profileIndex = 0;   // 0..3
    bool winLocked = false;
    bool ledOn = true;
    bool ledDirection = false;
    bool superResponsive = false;
    bool rawAdc = false;    // cmd 0x18 r[41] bit 5, App V1.1.9+: 1-frame raw Hall ADC (no 4-frame average)
    int ledBrightness = 4;  // 0..4
    int ledMode = 1;        // 0..21
    int ledSpeed = 3;       // 0..4
    std::uint32_t ledColor = 0xFF0000; // of the Static effect: 0xRRGGBB or rainbowColor
    std::array<std::uint8_t, 64> raw18{}; // Preserved cmd 0x18 block for safe partial updates

    bool operator==(const GlobalConfig&) const = default;
};

struct CalibrationData {
    std::array<std::uint16_t, keyCount> restCal{};
    std::array<std::uint16_t, keyCount> minCal{};

    int span(std::size_t keyIndex) const {
        return static_cast<int>(restCal[keyIndex]) - static_cast<int>(minCal[keyIndex]);
    }
    bool isCalibrated(std::size_t keyIndex) const { return span(keyIndex) > static_cast<int>(calGoodSpan); }
    int calibratedCount() const {
        int n = 0;
        for (std::size_t i = 0; i < keyCount; ++i)
            if (isCalibrated(i))
                ++n;
        return n;
    }

    bool operator==(const CalibrationData&) const = default;
};

struct DeviceSnapshot {
    GlobalConfig global;
    std::array<KeyConfig, keyCount> keys{};
    std::vector<SocdPair> socdPairs;
    std::vector<MacroKeyBinding> macroBindings;
    CalibrationData cal;

    bool operator==(const DeviceSnapshot&) const = default;
};

struct SnapshotResult {
    std::optional<DeviceSnapshot> snapshot;
    std::string error;

    bool operator==(const SnapshotResult&) const = default;
};

struct TelemetryFrame {
    std::array<std::uint16_t, keyCount> depthUm{};
    std::array<std::uint8_t, keyCount> pressState{}; // Pre-SOCD physical Hall actuation (cmd 0x12 page 3)
    std::array<std::uint8_t, keyCount> osPressed{};  // Post-SOCD OS HID output state (GetAsyncKeyState)
    CalibrationData cal;
    bool hasCal = false;
    std::uint64_t seq = 0;
    std::string error;
};

inline constexpr std::array<int, 7> pollingRatesHz = {8000, 4000, 2000, 1000, 500, 250, 125};

// One 0xRRGGBB per keymap entry, FN included.
using KeyColors = std::array<std::uint32_t, keyCount>;

// All operations serialize through an internal mutex so background telemetry
// and foreground config writes never contend on the vendor HID channel.
SnapshotResult readFullSnapshot();
std::string writeKeyActuation(const std::vector<std::uint8_t>& hids, ActMode actMode, std::uint16_t actUm,
    std::uint16_t rtPressUm, std::uint16_t rtReleaseUm, std::uint16_t topDzUm, std::uint16_t botDzUm);
std::string writeKeyIntent(const std::vector<std::uint8_t>& hids, bool enabled, std::uint16_t dMinUm,
    std::uint16_t vThreshMmS, std::uint16_t rtFastUm);
// App V1.1.11+: set or clear "RT below actuation only" (sel 5 + 2000), keeping each key's rt_fast.
std::string writeKeyRtBelowAct(const std::vector<std::uint8_t>& hids, bool on);
std::string resetKeyPerformance(const std::vector<std::uint8_t>& hids);
std::string writeKeyMapping(const std::vector<std::uint8_t>& hids, int layer, std::uint16_t keycode);
std::string resetKeyMapping(const std::vector<std::uint8_t>& hids, int layer);
std::string writeKeyMacro(std::uint8_t hid, const std::vector<MacroEvent>& events, const MacroHeader& header);
// App V1.1.10+: map `layer` (0..3) of `hid` to a macro (keycode 0xF600|slot). Reports the slot used.
std::string writeLayerMacro(std::uint8_t hid, int layer, const std::vector<MacroEvent>& events,
    const MacroHeader& header, int& slotOut);
std::string writeSocdPair(const SocdPair& pair);
std::string writeRsPair(std::uint8_t hidA, std::uint8_t hidB);
std::string clearSpecialMode(const std::vector<std::uint8_t>& hids);
std::string writePollingRate(int rateIdx);
std::string writeProfileIndex(int profileIdx);
// The active slot (0..3), for polling: one request, kept out of the packet log.
std::string pollActiveSlot(int& slot);
// Super-Responsive Mode and 1-frame raw ADC; the lighting stays as it is (see lights.h).
std::string writePerformanceFlags(bool superResponsive, bool rawAdc);
std::string setCalibrationMode(bool enable);
std::string readTelemetryFrame(TelemetryFrame& out, bool includeCal);

// cmd 0x1E trigger report (App V1.1.10+): the firmware's own record of why an Intent-enabled
// key fired, logged for the 9 newest presses. See docs/firmware-contract.md §3.
enum class TriggerReason : std::uint8_t { Normal = 1, Intent = 2, Rt = 3, RtFast = 4 };

struct TriggerEntry {
    std::uint8_t row = 0;
    std::uint8_t col = 0;
    std::uint8_t reason = 0; // TriggerReason
    std::uint16_t rawUm = 0; // ring-median depth on the scan right after the trigger
    std::uint16_t vMmS = 0;  // firmware-measured downward speed, 0 = not rising
    std::uint16_t tMs = 0;   // firmware ms clock at the trigger (wraps at 65536)
};

struct TriggerReport {
    std::uint16_t seq = 0;   // presses logged since boot or the last clear (wraps)
    std::uint16_t nowMs = 0; // firmware ms clock at the reply
    std::vector<TriggerEntry> entries; // newest first
};

// op 1: up to 6 newest entries for all keys. Fails on firmware older than App V1.1.10.
std::string readTriggerReport(TriggerReport& out);

// Compact share/backup text (key=value lines, versioned) for clipboard & file backup.
std::string encodeSetupText(const DeviceSnapshot& snap);
std::string applySetupText(const std::string& text);

// Live vendor HID packet logger & safe raw console sender.
struct PacketLogEntry {
    std::uint64_t seq = 0;
    double relSeconds = 0.0;
    bool isTx = true;
    std::uint8_t cmd = 0;
    std::uint8_t payloadLen = 0;
    std::array<std::uint8_t, 64> raw{};
    std::string summary;

    bool operator==(const PacketLogEntry&) const = default;
};

struct RawCommandResult {
    bool ok = false;
    std::string error;
    std::array<std::uint8_t, 64> tx{};
    std::array<std::uint8_t, 64> rx{};
};

void setPacketLogNotifier(void (*fn)(void* ctx), void* ctx);
void setLogTelemetryPackets(bool enable);
bool logTelemetryPackets();
std::vector<PacketLogEntry> recentPacketLogs();
void clearPacketLogs();
std::string formatPacketHex(const std::array<std::uint8_t, 64>& raw, std::size_t maxBytes = 32);

// Sends a framed JingTai V1 vendor command (auto-fills len & checksum).
// Strictly blocks dangerous opcodes: DFU/flash (0x0A..0x0E) and factory reset (cmd 0x00 sub 0x11).
RawCommandResult sendRawVendorCommand(const std::vector<std::uint8_t>& bytes);

} // namespace mg75
