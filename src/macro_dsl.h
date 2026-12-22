#pragma once

#include "keycodes.h"
#include "keymap.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mg75 {

inline constexpr std::size_t maxMacroEvents = 84;          // Firmware cmd 0x20 enforces offset + count < 85
inline constexpr std::uint32_t maxMacroDelayMs = 0x00FFFFFFu; // 24-bit ms field (~4.66 hours)
inline constexpr std::uint32_t macroTicksPerMs = 8;        // App V1.1.9 sub-ms unit = 125 us
inline constexpr std::uint32_t maxMacroTickPayload = 0x00FFFFFFu; // 24-bit 125 us field (~34.9 min)
inline constexpr std::uint32_t maxMacroRandUnits = 4095;   // 12-bit min / span fields of a random wait

// Persistent slots per profile: App V1.1.0..V1.1.8 save 4 KB (8 x 512 B); App V1.1.9 saves 8 KB (16 slots).
inline constexpr std::size_t persistentMacroSlots(bool v119) { return v119 ? 16 : 8; }

// App V1.1.9 event word flags (evt[31:24] high nibble) and header flags (hdr0[31:24] = cmd 0x21 p[3]).
inline constexpr std::uint32_t macroEvtSubMs = 0x10000000u;   // delay payload in 125 us ticks
inline constexpr std::uint32_t macroEvtRand = 0x20000000u;    // payload = (span << 12) | min
inline constexpr std::uint32_t macroEvtUniform = 0x40000000u; // with RAND: flat instead of bell
inline constexpr std::uint8_t macroHdrGap125us = 0x02u;       // loop gap in 125 us ticks
inline constexpr std::uint8_t macroHdrExclusive = 0x04u;      // starting this macro stops other voices

// A wait, in 125 us ticks. maxTicks > minTicks makes it random (App V1.1.9+).
struct MacroDelay {
    std::uint32_t minTicks = 0;
    std::uint32_t maxTicks = 0;
    bool uniform = false; // random only: flat spread instead of bell (triangular)

    static MacroDelay fixed(std::uint32_t ticks) { return {ticks, ticks, false}; }
    bool isZero() const { return maxTicks == 0; }
    bool isRandom() const { return maxTicks > minTicks; }
    bool wholeMs() const { return minTicks % macroTicksPerMs == 0 && maxTicks % macroTicksPerMs == 0; }
    // Stock firmware only understands a plain whole-millisecond delay.
    bool needsV119() const { return isRandom() || !wholeMs(); }

    // 32-bit event word without the action byte. The compiler guarantees the ranges fit.
    std::uint32_t payloadWord() const {
        if (!isRandom()) {
            if (wholeMs() && minTicks / macroTicksPerMs <= maxMacroDelayMs)
                return minTicks / macroTicksPerMs;
            return macroEvtSubMs | std::min(minTicks, maxMacroTickPayload);
        }
        const std::uint32_t dist = uniform ? macroEvtUniform : 0u;
        if (maxTicks <= maxMacroRandUnits)
            return macroEvtSubMs | macroEvtRand | dist | ((maxTicks - minTicks) << 12) | minTicks;
        const std::uint32_t lo = minTicks / macroTicksPerMs;
        const std::uint32_t span = maxTicks / macroTicksPerMs - lo;
        return macroEvtRand | dist | (std::min(span, maxMacroRandUnits) << 12) | std::min(lo, maxMacroRandUnits);
    }

    bool operator==(const MacroDelay&) const = default;
};

// "15ms", "0.375ms", "2s"
inline std::string formatMacroTicks(std::uint32_t ticks) {
    if (ticks % macroTicksPerMs == 0)
        return std::format("{}ms", ticks / macroTicksPerMs);
    std::string s = std::format("{:.3f}", ticks / double(macroTicksPerMs));
    while (s.back() == '0')
        s.pop_back();
    return s + "ms";
}

// "15ms", "10ms..20ms", "10ms..20ms:flat"
inline std::string formatMacroDelay(const MacroDelay& d) {
    if (!d.isRandom())
        return formatMacroTicks(d.minTicks);
    return std::format("{}..{}{}", formatMacroTicks(d.minTicks), formatMacroTicks(d.maxTicks), d.uniform ? ":flat" : "");
}

enum class MacroLoopMode : std::uint8_t {
    FixedRepeat = 0, // Run repeatCount times (1..65535); repeatCount=1 is "Once"
    Toggle = 1,      // Press to start, press again to stop
    HoldStop = 2,    // Hold key to loop; stop immediately on release
    HoldFinish = 3,  // Hold key to loop; finish current pass on release
};

struct MacroEvent {
    std::uint16_t keycode = 0; // Full 16-bit internal firmware keycode (HID, mouse 0x73xx, media 0x1xxx, device 0xFxxx)
    bool down = true;          // Wire action byte: 1 = Down, 8 = Up
    // Wait BEFORE this event fires. The firmware schedules evt[i+1]'s delay after firing evt[i];
    // stock ignores evt[0]'s delay, App V1.1.9 honours it as a leading delay.
    MacroDelay delay;

    std::uint32_t packedWord() const {
        return (static_cast<std::uint32_t>(down ? 1u : 8u) << 24) | delay.payloadWord();
    }

    bool operator==(const MacroEvent&) const = default;
};

struct MacroHeader {
    MacroLoopMode loopMode = MacroLoopMode::FixedRepeat;
    std::uint16_t repeatCount = 1;   // Used when loopMode == FixedRepeat; firmware stores 0xFFFF for infinite modes
    std::uint32_t intervalTicks = 0; // Inter-loop gap in 125 us ticks (whole ms on stock firmware)
    bool exclusive = false;          // App V1.1.9: starting this macro stops every other running macro

    bool gap125us() const { return intervalTicks % macroTicksPerMs != 0; }
    std::uint32_t gapPayload() const {
        return gap125us() ? std::min(intervalTicks, maxMacroTickPayload)
                          : std::min(intervalTicks / macroTicksPerMs, maxMacroDelayMs);
    }
    std::uint8_t flagsByte() const {
        return static_cast<std::uint8_t>((exclusive ? macroHdrExclusive : 0u) | (gap125us() ? macroHdrGap125us : 0u));
    }
    bool needsV119() const { return flagsByte() != 0; }

    bool operator==(const MacroHeader&) const = default;
};

struct MacroKeyBinding {
    std::uint8_t hid = 0;
    std::uint8_t eventCount = 0;
    MacroHeader header;

    bool operator==(const MacroKeyBinding&) const = default;
};

// MacroCompileResult::errorToken when it is not a word's index on the line.
inline constexpr int macroErrorWholeLine = -1;
inline constexpr int macroErrorNoPlace = -2; // about the whole script (no events)

struct MacroCompileResult {
    bool ok = false;
    MacroHeader header;
    bool hasModeDirective = false;
    bool hasIntervalDirective = false;
    bool hasExclusiveDirective = false;
    std::vector<MacroEvent> events;
    std::uint64_t totalMinTicks = 0; // One pass, shortest random draw
    std::uint64_t totalMaxTicks = 0; // One pass, longest random draw
    int errorLine = 0;
    int errorToken = macroErrorWholeLine; // the word on errorLine at fault, or one of the values above
    std::string error;
    std::vector<std::string> warnings;

    bool operator==(const MacroCompileResult&) const = default;
};

namespace detail {

inline std::string toUpperAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv)
        out.push_back(static_cast<char>(std::toupper(c)));
    return out;
}

inline std::string_view trimView(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())))
        sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())))
        sv.remove_suffix(1);
    return sv;
}

// Splits "12.5ms" into "12.5" and its unit suffix ("MS", "US", "S" or "" = ms). Upper-case input.
inline std::pair<std::string, std::string> splitDurationUnit(std::string u) {
    for (const char* unit : {"MS", "US", "S"}) {
        if (u.ends_with(unit)) {
            const std::size_t n = std::char_traits<char>::length(unit);
            return {u.substr(0, u.size() - n), unit};
        }
    }
    return {std::move(u), ""};
}

// Duration in 125 us ticks: "15", "15ms", "0.5ms", "250us", "1.5s" (a bare number is ms).
inline std::optional<std::uint32_t> parseDurationTicks(std::string_view raw, std::string_view defaultUnit = "MS") {
    raw = trimView(raw);
    if (raw.empty())
        return std::nullopt;
    auto [num, unit] = splitDurationUnit(toUpperAscii(raw));
    if (unit.empty())
        unit = std::string(defaultUnit);
    if (num.empty())
        return std::nullopt;
    double val = 0.0;
    const auto [end, ec] = std::from_chars(num.data(), num.data() + num.size(), val);
    if (ec != std::errc{} || end != num.data() + num.size() || !std::isfinite(val) || val < 0.0)
        return std::nullopt;
    const double us = val * (unit == "S" ? 1e6 : unit == "US" ? 1.0 : 1e3);
    const double ticks = std::round(us / 125.0);
    if (ticks > static_cast<double>(maxMacroDelayMs) * macroTicksPerMs)
        return std::nullopt;
    return static_cast<std::uint32_t>(ticks);
}

// A wait: "20ms", or a random range "10..30ms" / "10ms..30ms" (bell), "10..30ms:flat" (uniform).
inline std::optional<MacroDelay> parseDelaySpec(std::string_view raw) {
    raw = trimView(raw);
    bool uniform = false;
    bool distGiven = false;
    if (const auto colon = raw.find(':'); colon != std::string_view::npos) {
        const std::string dist = toUpperAscii(raw.substr(colon + 1));
        if (dist == "FLAT" || dist == "UNIFORM")
            uniform = true;
        else if (dist != "BELL" && dist != "TRI" && dist != "TRIANGULAR")
            return std::nullopt;
        distGiven = true;
        raw = raw.substr(0, colon);
    }
    const auto dots = raw.find("..");
    if (dots == std::string_view::npos) {
        if (distGiven)
            return std::nullopt; // a distribution only means something on a range
        const auto t = parseDurationTicks(raw);
        if (!t)
            return std::nullopt;
        return MacroDelay::fixed(*t);
    }
    const std::string_view lo = raw.substr(0, dots);
    const std::string_view hi = raw.substr(dots + 2);
    // "10..30ms": the left side borrows the right side's unit.
    const std::string hiUnit = splitDurationUnit(toUpperAscii(trimView(hi))).second;
    const auto a = parseDurationTicks(lo, hiUnit.empty() ? "MS" : hiUnit);
    const auto b = parseDurationTicks(hi);
    if (!a || !b || *b < *a)
        return std::nullopt;
    return MacroDelay{*a, *b, uniform};
}

inline std::optional<std::uint16_t> resolveMacroKey(std::string_view token) {
    token = trimView(token);
    if (token.empty())
        return std::nullopt;
    const std::string u = toUpperAscii(token);

    // Raw 16-bit hex literal: 0x0004, 0x7301, 0x10CD, 0xF108
    if (u.size() > 2 && u[0] == '0' && u[1] == 'X') {
        unsigned v = 0;
        const auto [end, ec] = std::from_chars(u.data() + 2, u.data() + u.size(), v, 16);
        if (ec == std::errc{} && end == u.data() + u.size() && v >= 4 && v <= 0xFFFFu)
            return static_cast<std::uint16_t>(v);
        return std::nullopt;
    }

    // Friendly aliases for modifiers, special keys, mouse, media, profiles
    if (u == "SHIFT" || u == "LSHFT") return 0x00E1;
    if (u == "CTRL" || u == "LCTL" || u == "CONTROL") return 0x00E0;
    if (u == "ALT" || u == "OPTION") return 0x00E2;
    if (u == "WIN" || u == "SUPER" || u == "CMD" || u == "META" || u == "GUI") return 0x00E3;
    if (u == "RSHFT") return 0x00E5;
    if (u == "RCTL" || u == "RCTRL") return 0x00E4;
    if (u == "RALT") return 0x00E6;
    if (u == "RWIN" || u == "RGUI" || u == "RCMD") return 0x00E7;
    if (u == "RETURN" || u == "RET") return 0x0028;
    if (u == "ESCAPE") return 0x0029;
    if (u == "BKSP" || u == "BS") return 0x002A;
    if (u == "CAPS") return 0x0039;
    if (u == "SPC") return 0x002C;
    if (u == "DELETE") return 0x004C;
    if (u == "INSERT") return 0x0049;
    if (u == "PAGEUP") return 0x004B;
    if (u == "PAGEDOWN") return 0x004E;
    if (u == "PRINTSCREEN" || u == "PRT") return 0x0046;
    if (u == "MINUS" || u == "-") return 0x002D;
    if (u == "EQUAL" || u == "EQUALS" || u == "=") return 0x002E;
    if (u == "LBRACKET" || u == "[") return 0x002F;
    if (u == "RBRACKET" || u == "]") return 0x0030;
    if (u == "BACKSLASH" || u == "\\") return 0x0031;
    if (u == "SEMICOLON" || u == ";") return 0x0033;
    if (u == "QUOTE" || u == "'") return 0x0034;
    if (u == "GRAVE" || u == "TILDE" || u == "`") return 0x0035;
    if (u == "COMMA" || u == ",") return 0x0036;
    if (u == "DOT" || u == "PERIOD" || u == ".") return 0x0037;
    if (u == "SLASH" || u == "/") return 0x0038;

    // Mouse aliases
    if (u == "LMB" || u == "LEFT_CLICK" || u == "MOUSE_LEFT" || u == "M1") return 0x7301;
    if (u == "RMB" || u == "RIGHT_CLICK" || u == "MOUSE_RIGHT" || u == "M2") return 0x7302;
    if (u == "MMB" || u == "MIDDLE_CLICK" || u == "MOUSE_MIDDLE" || u == "M3") return 0x7303;
    if (u == "MB4" || u == "MOUSE_BACK" || u == "M4") return 0x730B;
    if (u == "MB5" || u == "MOUSE_FORWARD" || u == "M5") return 0x730A;
    if (u == "WHEEL_UP" || u == "WHL+" || u == "SCROLL_UP") return 0x7308;
    if (u == "WHEEL_DOWN" || u == "WHL-" || u == "SCROLL_DOWN") return 0x7309;
    if (u == "MOUSE_LEFT_MOVE" || u == "MLEFT") return 0x7304;
    if (u == "MOUSE_RIGHT_MOVE" || u == "MRIGHT" || u == "MRGHT") return 0x7305;
    if (u == "MOUSE_UP_MOVE" || u == "MUP") return 0x7306;
    if (u == "MOUSE_DOWN_MOVE" || u == "MDOWN") return 0x7307;

    // Media & Device aliases
    if (u == "PLAY_PAUSE" || u == "PLAYPAUSE") return 0x10CD;
    if (u == "VOL_UP" || u == "VOLUME_UP") return 0x10E9;
    if (u == "VOL_DOWN" || u == "VOLUME_DOWN") return 0x10EA;
    if (u == "PROFILE1" || u == "PROFILE_1") return 0xF108;
    if (u == "PROFILE2" || u == "PROFILE_2") return 0xF109;
    if (u == "PROFILE3" || u == "PROFILE_3") return 0xF10A;
    if (u == "PROFILE4" || u == "PROFILE_4") return 0xF10C;
    if (u == "WINLOCK" || u == "WIN_LOCK") return 0xF309;

    // Match keymap canonical names & labels
    for (const auto& k : keymap) {
        if (!k.configurable)
            continue;
        if (toUpperAscii(k.name) == u || toUpperAscii(k.label) == u)
            return static_cast<std::uint16_t>(k.hid);
    }

    // Match actionDefs short labels (excluding 0x0000 Off / 0x0001 Pass)
    for (const auto& a : actionDefs) {
        if (a.code < 4)
            continue;
        if (toUpperAscii(a.shortLabel) == u)
            return a.code;
    }

    return std::nullopt;
}

inline std::pair<std::uint16_t, bool> asciiToHid(char ch) {
    if (ch >= 'a' && ch <= 'z') return {static_cast<std::uint16_t>(0x04 + (ch - 'a')), false};
    if (ch >= 'A' && ch <= 'Z') return {static_cast<std::uint16_t>(0x04 + (ch - 'A')), true};
    if (ch >= '1' && ch <= '9') return {static_cast<std::uint16_t>(0x1E + (ch - '1')), false};
    switch (ch) {
    case '0': return {0x27, false};
    case ' ': return {0x2C, false};
    case '\n': return {0x28, false};
    case '\t': return {0x2B, false};
    case '!': return {0x1E, true};
    case '@': return {0x1F, true};
    case '#': return {0x20, true};
    case '$': return {0x21, true};
    case '%': return {0x22, true};
    case '^': return {0x23, true};
    case '&': return {0x24, true};
    case '*': return {0x25, true};
    case '(': return {0x26, true};
    case ')': return {0x27, true};
    case '-': return {0x2D, false};
    case '_': return {0x2D, true};
    case '=': return {0x2E, false};
    case '+': return {0x2E, true};
    case '[': return {0x2F, false};
    case '{': return {0x2F, true};
    case ']': return {0x30, false};
    case '}': return {0x30, true};
    case '\\': return {0x31, false};
    case '|': return {0x31, true};
    case ';': return {0x33, false};
    case ':': return {0x33, true};
    case '\'': return {0x34, false};
    case '"': return {0x34, true};
    case '`': return {0x35, false};
    case '~': return {0x35, true};
    case ',': return {0x36, false};
    case '<': return {0x36, true};
    case '.': return {0x37, false};
    case '>': return {0x37, true};
    case '/': return {0x38, false};
    case '?': return {0x38, true};
    default:  return {0, false};
    }
}

struct LineToken {
    std::string text; // strings: quotes kept, escapes resolved
    std::size_t start = 0, end = 0; // bytes of the line
};

struct LexedLine {
    std::vector<LineToken> tokens;
    std::size_t commentStart = 0; // line.size() without a comment
};

inline LexedLine lexLine(std::string_view line) {
    LexedLine out;
    auto& toks = out.tokens;
    std::size_t i = 0;
    const std::size_t n = line.size();
    out.commentStart = n;
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(line[i])))
            ++i;
        if (i >= n)
            break;
        if (line[i] == '#' || (line[i] == '/' && i + 1 < n && line[i + 1] == '/')) {
            out.commentStart = i;
            break;
        }
        const std::size_t start = i;
        if (line[i] == '{' || line[i] == '}') {
            toks.push_back({std::string(1, line[i]), start, start + 1});
            ++i;
            continue;
        }
        if (line[i] == '"') {
            std::string s = "\"";
            ++i;
            while (i < n && line[i] != '"') {
                if (line[i] == '\\' && i + 1 < n) {
                    const char esc = line[i + 1];
                    if (esc == 'n') s.push_back('\n');
                    else if (esc == 't') s.push_back('\t');
                    else s.push_back(esc);
                    i += 2;
                } else {
                    s.push_back(line[i++]);
                }
            }
            if (i < n && line[i] == '"') {
                s.push_back('"');
                ++i;
            }
            toks.push_back({std::move(s), start, i});
            continue;
        }
        while (i < n && !std::isspace(static_cast<unsigned char>(line[i])) &&
               line[i] != '{' && line[i] != '}' && line[i] != '#' &&
               !(line[i] == '/' && i + 1 < n && line[i + 1] == '/'))
            ++i;
        toks.push_back({std::string(line.substr(start, i - start)), start, i});
    }
    return out;
}

} // namespace detail

inline std::string macroKeyTokenName(std::uint16_t code) {
    if (code == 0x7301) return "LMB";
    if (code == 0x7302) return "RMB";
    if (code == 0x7303) return "MMB";
    if (code == 0x730B) return "MB4";
    if (code == 0x730A) return "MB5";
    if (code == 0x7308) return "WHEEL_UP";
    if (code == 0x7309) return "WHEEL_DOWN";
    if (code <= 0xFFu) {
        if (const auto idx = findKeyByHid(static_cast<std::uint8_t>(code)))
            return keymap[*idx].name;
    }
    if (const auto* a = findActionDef(code))
        return a->shortLabel;
    return std::format("0x{:04X}", code);
}

// v119: the target firmware is App V1.1.9+ (sub-ms and random waits, leading delay, @exclusive).
inline MacroCompileResult compileMacroDsl(std::string_view source, MacroHeader fallbackHeader = {}, bool v119 = true) {
    MacroCompileResult res;
    res.header = fallbackHeader;

    struct SourceLine {
        int lineNo = 0;
        std::vector<std::string> tokens;
    };
    std::vector<SourceLine> lines;
    {
        int lineNo = 1;
        std::size_t pos = 0;
        while (pos <= source.size()) {
            const std::size_t nl = source.find('\n', pos);
            std::string_view sv = (nl == std::string_view::npos) ? source.substr(pos) : source.substr(pos, nl - pos);
            if (!sv.empty() && sv.back() == '\r')
                sv.remove_suffix(1);
            auto lexed = detail::lexLine(sv);
            if (!lexed.tokens.empty()) {
                SourceLine& sl = lines.emplace_back();
                sl.lineNo = lineNo;
                for (auto& t : lexed.tokens)
                    sl.tokens.push_back(std::move(t.text));
            }
            if (nl == std::string_view::npos)
                break;
            pos = nl + 1;
            ++lineNo;
        }
    }

    auto fail = [&](int lineNo, std::string msg) -> MacroCompileResult {
        res.ok = false;
        res.errorLine = lineNo;
        res.error = std::move(msg);
        return res;
    };

    // The firmware waits evt[i].delay BEFORE firing evt[i]. Scripts describe waits after a step, so
    // every wait accumulates in `pending` and lands on the next event pushed.
    MacroDelay pending;
    int pendingLine = 0;
    bool pendingFromWait = false; // an explicit `wait` (not a tap/type step) is pending
    std::vector<int> eventLines;
    int intervalLine = 0, exclusiveLine = 0; // where the directive is; 0 = set outside the script

    auto addWait = [&](int lineNo, const MacroDelay& d) -> bool {
        if (d.isZero())
            return true;
        if (pending.isRandom() && d.isRandom()) {
            res.ok = false;
            res.errorLine = lineNo;
            res.error = "Two random waits in a row — merge them into one range";
            return false;
        }
        const std::uint64_t lo = std::uint64_t(pending.minTicks) + d.minTicks;
        const std::uint64_t hi = std::uint64_t(pending.maxTicks) + d.maxTicks;
        if (hi > std::uint64_t(maxMacroDelayMs) * macroTicksPerMs) {
            res.ok = false;
            res.errorLine = lineNo;
            res.error = "Combined wait exceeds the 24-bit hardware max (16,777,215 ms)";
            return false;
        }
        pending = {static_cast<std::uint32_t>(lo), static_cast<std::uint32_t>(hi), pending.uniform || d.uniform};
        if (pendingLine == 0)
            pendingLine = lineNo;
        return true;
    };

    // `after` is the wait between this event and the next one.
    auto pushEvent = [&](int lineNo, std::uint16_t kc, bool down, const MacroDelay& after) -> bool {
        if (res.events.size() >= maxMacroEvents) {
            res.ok = false;
            res.errorLine = lineNo;
            res.error = std::format("Exceeds hardware limit of {} macro events", maxMacroEvents);
            return false;
        }
        res.events.push_back({kc, down, pending});
        eventLines.push_back(pendingLine != 0 ? pendingLine : lineNo);
        pending = {};
        pendingLine = 0;
        pendingFromWait = false;
        return addWait(lineNo, after);
    };

    auto parseDelayTok = [&](int lineNo, std::size_t tokIdx, const std::string& tok, const char* what) -> std::optional<MacroDelay> {
        auto d = detail::parseDelaySpec(tok);
        if (!d) {
            res.ok = false;
            res.errorLine = lineNo;
            res.errorToken = int(tokIdx);
            res.error = std::format("Invalid {} '{}' (e.g. 20ms, 0.5ms, 250us, 10..30ms, 10..30ms:flat)", what, tok);
        }
        return d;
    };
    const MacroDelay noDelay;

    // Recursive block evaluator for repeat N { ... }
    auto evalRange = [&](auto&& self, std::size_t begin, std::size_t end) -> bool {
        for (std::size_t i = begin; i < end; ++i) {
            const int ln = lines[i].lineNo;
            const auto& toks = lines[i].tokens;
            const std::string cmd = detail::toUpperAscii(toks[0]);

            if (cmd == "}") {
                res.ok = false;
                res.errorLine = ln;
                res.errorToken = 0;
                res.error = "Unexpected '}' without matching 'repeat'";
                return false;
            }

            // Directives
            if (cmd == "@MODE") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Expected mode after @mode (once | repeat N | toggle | hold | hold_finish)";
                    return false;
                }
                const std::string m = detail::toUpperAscii(toks[1]);
                res.hasModeDirective = true;
                if (m == "ONCE") {
                    res.header.loopMode = MacroLoopMode::FixedRepeat;
                    res.header.repeatCount = 1;
                } else if (m == "REPEAT") {
                    res.header.loopMode = MacroLoopMode::FixedRepeat;
                    if (toks.size() >= 3) {
                        unsigned n = 0;
                        const auto& s = toks[2];
                        const auto [e, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
                        if (ec != std::errc{} || e != s.data() + s.size() || n < 1 || n > 65535) {
                            res.errorLine = ln;
                            res.errorToken = 2;
                            res.error = "@mode repeat count must be 1..65535";
                            return false;
                        }
                        res.header.repeatCount = static_cast<std::uint16_t>(n);
                    }
                } else if (m == "TOGGLE") {
                    res.header.loopMode = MacroLoopMode::Toggle;
                } else if (m == "HOLD" || m == "HOLD_STOP") {
                    res.header.loopMode = MacroLoopMode::HoldStop;
                } else if (m == "HOLD_FINISH" || m == "HOLD_COMPLETE") {
                    res.header.loopMode = MacroLoopMode::HoldFinish;
                } else {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = std::format("Unknown @mode '{}'", toks[1]);
                    return false;
                }
                continue;
            }

            if (cmd == "@REPEAT") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Expected repeat count (1..65535) after @repeat";
                    return false;
                }
                unsigned n = 0;
                const auto& s = toks[1];
                const auto [e, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
                if (ec != std::errc{} || e != s.data() + s.size() || n < 1 || n > 65535) {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = "@repeat count must be 1..65535";
                    return false;
                }
                res.hasModeDirective = true;
                res.header.loopMode = MacroLoopMode::FixedRepeat;
                res.header.repeatCount = static_cast<std::uint16_t>(n);
                continue;
            }

            if (cmd == "@INTERVAL") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Expected duration after @interval (e.g. 50ms)";
                    return false;
                }
                const auto ticks = detail::parseDurationTicks(toks[1]);
                if (!ticks) {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = std::format("Invalid @interval duration '{}'", toks[1]);
                    return false;
                }
                if (*ticks % macroTicksPerMs != 0 && *ticks > maxMacroTickPayload) {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = "A sub-millisecond @interval must stay under 2,097 s — round it to whole ms";
                    return false;
                }
                res.hasIntervalDirective = true;
                intervalLine = ln;
                res.header.intervalTicks = *ticks;
                continue;
            }

            if (cmd == "@EXCLUSIVE") {
                const std::string v = toks.size() >= 2 ? detail::toUpperAscii(toks[1]) : std::string("ON");
                if (v != "ON" && v != "OFF" && v != "1" && v != "0" && v != "TRUE" && v != "FALSE") {
                    res.errorLine = ln;
                    res.error = "Syntax: @exclusive [on|off]";
                    return false;
                }
                res.hasExclusiveDirective = true;
                exclusiveLine = ln;
                res.header.exclusive = (v == "ON" || v == "1" || v == "TRUE");
                continue;
            }

            // Compile-time unrolled repeat block: repeat N { ... }
            if (cmd == "REPEAT") {
                if (toks.size() < 3 || toks.back() != "{") {
                    res.errorLine = ln;
                    res.error = "Syntax: repeat <count> { ... }";
                    return false;
                }
                unsigned count = 0;
                const auto& cs = toks[1];
                const auto [e, ec] = std::from_chars(cs.data(), cs.data() + cs.size(), count);
                if (ec != std::errc{} || e != cs.data() + cs.size() || count < 1 || count > 42) {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = "repeat block count must be 1..42";
                    return false;
                }
                int depth = 1;
                std::size_t closeIdx = end;
                for (std::size_t j = i + 1; j < end; ++j) {
                    for (const auto& t : lines[j].tokens) {
                        if (t == "{") ++depth;
                        else if (t == "}") --depth;
                    }
                    if (depth == 0) {
                        closeIdx = j;
                        break;
                    }
                }
                if (closeIdx == end) {
                    res.errorLine = ln;
                    res.errorToken = 0;
                    res.error = "Unclosed 'repeat' block (missing '}')";
                    return false;
                }
                for (unsigned r = 0; r < count; ++r) {
                    if (!self(self, i + 1, closeIdx))
                        return false;
                }
                i = closeIdx;
                continue;
            }

            // wait / delay / sleep <ms>
            if (cmd == "WAIT" || cmd == "DELAY" || cmd == "SLEEP") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Expected duration after wait (e.g. 'wait 20ms' or 'wait 10..30ms')";
                    return false;
                }
                // "wait 10..30ms flat" is the same as "wait 10..30ms:flat".
                std::string spec = toks[1];
                if (toks.size() >= 3 && spec.find(':') == std::string::npos)
                    spec += ":" + toks[2];
                const auto d = parseDelayTok(ln, 1, spec, "wait");
                if (!d || !addWait(ln, *d))
                    return false;
                pendingFromWait = pendingFromWait || !d->isZero();
                continue;
            }

            // down / press / + <KEY> [delay]
            if (cmd == "DOWN" || cmd == "PRESS" || cmd == "+") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Expected key name after 'down'";
                    return false;
                }
                const auto kc = detail::resolveMacroKey(toks[1]);
                if (!kc) {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = std::format("Unknown key '{}'", toks[1]);
                    return false;
                }
                MacroDelay delay;
                if (toks.size() >= 3) {
                    const auto d = parseDelayTok(ln, 2, toks[2], "delay");
                    if (!d)
                        return false;
                    delay = *d;
                }
                if (!pushEvent(ln, *kc, true, delay))
                    return false;
                continue;
            }

            // up / release / - <KEY> [delay]
            if (cmd == "UP" || cmd == "RELEASE" || cmd == "-") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Expected key name after 'up'";
                    return false;
                }
                const auto kc = detail::resolveMacroKey(toks[1]);
                if (!kc) {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = std::format("Unknown key '{}'", toks[1]);
                    return false;
                }
                MacroDelay delay;
                if (toks.size() >= 3) {
                    const auto d = parseDelayTok(ln, 2, toks[2], "delay");
                    if (!d)
                        return false;
                    delay = *d;
                }
                if (!pushEvent(ln, *kc, false, delay))
                    return false;
                continue;
            }

            // tap <KEY> [hold=15ms] [after=0ms]
            if (cmd == "TAP") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Syntax: tap <KEY> [hold] [after]";
                    return false;
                }
                const auto kc = detail::resolveMacroKey(toks[1]);
                if (!kc) {
                    res.errorLine = ln;
                    res.errorToken = 1;
                    res.error = std::format("Unknown key '{}'", toks[1]);
                    return false;
                }
                MacroDelay hold = MacroDelay::fixed(15 * macroTicksPerMs);
                MacroDelay after;
                if (toks.size() >= 3) {
                    const auto d = parseDelayTok(ln, 2, toks[2], "hold duration");
                    if (!d)
                        return false;
                    hold = *d;
                }
                if (toks.size() >= 4) {
                    const auto d = parseDelayTok(ln, 3, toks[3], "post-tap delay");
                    if (!d)
                        return false;
                    after = *d;
                }
                if (!pushEvent(ln, *kc, true, hold) || !pushEvent(ln, *kc, false, after))
                    return false;
                continue;
            }

            // click [left|right|middle|back|forward] [hold=15ms]
            if (cmd == "CLICK") {
                std::uint16_t kc = 0x7301;
                std::size_t durIdx = 1;
                if (toks.size() >= 2) {
                    const std::string b = detail::toUpperAscii(toks[1]);
                    if (b == "LEFT" || b == "LMB") { kc = 0x7301; durIdx = 2; }
                    else if (b == "RIGHT" || b == "RMB") { kc = 0x7302; durIdx = 2; }
                    else if (b == "MIDDLE" || b == "MMB") { kc = 0x7303; durIdx = 2; }
                    else if (b == "BACK" || b == "MB4") { kc = 0x730B; durIdx = 2; }
                    else if (b == "FORWARD" || b == "MB5") { kc = 0x730A; durIdx = 2; }
                }
                MacroDelay hold = MacroDelay::fixed(15 * macroTicksPerMs);
                if (toks.size() > durIdx) {
                    const auto d = parseDelayTok(ln, durIdx, toks[durIdx], "click duration");
                    if (!d)
                        return false;
                    hold = *d;
                }
                if (!pushEvent(ln, kc, true, hold) || !pushEvent(ln, kc, false, noDelay))
                    return false;
                continue;
            }

            // chord <K1+K2+...> [hold=15ms]
            if (cmd == "CHORD") {
                if (toks.size() < 2) {
                    res.errorLine = ln;
                    res.error = "Syntax: chord <K1+K2+...> [hold]";
                    return false;
                }
                std::vector<std::uint16_t> keys;
                std::size_t p = 0;
                const std::string& spec = toks[1];
                while (p <= spec.size()) {
                    const std::size_t plus = spec.find('+', p);
                    const std::string_view part = (plus == std::string::npos)
                        ? std::string_view(spec).substr(p)
                        : std::string_view(spec).substr(p, plus - p);
                    const auto kc = detail::resolveMacroKey(part);
                    if (!kc) {
                        res.errorLine = ln;
                        res.errorToken = 1;
                        res.error = std::format("Unknown key '{}' in chord", part);
                        return false;
                    }
                    keys.push_back(*kc);
                    if (plus == std::string::npos)
                        break;
                    p = plus + 1;
                }
                MacroDelay hold = MacroDelay::fixed(15 * macroTicksPerMs);
                if (toks.size() >= 3) {
                    const auto d = parseDelayTok(ln, 2, toks[2], "chord hold duration");
                    if (!d)
                        return false;
                    hold = *d;
                }
                for (std::size_t k = 0; k < keys.size(); ++k) {
                    if (!pushEvent(ln, keys[k], true, (k + 1 == keys.size()) ? hold : noDelay))
                        return false;
                }
                for (std::size_t k = keys.size(); k > 0; --k) {
                    if (!pushEvent(ln, keys[k - 1], false, noDelay))
                        return false;
                }
                continue;
            }

            // type "text" [step=10ms]
            if (cmd == "TYPE") {
                if (toks.size() < 2 || toks[1].size() < 2 || toks[1].front() != '"' || toks[1].back() != '"') {
                    res.errorLine = ln;
                    res.error = "Syntax: type \"hello\" [per_key_ms]";
                    return false;
                }
                MacroDelay step = MacroDelay::fixed(10 * macroTicksPerMs);
                if (toks.size() >= 3) {
                    const auto d = parseDelayTok(ln, 2, toks[2], "type step duration");
                    if (!d)
                        return false;
                    step = *d;
                }
                const std::string_view text(toks[1].data() + 1, toks[1].size() - 2);
                for (char ch : text) {
                    const auto [hid, shift] = detail::asciiToHid(ch);
                    if (hid == 0) {
                        res.errorLine = ln;
                        res.error = std::format("Unsupported character '{}' in type string", ch);
                        return false;
                    }
                    if (shift && !pushEvent(ln, 0x00E1, true, noDelay))
                        return false;
                    if (!pushEvent(ln, hid, true, step) || !pushEvent(ln, hid, false, shift ? noDelay : step))
                        return false;
                    if (shift && !pushEvent(ln, 0x00E1, false, step))
                        return false;
                }
                continue;
            }

            res.errorLine = ln;
            res.errorToken = 0;
            res.error = std::format("Unknown command '{}' (use down, up, tap, wait, chord, click, type, repeat)", toks[0]);
            return false;
        }
        return true;
    };

    if (!evalRange(evalRange, 0, lines.size())) {
        res.ok = false;
        return res;
    }

    // An error with no line of its own is reported on line 1, and marks nothing there.
    auto failAt = [&](int lineNo, std::string msg) {
        if (lineNo == 0)
            res.errorToken = macroErrorNoPlace;
        return fail(std::max(lineNo, 1), std::move(msg));
    };

    if (res.events.empty())
        return failAt(0, "Macro has no events — add at least one tap, down/up, chord, click, or type command");

    // A wait after the last event has nothing to delay.
    if (pendingFromWait) {
        res.warnings.push_back(std::format("Line {}: trailing wait ({}) has no effect — use the loop gap to space repeats",
            pendingLine, formatMacroDelay(pending)));
    }

    // Stock firmware (App V1.1.0..V1.1.8) ignores evt[0]'s delay.
    if (!v119 && !res.events.front().delay.isZero()) {
        res.warnings.push_back(std::format("Line {}: leading wait ({}) is ignored before App V1.1.9",
            eventLines.front(), formatMacroDelay(res.events.front().delay)));
        res.events.front().delay = {};
    }

    // Encode limits, and the features only App V1.1.9 understands.
    for (std::size_t i = 0; i < res.events.size(); ++i) {
        auto& d = res.events[i].delay;
        const int ln = eventLines[i];
        if (!v119 && d.needsV119())
            return fail(ln, d.isRandom() ? "Random waits need App V1.1.9 firmware"
                                         : "Sub-millisecond waits need App V1.1.9 firmware");
        if (d.isRandom()) {
            if (d.maxTicks > maxMacroRandUnits) {
                // Over ~512 ms the 12-bit fields switch to whole ms.
                const std::uint32_t lo = (d.minTicks + macroTicksPerMs / 2) / macroTicksPerMs;
                const std::uint32_t hi = (d.maxTicks + macroTicksPerMs / 2) / macroTicksPerMs;
                if (lo > maxMacroRandUnits || hi - lo > maxMacroRandUnits)
                    return fail(ln, "Random wait too large: the minimum and the spread must each stay within 4,095 ms");
                d.minTicks = lo * macroTicksPerMs;
                d.maxTicks = hi * macroTicksPerMs;
            }
        } else if (!d.wholeMs() && d.minTicks > maxMacroTickPayload) {
            return fail(ln, "A sub-millisecond wait must stay under 2,097 s — round it to whole ms");
        }
    }
    if (!v119 && res.header.exclusive)
        return failAt(exclusiveLine, "@exclusive needs App V1.1.9 firmware");
    if (!v119 && res.header.gap125us())
        return failAt(intervalLine, "A sub-millisecond loop gap needs App V1.1.9 firmware");

    // Compute duration & check for keys left held down at the end of the macro.
    std::vector<std::uint16_t> held;
    for (const auto& ev : res.events) {
        res.totalMinTicks += ev.delay.minTicks;
        res.totalMaxTicks += ev.delay.maxTicks;
        if (ev.down) {
            if (std::find(held.begin(), held.end(), ev.keycode) == held.end())
                held.push_back(ev.keycode);
        } else {
            std::erase(held, ev.keycode);
        }
    }
    for (std::uint16_t kc : held) {
        res.warnings.push_back(std::format("Key {} is pressed without a matching 'up' — may stick until next macro",
            macroKeyTokenName(kc)));
    }

    res.ok = true;
    return res;
}

// Where the error in `res` is, as bytes [first, second) of the `source` it was compiled from.
inline std::optional<std::pair<std::size_t, std::size_t>> macroErrorRange(std::string_view source,
                                                                          const MacroCompileResult& res) {
    if (res.ok || res.errorLine < 1 || res.errorToken == macroErrorNoPlace)
        return std::nullopt;
    std::size_t pos = 0;
    for (int ln = 1; ln < res.errorLine; ++ln) {
        pos = source.find('\n', pos);
        if (pos == std::string_view::npos)
            return std::nullopt;
        ++pos;
    }
    const auto toks = detail::lexLine(source.substr(pos, source.find('\n', pos) - pos)).tokens;
    if (toks.empty())
        return std::nullopt;
    if (res.errorToken >= 0 && std::size_t(res.errorToken) < toks.size()) {
        const auto& t = toks[std::size_t(res.errorToken)];
        return std::pair{pos + t.start, pos + t.end};
    }
    return std::pair{pos + toks.front().start, pos + toks.back().end};
}

// What a piece of script is, for syntax highlighting.
enum class MacroTokenKind : std::uint8_t { Comment, Command, Directive, Key, Number, String, Option, Operator };

// Calls mark(start, end, kind) for the pieces of one line (without its newline). It uses the
// compiler's own lexer and parsers, so a misspelled command, key or time gets no mark, and
// neither do extra words the compiler ignores.
template <class Mark> void classifyMacroLine(std::string_view line, Mark&& mark) {
    using enum MacroTokenKind;
    const auto lexed = detail::lexLine(line);
    if (lexed.commentStart < line.size())
        mark(lexed.commentStart, line.size(), Comment);
    const auto& toks = lexed.tokens;
    if (toks.empty())
        return;

    const auto whole = [&](std::size_t i, MacroTokenKind kind) { mark(toks[i].start, toks[i].end, kind); };
    const auto upper = [&](std::size_t i) { return i < toks.size() ? detail::toUpperAscii(toks[i].text) : std::string(); };
    const auto oneOf = [](std::string_view word, std::initializer_list<std::string_view> list) {
        return std::find(list.begin(), list.end(), word) != list.end();
    };
    const auto count = [&](std::size_t i, unsigned max) {
        if (i >= toks.size())
            return;
        const auto& t = toks[i].text;
        unsigned n = 0;
        const auto [e, ec] = std::from_chars(t.data(), t.data() + t.size(), n);
        if (ec == std::errc{} && e == t.data() + t.size() && n >= 1 && n <= max)
            whole(i, Number);
    };
    const auto delay = [&](std::size_t i) {
        if (i >= toks.size() || !detail::parseDelaySpec(toks[i].text))
            return;
        const std::size_t colon = toks[i].text.find(':');
        if (colon == std::string::npos) {
            whole(i, Number);
            return;
        }
        const std::size_t at = toks[i].start + colon;
        mark(toks[i].start, at, Number);
        mark(at, at + 1, Operator);
        mark(at + 1, toks[i].end, Option);
    };
    const auto key = [&](std::size_t i) {
        if (i < toks.size() && detail::resolveMacroKey(toks[i].text))
            whole(i, Key);
    };

    const std::string cmd = upper(0);
    if (cmd == "@MODE") {
        whole(0, Directive);
        const std::string mode = upper(1);
        if (oneOf(mode, {"ONCE", "REPEAT", "TOGGLE", "HOLD", "HOLD_STOP", "HOLD_FINISH", "HOLD_COMPLETE"}))
            whole(1, Option);
        if (mode == "REPEAT")
            count(2, 65535);
    } else if (cmd == "@REPEAT") {
        whole(0, Directive);
        count(1, 65535);
    } else if (cmd == "@INTERVAL") {
        whole(0, Directive);
        if (toks.size() >= 2 && detail::parseDurationTicks(toks[1].text))
            whole(1, Number);
    } else if (cmd == "@EXCLUSIVE") {
        whole(0, Directive);
        if (oneOf(upper(1), {"ON", "OFF", "1", "0", "TRUE", "FALSE"}))
            whole(1, Option);
    } else if (cmd == "REPEAT") {
        whole(0, Command);
        count(1, 42);
        if (toks.size() >= 3 && toks.back().text == "{")
            whole(toks.size() - 1, Operator);
    } else if (cmd == "}") {
        whole(0, Operator);
    } else if (cmd == "WAIT" || cmd == "DELAY" || cmd == "SLEEP") {
        whole(0, Command);
        delay(1);
        // "wait 10..30ms flat"
        if (toks.size() >= 3 && toks[1].text.find(':') == std::string::npos &&
            detail::parseDelaySpec(toks[1].text + ":" + toks[2].text))
            whole(2, Option);
    } else if (oneOf(cmd, {"DOWN", "PRESS", "+", "UP", "RELEASE", "-", "TAP"})) {
        whole(0, Command);
        key(1);
        delay(2);
        if (cmd == "TAP")
            delay(3);
    } else if (cmd == "CLICK") {
        whole(0, Command);
        if (oneOf(upper(1), {"LEFT", "LMB", "RIGHT", "RMB", "MIDDLE", "MMB", "BACK", "MB4", "FORWARD", "MB5"})) {
            whole(1, Key);
            delay(2);
        } else {
            delay(1);
        }
    } else if (cmd == "CHORD") {
        whole(0, Command);
        if (toks.size() >= 2) {
            const std::string& spec = toks[1].text;
            for (std::size_t p = 0;;) {
                const std::size_t plus = std::min(spec.find('+', p), spec.size());
                if (detail::resolveMacroKey(std::string_view(spec).substr(p, plus - p)))
                    mark(toks[1].start + p, toks[1].start + plus, Key);
                if (plus == spec.size())
                    break;
                mark(toks[1].start + plus, toks[1].start + plus + 1, Operator);
                p = plus + 1;
            }
        }
        delay(2);
    } else if (cmd == "TYPE") {
        whole(0, Command);
        if (toks.size() >= 2 && toks[1].text.front() == '"')
            whole(1, String);
        delay(2);
    }
}

// Script text for an event list (inverse of compileMacroDsl).
inline std::string decompileMacroDsl(const std::vector<MacroEvent>& events, const MacroHeader& header) {
    std::string out;
    switch (header.loopMode) {
    case MacroLoopMode::FixedRepeat:
        if (header.repeatCount <= 1)
            out += "@mode once\n";
        else
            out += std::format("@mode repeat {}\n", header.repeatCount);
        break;
    case MacroLoopMode::Toggle:     out += "@mode toggle\n"; break;
    case MacroLoopMode::HoldStop:   out += "@mode hold\n"; break;
    case MacroLoopMode::HoldFinish: out += "@mode hold_finish\n"; break;
    }
    if (header.intervalTicks > 0)
        out += std::format("@interval {}\n", formatMacroTicks(header.intervalTicks));
    if (header.exclusive)
        out += "@exclusive\n";
    out += "\n";

    for (std::size_t i = 0; i < events.size(); ++i) {
        const auto& e = events[i];
        if (!e.delay.isZero())
            out += std::format("wait {}\n", formatMacroDelay(e.delay));
        if (e.down && i + 1 < events.size() && !events[i + 1].down && events[i + 1].keycode == e.keycode) {
            out += std::format("tap {} {}\n", macroKeyTokenName(e.keycode), formatMacroDelay(events[i + 1].delay));
            ++i;
            continue;
        }
        out += std::format("{} {}\n", e.down ? "down" : "up", macroKeyTokenName(e.keycode));
    }
    return out;
}

} // namespace mg75
