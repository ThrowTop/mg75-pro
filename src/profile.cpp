#include "profile.h"

#include "hid_internal.h"
#include "json.h"
#include "lights.h"
#include "keycodes.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <thread>

namespace mg75 {
namespace {

using hid::Byte;
using hid::Packet;
using hid::ParamEntry;

constexpr std::uint8_t escHid = 0x29;
constexpr std::uint16_t factoryResetKeycode = 0xF100; // stock binding: FN2+Esc, held
constexpr std::uint16_t transparentKeycode = 0x0001;

constexpr std::array<const char*, 4> layerNames = {"Standard", "FN", "FN2", "FN3"};
constexpr std::array<const char*, 10> keyTypeNames = {"Normal", "DKS", "MPT", "Mod-Tap", "Toggle", "End", "Macro",
    "Combo", "SOCD", "SOCD Deepest Key"};

const char* keyTypeName(Byte t) { return t < keyTypeNames.size() ? keyTypeNames[t] : "Unknown"; }

std::uint16_t defaultMap(std::uint8_t hid, int layer) {
    if (layer == 0)
        return hid;
    if (layer == 1)
        return defaultFnKeycode(hid);
    return layer == 2 && hid == escHid ? factoryResetKeycode : transparentKeycode;
}

std::uint16_t u16(const Byte* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
Byte lo(unsigned v) { return static_cast<Byte>(v & 0xFFu); }
Byte hi(unsigned v) { return static_cast<Byte>((v >> 8) & 0xFFu); }

// Modes the app can write itself. The others keep their contents in selectors 9..16 and tables it
// does not read.
bool isAdvancedType(Byte t) { return (t >= 1 && t <= 5) || t == 7 || t > 9; }

std::string mm(unsigned um) { return std::format("{:.2f}", um / 1000.0); }

std::string joinNames(const std::vector<std::string>& names, std::size_t limit = 10) {
    std::string out;
    for (std::size_t i = 0; i < names.size() && i < limit; ++i)
        out += (i ? ", " : "") + names[i];
    if (names.size() > limit)
        out += std::format(" +{} more", names.size() - limit);
    return out;
}

const SocdPair* findPair(const std::vector<SocdPair>& v, const SocdPair& p) {
    for (const auto& s : v)
        if (std::minmax(s.keyA, s.keyB) == std::minmax(p.keyA, p.keyB))
            return &s;
    return nullptr;
}

const ProfileMacro* findMacro(const std::vector<ProfileMacro>& v, int slot) {
    for (const auto& m : v)
        if (m.slot == slot)
            return &m;
    return nullptr;
}

// SOCD keys pair either way round and the keyboard may list them in any order.
bool samePairs(const std::vector<SocdPair>& a, const std::vector<SocdPair>& b) {
    return a.size() == b.size() && std::ranges::all_of(a, [&](const SocdPair& p) {
        const auto* q = findPair(b, p);
        return q && *q == p;
    });
}

bool sameMacros(const std::vector<ProfileMacro>& a, const std::vector<ProfileMacro>& b) {
    return a.size() == b.size() && std::ranges::all_of(a, [&](const ProfileMacro& m) {
        const auto* q = findMacro(b, m.slot);
        return q && q->sameOnDevice(m);
    });
}

} // namespace

bool ProfileData::sameSettings(const ProfileData& o) const {
    for (std::size_t i = 0; i < keyCount; ++i)
        if (keymap[i].configurable && keys[i] != o.keys[i])
            return false;
    return rateIdx == o.rateIdx && block == o.block && globalActUm == o.globalActUm &&
           samePairs(socd, o.socd) && sameMacros(macros, o.macros) && keyColors == o.keyColors;
}

ProfileData defaultProfile() {
    ProfileData p;
    // cmd 0x18 bytes 5..46 of an untouched slot (P2..P4 on App V1.1.12, 2026-12-21).
    p.block = {0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF,
        0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0x01, 0x04, 0x01, 0x03, 0, 0};
    for (std::size_t i = 0; i < keyCount; ++i)
        for (int l = 0; l < 4; ++l)
            p.keys[i].map[l] = keymap[i].configurable ? defaultMap(keymap[i].hid, l) : ProfileKey{}.map[l];
    return p;
}

namespace {

// The Fn action can be replaced by a profile key without losing anything the user set.
bool freeForProfileKey(const ProfileKey& k, const ProfileShortcut& s) {
    return k.map[1] == 0 || k.map[1] == transparentKeycode || k.map[1] == defaultFnKeycode(s.hid);
}

} // namespace

int missingProfileKeys(const ProfileData& p) {
    return static_cast<int>(std::ranges::count_if(
        profileShortcuts, [&](const ProfileShortcut& s) { return freeForProfileKey(p.keys[*findKeyByHid(s.hid)], s); }));
}

int addProfileKeys(ProfileData& p) {
    int n = 0;
    for (const auto& s : profileShortcuts)
        if (auto& k = p.keys[*findKeyByHid(s.hid)]; freeForProfileKey(k, s)) {
            k.map[1] = s.keycode;
            ++n;
        }
    return n;
}

// ----------------------------------------------------------------------------------------------
// Diff

namespace {

KeyConfig toConfig(const ProfileKey& k) {
    KeyConfig c;
    c.mode = k.mode;
    c.sel5 = k.sel5;
    c.sel6 = k.sel6;
    c.sel7 = k.sel7;
    return c;
}

std::string intentText(const ProfileKey& k) {
    const auto c = toConfig(k);
    if (!c.intentEnabled())
        return "off";
    std::string s = std::format("{} mm @ {} mm/s", mm(c.intentDMinUm()), c.intentVThresh());
    if (const auto rf = c.intentRtFastUm(); rf != 0)
        s += std::format(" (fast RT {})", mm(rf));
    return s;
}

// Whether the key feels different from a factory one: Fixed at the factory depth does not.
bool isTuned(const ProfileKey& k, std::uint16_t globalActUm) {
    static constexpr ProfileKey def;
    const auto h = k.mode & 0x30u;
    return h == 0x20u || (h == 0 ? globalActUm : k.actUm) != def.actUm || k.topDzUm != def.topDzUm ||
           k.botDzUm != def.botDzUm || toConfig(k).intentEnabled();
}

bool isRemapped(std::size_t i, const ProfileKey& k) {
    const Byte hid = keymap[i].hid, type = k.keyType();
    if (type != 0 && type != 8 && type != 9)
        return true;
    for (int l = 0; l < 4; ++l)
        if (k.map[l] != defaultMap(hid, l) &&
            !(l == 1 && std::ranges::any_of(profileShortcuts,
                            [&](const ProfileShortcut& s) { return s.hid == hid && s.keycode == k.map[1]; })))
            return true;
    return false;
}

const char* modeText(Byte mode) {
    const auto h = mode & 0x30u;
    return h == 0x20u ? "Rapid Trigger" : h == 0x10u ? "Fixed" : "Global";
}

std::string keyChange(const ProfileKey& a, const ProfileKey& b) {
    std::vector<std::string> parts;
    auto add = [&](const char* what, const std::string& x, const std::string& y) {
        parts.push_back(std::format("{} {} → {}", what, x, y));
    };
    if (a.keyType() != b.keyType())
        add("Type", keyTypeName(a.keyType()), keyTypeName(b.keyType()));
    if ((a.mode & 0xF0u) != (b.mode & 0xF0u))
        add("Mode", modeText(a.mode), modeText(b.mode));
    if (a.actUm != b.actUm)
        add("Actuation", mm(a.actUm), mm(b.actUm) + " mm");
    if (a.rtPressUm != b.rtPressUm || a.rtReleaseUm != b.rtReleaseUm)
        add("RT", mm(a.rtPressUm) + "/" + mm(a.rtReleaseUm), mm(b.rtPressUm) + "/" + mm(b.rtReleaseUm) + " mm");
    if (a.topDzUm != b.topDzUm || a.botDzUm != b.botDzUm)
        add("Deadzones", mm(a.topDzUm) + "/" + mm(a.botDzUm), mm(b.topDzUm) + "/" + mm(b.botDzUm) + " mm");
    if (a.sel5 != b.sel5 || a.sel6 != b.sel6 || a.sel7 != b.sel7) {
        const auto ia = intentText(a), ib = intentText(b);
        const bool ba = toConfig(a).rtBelowActOnly(), bb = toConfig(b).rtBelowActOnly();
        if (ia != ib)
            add("Intent", ia, ib);
        if (ba != bb)
            add("RT below actuation only", ba ? "on" : "off", bb ? "on" : "off");
        if (ia == ib && ba == bb)
            add("Selectors 5/6/7", std::format("{}/{}/{}", a.sel5, a.sel6, a.sel7),
                std::format("{}/{}/{}", b.sel5, b.sel6, b.sel7));
    }
    for (int l = 0; l < 4; ++l)
        if (a.map[l] != b.map[l])
            add(layerNames[l], formatKeycodeName(a.map[l]), formatKeycodeName(b.map[l]));
    if (a.rsPairHid != b.rsPairHid)
        add("Deepest Key partner", a.rsPairHid ? keyNameByHid(a.rsPairHid) : "none", b.rsPairHid ? keyNameByHid(b.rsPairHid) : "none");
    if (a.macroSlot != b.macroSlot || a.macroCount != b.macroCount) {
        auto t = [](const ProfileKey& k) {
            return k.macroSlot == 0xFF ? std::string("none") : std::format("slot {} ({} events)", k.macroSlot, k.macroCount);
        };
        add("Macro", t(a), t(b));
    }
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i)
        out += (i ? " · " : "") + parts[i];
    return out;
}

std::string socdText(const SocdPair& p) {
    if (p.mode != 4) {
        constexpr std::array<const char*, 4> names = {"Last input", "B priority", "A priority", "Neutral"};
        return std::format("{} (delay {}, flags {:02X}, {:04X}/{:04X})", p.mode < 4 ? names[p.mode] : "Unknown", p.delay,
            p.flags, p.kcA, p.kcB);
    }
    return std::format("Depth + overlap {:.3f}–{:.3f} ms, {} µm hysteresis, {}, {}", p.ovMinTicks() * 0.125,
        p.ovMaxTicks() * 0.125, p.hystUm(), p.uniformDist() ? "uniform" : "bell",
        p.bothCancel() ? "both-cancel" : "last-to-bottom");
}

} // namespace

std::string profileSummary(const ProfileData& p) {
    static const ProfileData def = defaultProfile();
    int tuned = 0, remapped = 0, rs = 0;
    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable)
            continue;
        tuned += isTuned(p.keys[i], p.globalActUm);
        remapped += isRemapped(i, p.keys[i]);
        rs += p.keys[i].keyType() == 9;
    }
    std::vector<std::string> parts;
    auto count = [&](std::size_t n, const char* one, const char* many) {
        if (n > 0)
            parts.push_back(std::format("{} {}", n, n == 1 ? one : many));
    };
    count(static_cast<std::size_t>(tuned), "tuned key", "tuned keys");
    count(static_cast<std::size_t>(remapped), "remapped key", "remapped keys");
    count(p.socd.size(), "SOCD pair", "SOCD pairs");
    count(static_cast<std::size_t>(rs / 2), "Deepest Key pair", "Deepest Key pairs");
    count(p.macros.size(), "macro", "macros");
    if (p.superResponsive())
        parts.push_back("Super-Responsive");
    if (p.rawAdc())
        parts.push_back("raw ADC");
    if (p.rateIdx != def.rateIdx)
        parts.push_back(std::format("{} Hz", pollingRatesHz[static_cast<std::size_t>(std::clamp(p.rateIdx, 0, 6))]));
    auto light = p.block;
    light[41 - 5] &= static_cast<Byte>(~0x30u); // the two performance flags
    if (light != def.block)
        parts.push_back("own lighting");
    std::string out;
    for (const auto& s : parts)
        out += (out.empty() ? "" : " · ") + s;
    return out;
}

std::vector<ProfileChange> diffProfiles(const ProfileData& from, const ProfileData& to) {
    std::vector<ProfileChange> out;
    if (from.rateIdx != to.rateIdx)
        out.push_back({"Polling rate", std::format("{} → {} Hz", pollingRatesHz[from.rateIdx], pollingRatesHz[to.rateIdx])});
    if (from.superResponsive() != to.superResponsive())
        out.push_back({"Super-Responsive", to.superResponsive() ? "off → on" : "on → off"});
    if (from.rawAdc() != to.rawAdc())
        out.push_back({"1-frame raw ADC", to.rawAdc() ? "off → on" : "on → off"});
    if (from.globalActUm != to.globalActUm)
        out.push_back({"Global actuation", std::format("{} → {} mm", mm(from.globalActUm), mm(to.globalActUm))});

    // Lighting: name the settings the app shows, then mention the rest of the block.
    std::vector<std::string> light;
    auto field = [&](const char* name, int i, unsigned mask = 0xFF) {
        const unsigned a = from.blockByte(i) & mask, b = to.blockByte(i) & mask;
        if (a != b)
            light.push_back(mask == 0xFF ? std::format("{} {} → {}", name, a, b) : std::format("{} {}", name, b ? "on" : "off"));
    };
    field("backlight", 41, 0x01);
    field("direction", 41, 0x02);
    field("brightness", 42);
    field("effect", 43);
    field("speed", 44);
    const auto oldColor = staticColor(from.block), newColor = staticColor(to.block);
    const auto colorName = [](std::uint32_t c) { return c == rainbowColor ? std::string("rainbow") : std::format("#{:06X}", c); };
    if (oldColor != newColor)
        light.push_back(std::format("colour {} → {}", colorName(oldColor), colorName(newColor)));
    bool other = (from.blockByte(41) & 0xCCu) != (to.blockByte(41) & 0xCCu);
    for (int i = 5; i <= 46; ++i)
        if ((i < 41 || i > 44) && !(oldColor != newColor && ((i >= 9 && i <= 11) || i == 46)))
            other |= from.blockByte(i) != to.blockByte(i);
    if (other)
        light.push_back("other effect settings");
    if (!light.empty())
        out.push_back({"Lighting", joinNames(light, light.size())});
    if (from.keyColors != to.keyColors) {
        std::string text = "not saved in this profile";
        if (to.keyColors && from.keyColors) {
            int n = 0;
            for (std::size_t i = 0; i < keyCount; ++i)
                n += (*from.keyColors)[i] != (*to.keyColors)[i];
            text = std::format("{} key{} recoloured", n, n == 1 ? "" : "s");
        } else if (to.keyColors) {
            text = "replaced (the app does not know the current ones, so a backup cannot bring them back)";
        }
        out.push_back({"Key colours", text});
    }

    std::vector<std::pair<std::string, std::vector<std::string>>> groups;
    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable || from.keys[i] == to.keys[i])
            continue;
        const auto text = keyChange(from.keys[i], to.keys[i]);
        auto it = std::ranges::find(groups, text, [](const auto& g) { return g.first; });
        if (it == groups.end())
            it = groups.insert(groups.end(), {text, {}});
        it->second.push_back(keymap[i].name);
    }
    for (const auto& [text, names] : groups)
        out.push_back({names.size() == keyCount - 1 ? "All keys" : joinNames(names), text});

    auto pairName = [](const SocdPair& p) {
        return std::format("SOCD {} + {}", keyNameByHid(p.keyA), keyNameByHid(p.keyB));
    };
    for (const auto& p : to.socd) {
        const auto* q = findPair(from.socd, p);
        if (!q)
            out.push_back({pairName(p), "added: " + socdText(p)});
        else if (*q != p)
            out.push_back({pairName(p), socdText(*q) + " → " + socdText(p) + (q->keyA != p.keyA ? " (A/B swapped)" : "")});
    }
    for (const auto& p : from.socd)
        if (!findPair(to.socd, p))
            out.push_back({pairName(p), "removed"});

    auto macroName = [](const ProfileMacro& m) {
        return m.name.empty() ? std::format("Macro slot {}", m.slot) : std::format("Macro slot {} ({})", m.slot, m.name);
    };
    for (const auto& m : to.macros) {
        const auto* q = findMacro(from.macros, m.slot);
        if (!q)
            out.push_back({macroName(m), std::format("added: {} events", m.events.size())});
        else if (!q->sameOnDevice(m))
            out.push_back({macroName(m), std::format("replaced: {} → {} events", q->events.size(), m.events.size())});
    }
    for (const auto& m : from.macros)
        if (!findMacro(to.macros, m.slot))
            out.push_back({macroName(m), "removed"});
    return out;
}

// ----------------------------------------------------------------------------------------------
// Fitting to a firmware version

ProfileData adaptProfile(const ProfileData& p, int fw, std::vector<std::string>& warnings) {
    ProfileData out = p;
    std::vector<std::string> advanced, broken, belowAct, intent, reset;
    std::set<Byte> socdKeys;

    // SOCD: both keys must exist, and a key can only be in one pair.
    std::erase_if(out.socd, [&](const SocdPair& s) {
        const auto a = findKeyByHid(s.keyA), b = findKeyByHid(s.keyB);
        const auto name = std::format("{}+{}", keyNameByHid(s.keyA), keyNameByHid(s.keyB));
        if (!a || !b || s.keyA == s.keyB || !keymap[*a].configurable || !keymap[*b].configurable || s.mode > 4 ||
            socdKeys.contains(s.keyA) || socdKeys.contains(s.keyB)) {
            broken.push_back("SOCD " + name);
            return true;
        }
        if (s.mode == 4 && fw < 10105) {
            warnings.push_back(std::format("SOCD {}: Depth + Overlap needs App V1.1.5 firmware, so the pair is left out.", name));
            return true;
        }
        socdKeys.insert({s.keyA, s.keyB});
        return false;
    });

    const bool macrosOk = fw >= appV1110;
    const bool hadMacros = !out.macros.empty();
    if (!macrosOk)
        out.macros.clear();
    std::ranges::sort(out.macros, {}, &ProfileMacro::slot);
    // A chain must lead to a macro that is in the profile.
    for (auto& m : out.macros)
        if ((m.flags & 0x01u) != 0 && !findMacro(out.macros, m.flags >> 4)) {
            m.flags &= 0x0Eu;
            broken.push_back(std::format("the link from macro slot {}", m.slot));
        }

    for (std::size_t i = 0; i < keyCount; ++i) {
        auto& k = out.keys[i];
        const auto hid = keymap[i].hid;
        if (!keymap[i].configurable) {
            k = {};
            continue;
        }
        const std::string name = keymap[i].name;
        const auto setNormal = [&] { k.mode &= 0x30u; };
        k.mode &= 0x3Fu;
        if ((k.mode & 0x30u) == 0x30u)
            k.mode &= 0x2Fu;

        if (isAdvancedType(k.keyType())) {
            advanced.push_back(std::format("{} ({})", name, keyTypeName(k.keyType())));
            if (k.keyType() == 1 || k.keyType() == 2) { // their selectors 5..7 are travel points
                k.sel5 = 1000;
                k.sel6 = 2000;
                k.sel7 = 3000;
            }
            setNormal();
        }
        if (socdKeys.contains(hid)) {
            k.mode = static_cast<Byte>((k.mode & 0x30u) | 8u);
        } else if (k.keyType() == 8) {
            setNormal();
        }
        if (k.keyType() == 9) {
            const auto o = findKeyByHid(k.rsPairHid);
            if (!o || *o == i || p.keys[*o].keyType() != 9 || p.keys[*o].rsPairHid != hid || socdKeys.contains(k.rsPairHid)) {
                broken.push_back("Deepest Key " + name);
                setNormal();
            }
        }
        if (k.keyType() == 6 && !findMacro(out.macros, k.macroSlot)) {
            if (macrosOk)
                broken.push_back("the macro on " + name);
            setNormal();
        }
        if (k.keyType() != 9)
            k.rsPairHid = 0;
        if (k.keyType() != 6) {
            k.macroSlot = 0xFF;
            k.macroCount = 0;
        }

        for (int l = 0; l < 4; ++l) {
            auto& code = k.map[l];
            if (isLayerMacroKeycode(code) && !findMacro(out.macros, code & 0x0F)) {
                if (macrosOk)
                    broken.push_back(std::format("the {} macro on {}", layerNames[l], name));
                code = defaultMap(hid, l);
            }
            // Never put the firmware's Factory Reset key anywhere stock does not have it.
            if (code == factoryResetKeycode && code != defaultMap(hid, l)) {
                reset.push_back(std::format("{} {}", layerNames[l], name));
                code = defaultMap(hid, l);
            }
        }

        if (fw < appV1111 && sel5HasRtBelowAct(k.sel5)) {
            belowAct.push_back(name);
            k.sel5 = static_cast<std::uint16_t>(k.sel5 - sel5RtBelowActFlag);
            if (k.sel5 < 20)
                k.sel5 = 1000;
        }
        if (fw < 10106 && toConfig(k).intentEnabled()) {
            intent.push_back(name);
            k.sel5 = 1000;
            k.sel6 = 2000;
            k.sel7 = 3000;
        }
        k.sel5 = std::clamp<std::uint16_t>(k.sel5, 5, 3500);
        k.sel6 = std::clamp<std::uint16_t>(k.sel6, 5, 3500);
        k.sel7 = std::clamp<std::uint16_t>(k.sel7, 5, 3500);
        k.actUm = std::clamp<std::uint16_t>(k.actUm, 100, 3400);
        k.rtPressUm = std::clamp<std::uint16_t>(k.rtPressUm, 10, 2000);
        k.rtReleaseUm = std::clamp<std::uint16_t>(k.rtReleaseUm, 10, 2000);
        k.topDzUm = std::clamp<std::uint16_t>(k.topDzUm, 0, 1000);
        k.botDzUm = std::clamp<std::uint16_t>(k.botDzUm, 0, 1000);
    }
    // Dropping one half of an RS pair leaves the other half alone.
    for (std::size_t i = 0; i < keyCount; ++i)
        if (out.keys[i].keyType() == 9 && out.keys[*findKeyByHid(out.keys[i].rsPairHid)].keyType() != 9) {
            out.keys[i].mode &= 0x30u;
            out.keys[i].rsPairHid = 0;
        }

    // The keyboard only keeps macros something plays, so leave out the unused ones.
    std::set<int> used;
    for (const auto& k : out.keys) {
        if (k.keyType() == 6)
            used.insert(k.macroSlot);
        for (auto code : k.map)
            if (isLayerMacroKeycode(code))
                used.insert(code & 0x0F);
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& m : out.macros)
            if (used.contains(m.slot) && (m.flags & 0x01u) != 0)
                grew |= used.insert(m.flags >> 4).second;
    }
    std::erase_if(out.macros, [&](const ProfileMacro& m) { return !used.contains(m.slot); });

    out.rateIdx = std::clamp(out.rateIdx, 0, 6);
    out.globalActUm = std::clamp<std::uint16_t>(out.globalActUm, 100, 3400);
    out.setBlockByte(42, std::min<Byte>(out.blockByte(42), 4));
    out.setBlockByte(43, std::min<Byte>(out.blockByte(43), 21));
    out.setBlockByte(44, std::min<Byte>(out.blockByte(44), 4));

    auto warn = [&](const std::vector<std::string>& names, std::string_view text) {
        if (!names.empty())
            warnings.push_back(joinNames(names) + ": " + std::string(text));
    };
    warn(advanced, "the app cannot copy this key type, so these become normal keys.");
    warn(broken, "incomplete in this profile, so left out.");
    warn(reset, "Factory Reset is not copied to this key. The default is used.");
    warn(belowAct, "\"RT below actuation only\" needs App V1.1.11 firmware, so it is left off.");
    warn(intent, "Intent Trigger needs App V1.1.6 firmware, so it is left off.");
    if (!macrosOk && hadMacros)
        warnings.push_back("Macros need App V1.1.10 firmware, so they are left out.");
    if (fw < appV119 && out.rawAdc()) {
        out.setBlockByte(41, static_cast<Byte>(out.blockByte(41) & ~0x20u));
        warnings.push_back("1-frame raw ADC needs App V1.1.9 firmware, so it is left off.");
    }
    if (fw < 10107 && out.superResponsive())
        warnings.push_back("Super-Responsive Mode does nothing before App V1.1.7 firmware.");
    return out;
}

std::string unsavedContentWarning(const ProfileData& p) {
    std::vector<std::string> names;
    for (std::size_t i = 0; i < keyCount; ++i)
        if (keymap[i].configurable && isAdvancedType(p.keys[i].keyType()))
            names.push_back(std::format("{} ({})", keymap[i].name, keyTypeName(p.keys[i].keyType())));
    if (names.empty())
        return {};
    return joinNames(names) + ": set up outside this app. The backup cannot bring these back.";
}

// ----------------------------------------------------------------------------------------------
// Keyboard

namespace {

std::vector<Byte> configurableHids() {
    std::vector<Byte> out;
    for (const auto& k : keymap)
        if (k.configurable)
            out.push_back(k.hid);
    return out;
}

std::vector<Byte> slotHeaderMsg(Byte rw, Byte slot, std::array<Byte, 9> rest = {}) {
    std::vector<Byte> m = {0x5C, 0, 0x21, 0, rw, static_cast<Byte>(0xF0u | slot)};
    m.insert(m.end(), rest.begin(), rest.end());
    return m;
}

bool readMacroSlot(hid::Transaction& t, int slot, ProfileMacro& m, std::string& err) {
    Packet r{};
    if (!t.cmd(slotHeaderMsg(0, static_cast<Byte>(slot)), r, err, "cmd 0x21 slot header read"))
        return false;
    // [.. status, hid, p2, flags, act_cnt, loop_mode, rep u16, gap u24]
    m.slot = static_cast<Byte>(slot);
    m.flags = r[7];
    m.loopMode = r[9];
    m.repeat = u16(&r[10]);
    m.gap = r[12] | (r[13] << 8) | (static_cast<std::uint32_t>(r[14]) << 16);
    m.events.clear();
    for (std::size_t off = 0; off < maxMacroEvents; off += 9) {
        const auto n = static_cast<Byte>(std::min<std::size_t>(9, maxMacroEvents - off));
        if (!t.cmd({0x5C, 0, 0x20, 0, 0x00, static_cast<Byte>(off), static_cast<Byte>(0x80 | slot), n}, r, err,
                "cmd 0x20 slot events read"))
            return false;
        for (int i = 0; i < n; ++i) {
            const Byte* e = &r[8 + i * 6];
            const auto kc = u16(e);
            if (kc == 0 || kc == 0xFFFF)
                return true;
            m.events.push_back({kc, static_cast<std::uint32_t>(u16(e + 2)) | (static_cast<std::uint32_t>(u16(e + 4)) << 16)});
        }
    }
    return true;
}

std::string readActive(hid::Transaction& t, ProfileData& p) {
    std::string err;
    p = {};
    p.firmware = t.version();
    if (p.firmware.empty())
        return "The keyboard did not report its firmware version";
    const int fw = parseAppVersion(p.firmware);

    Packet r{};
    if (!t.readRate(p.rateIdx, err) || !t.readGlobalBlock(r, err))
        return err;
    std::copy_n(r.begin() + 5, p.block.size(), p.block.begin());
    if (!t.cmd({0x5C, 0, 0x29, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, r, err, "cmd 0x29 read"))
        return err;
    p.globalActUm = u16(&r[7]);

    const auto hids = configurableHids();
    std::array<std::uint16_t, 256> v{};
    auto each = [&](Byte sel, auto&& put) {
        if (!t.readParams(hids, sel, v, err))
            return false;
        for (std::size_t i = 0; i < keyCount; ++i)
            if (keymap[i].configurable)
                put(p.keys[i], v[keymap[i].hid]);
        return true;
    };
    for (Byte l = 0; l < 4; ++l)
        if (!each(l, [l](ProfileKey& k, std::uint16_t x) { k.map[l] = x; }))
            return err;
    if (!each(8, [](ProfileKey& k, std::uint16_t x) { k.mode = static_cast<Byte>(x & 0x3Fu); }) ||
        !each(4, [](ProfileKey& k, std::uint16_t x) { k.actUm = x; }) ||
        !each(5, [](ProfileKey& k, std::uint16_t x) { k.sel5 = x; }) ||
        !each(6, [](ProfileKey& k, std::uint16_t x) { k.sel6 = x; }) ||
        !each(7, [](ProfileKey& k, std::uint16_t x) { k.sel7 = x; }) ||
        !each(20, [](ProfileKey& k, std::uint16_t x) { k.rtPressUm = x; }) ||
        !each(21, [](ProfileKey& k, std::uint16_t x) { k.rtReleaseUm = x; }) ||
        !each(22, [](ProfileKey& k, std::uint16_t x) { k.topDzUm = x; }) ||
        !each(23, [](ProfileKey& k, std::uint16_t x) { k.botDzUm = x; }))
        return err;

    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable)
            continue;
        auto& k = p.keys[i];
        const Byte h = keymap[i].hid;
        if (k.keyType() == 8) {
            if (!t.cmd({0x5C, 0, 0x2C, 0, 0x00, h, 0x00}, r, err, "cmd 0x2C read"))
                return err;
            SocdPair s;
            s.keyA = r[5];
            s.keyB = r[6];
            s.kcA = u16(&r[7]);
            s.kcB = u16(&r[9]);
            s.flags = r[11];
            s.mode = r[12];
            s.delay = r[13];
            if (s.keyA != 0 && s.keyB != 0 && !findPair(p.socd, s))
                p.socd.push_back(s);
        } else if (k.keyType() == 9) {
            if (!t.cmd({0x5C, 0, 0x2D, 0, 0x00, h, 0x00}, r, err, "cmd 0x2D read"))
                return err;
            k.rsPairHid = r[6] == 0xFF ? Byte{0} : r[6];
        } else if (k.keyType() == 6 && fw >= appV1110) {
            if (!t.cmd({0x5C, 0, 0x21, 0, 3, 0xF0, h, 0, 0, 0, 0, 0, 0, 0, 0, 0}, r, err, "cmd 0x21 key slot"))
                return err;
            k.macroSlot = r[7];
            k.macroCount = r[8];
        }
    }

    if (fw >= appV1110) {
        if (!t.cmd({0x5C, 0, 0x21, 0, 4, 0xF0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, r, err, "cmd 0x21 used slots"))
            return err;
        const unsigned used = u16(&r[10]);
        for (int slot = 0; slot < 16; ++slot)
            if (used & (1u << slot)) {
                ProfileMacro m;
                if (!readMacroSlot(t, slot, m, err))
                    return err;
                p.macros.push_back(std::move(m));
            }
    }
    return {};
}

bool writeMacroSlot(hid::Transaction& t, const ProfileMacro& m, std::string& err) {
    auto events = m.events;
    if (events.size() < maxMacroEvents)
        events.push_back({0, 0x08000000u}); // terminator, as writeKeyMacro sends it
    Packet r{};
    for (std::size_t off = 0; off < events.size(); off += 9) {
        const auto n = std::min<std::size_t>(9, events.size() - off);
        std::vector<Byte> msg = {0x5C, 0, 0x20, 0, 0x01, static_cast<Byte>(off), static_cast<Byte>(0x80u | m.slot),
            static_cast<Byte>(n)};
        for (std::size_t i = 0; i < n; ++i) {
            const auto [kc, w] = events[off + i];
            for (Byte b : {lo(kc), hi(kc), lo(w), hi(w), lo(w >> 16), hi(w >> 16)})
                msg.push_back(b);
        }
        if (!t.cmd(msg, r, err, "cmd 0x20 slot events"))
            return false;
    }
    const Byte n = static_cast<Byte>(m.events.size());
    if (!t.cmd(slotHeaderMsg(1, m.slot, {n, m.flags, n, m.loopMode, lo(m.repeat), hi(m.repeat), lo(m.gap), hi(m.gap),
                                            lo(m.gap >> 16)}),
            r, err, "cmd 0x21 slot header"))
        return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(45)); // the header write saves 8 KB to flash
    return true;
}

// Writes `p` to the active slot. `cur` is what the slot holds now.
std::string writeActive(hid::Transaction& t, const ProfileData& p, const ProfileData& cur) {
    std::string err;
    Packet r{};
    const auto hids = configurableHids();
    std::vector<ParamEntry> e;

    // Plain keys first: this ends every SOCD, RS and macro binding before the new ones go in.
    for (std::size_t i = 0; i < keyCount; ++i)
        if (keymap[i].configurable)
            e.push_back({keymap[i].hid, 8, static_cast<std::uint16_t>(p.keys[i].mode & 0x30u)});
    if (!t.writeParams(e, err))
        return err;

    for (const auto& m : p.macros) {
        const auto* old = findMacro(cur.macros, m.slot);
        if ((!old || !old->sameOnDevice(m)) && !writeMacroSlot(t, m, err))
            return err;
    }

    // cmd 0x29 also sets the actuation of every Global-mode key, so it goes before the keys.
    if (p.globalActUm != cur.globalActUm) {
        if (!t.cmd({0x5C, 0, 0x29, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, r, err, "cmd 0x29 read"))
            return err;
        if (!t.cmd({0x5C, 0, 0x29, 0, 1, r[5], r[6], lo(p.globalActUm), hi(p.globalActUm), r[9], r[10], r[11], r[12]}, r,
                err, "cmd 0x29 write"))
            return err;
    }

    e.clear();
    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable)
            continue;
        const Byte h = keymap[i].hid;
        const auto& k = p.keys[i];
        for (Byte l = 0; l < 4; ++l)
            e.push_back({h, l, k.map[l]});
        e.insert(e.end(), {{h, 4, k.actUm}, {h, 5, k.sel5}, {h, 6, k.sel6}, {h, 7, k.sel7}, {h, 20, k.rtPressUm},
                              {h, 21, k.rtReleaseUm}, {h, 22, k.topDzUm}, {h, 23, k.botDzUm}});
    }
    if (!t.writeParams(e, err))
        return err;

    for (std::size_t i = 0; i < keyCount; ++i) {
        const auto& k = p.keys[i];
        const Byte h = keymap[i].hid;
        if (k.keyType() == 6 &&
            !t.cmd(slotHeaderMsg(2, k.macroSlot, {h, 0, k.macroCount, 0, 0, 0, 0, 0, 0}), r, err, "cmd 0x21 bind macro"))
            return err;
        if (k.keyType() == 9 && h < k.rsPairHid &&
            !t.cmd({0x5C, 0, 0x2D, 0, 0x01, h, k.rsPairHid, k.rsPairHid, h}, r, err, "cmd 0x2D write"))
            return err;
    }
    for (const auto& s : p.socd)
        if (!t.cmd({0x5C, 0, 0x2C, 0, 0x01, s.keyA, s.keyB, lo(s.kcA), hi(s.kcA), lo(s.kcB), hi(s.kcB), s.flags, s.mode,
                       s.delay},
                r, err, "cmd 0x2C write"))
            return err;

    if (p.block != cur.block) {
        Packet b{};
        std::ranges::copy(p.block, b.begin() + 5);
        if (parseAppVersion(cur.firmware) < appV119) // bit 5 is unknown there: leave it as it is
            b[41] = static_cast<Byte>((b[41] & ~0x20u) | (cur.blockByte(41) & 0x20u));
        if (!t.writeGlobalBlock(b, err))
            return err;
    }
    if (p.keyColors && !hid::writeKeyColors(t, keyColorsFor(p.blockByte(43), *p.keyColors), err))
        return err;
    return p.rateIdx != cur.rateIdx ? t.writeRate(p.rateIdx) : std::string{};
}

} // namespace

std::string readSlotProfile(int slot, ProfileData& out) {
    hid::Transaction t;
    if (auto err = t.open(); !err.empty())
        return err;
    int active = 0;
    if (auto err = t.activeSlot(active); !err.empty()) {
        t.close();
        return err;
    }
    std::string err;
    if (slot >= 0 && slot != active)
        err = t.selectSlot(slot);
    if (err.empty())
        err = readActive(t, out);
    if (slot >= 0 && slot != active)
        if (auto back = t.selectSlot(active); !back.empty() && err.empty())
            err = std::format("Could not switch back to P{}: {}", active + 1, back);
    if (!err.empty())
        t.close();
    return err;
}

std::string readActiveProfile(int& slot, ProfileData& out) {
    hid::Transaction t;
    auto err = t.open();
    if (err.empty())
        err = t.activeSlot(slot);
    if (err.empty())
        err = readActive(t, out);
    if (!err.empty())
        t.close();
    return err;
}

std::string readAllSlots(bool addKeys, std::array<ProfileData, slotCount>& out) {
    hid::Transaction t;
    int active = 0;
    std::string err = t.open();
    if (err.empty())
        err = t.activeSlot(active);
    if (!err.empty()) {
        t.close();
        return err;
    }
    int now = active;
    auto read = [&](int slot) {
        if (err = t.selectSlot(slot); err.empty()) {
            now = slot;
            err = readActive(t, out[static_cast<std::size_t>(slot)]);
        }
        return err.empty();
    };
    std::array<bool, slotCount> changed{};
    for (int s = 0; s < slotCount && read(s); ++s) {
        const auto before = out[static_cast<std::size_t>(s)];
        auto want = before;
        if (!addKeys || addProfileKeys(want) == 0)
            continue;
        std::vector<ParamEntry> e;
        for (std::size_t i = 0; i < keyCount; ++i)
            if (before.keys[i].map[1] != want.keys[i].map[1])
                e.push_back({keymap[i].hid, 1, want.keys[i].map[1]});
        if (!t.writeParams(e, err))
            break;
        changed[static_cast<std::size_t>(s)] = true;
    }
    for (int s = 0; s < slotCount && err.empty(); ++s) {
        if (!changed[static_cast<std::size_t>(s)])
            continue;
        if (now == s && !(err = t.selectSlot((s + 1) % slotCount)).empty()) // or the read would come from RAM
            break;
        if (read(s) && missingProfileKeys(out[static_cast<std::size_t>(s)]) != 0)
            err = std::format("P{} did not keep the Fn+F1–F4 keys", s + 1);
    }
    if (auto e = t.open(); e.empty())
        if (auto back = t.selectSlot(active); !back.empty())
            err += (err.empty() ? "" : ". ") + std::format("Could not switch back to P{}: {}", active + 1, back);
    if (!err.empty())
        t.close();
    return err;
}

ApplyResult applyProfileToSlot(int slot, const ProfileData& p,
    const std::function<std::string(const ProfileData&)>& backup) {
    ApplyResult res;
    hid::Transaction t;
    int active = 0;
    if (slot < 0 || slot >= slotCount) {
        res.error = "Unknown slot";
        return res;
    }
    if ((res.error = t.open()).empty())
        res.error = t.activeSlot(active);
    if (!res.error.empty()) {
        t.close();
        return res;
    }

    ProfileData cur;
    res.error = t.selectSlot(slot);
    if (res.error.empty())
        res.error = readActive(t, cur);
    if (res.error.empty())
        res.error = backup(cur);
    if (res.error.empty()) {
        res.written = true;
        res.error = writeActive(t, p, cur);
    }
    // Leave the slot and come back, so the read-back shows what reached flash and not RAM.
    if (res.error.empty())
        res.error = t.selectSlot(slot == active ? (slot + 1) % slotCount : active);
    if (res.error.empty())
        res.error = t.selectSlot(slot);
    if (res.error.empty()) {
        ProfileData now;
        res.error = readActive(t, now);
        now.keyColors = p.keyColors; // never read back
        if (res.error.empty() && !p.sameSettings(now)) {
            res.mismatches = diffProfiles(p, now);
            res.error = std::format("P{} reads back with {} difference(s) from the profile", slot + 1, res.mismatches.size());
        }
    }
    if (auto back = t.open(); back.empty()) {
        if (back = t.selectSlot(active); !back.empty())
            res.error += (res.error.empty() ? "" : ". ") + std::format("Could not switch back to P{}: {}", active + 1, back);
    }
    if (!res.error.empty())
        t.close();
    return res;
}

// ----------------------------------------------------------------------------------------------
// JSON

namespace {

template <class T, class F> std::string rows(const T& list, const F& row) {
    std::string o;
    for (const auto& x : list)
        o += (o.empty() ? "\n    " : ",\n    ") + row(x);
    return "[" + o + (o.empty() ? "]" : "\n  ]");
}

constexpr std::string_view formatName = "mg75-pro-profile";

} // namespace

std::string encodeProfileJson(const ProfileData& p, const std::string& savedAt) {
    std::string block;
    for (Byte b : p.block)
        block += std::format("{:02x}", b);
    std::vector<std::size_t> keyIdx;
    for (std::size_t i = 0; i < keyCount; ++i)
        if (keymap[i].configurable)
            keyIdx.push_back(i);

    std::string o = "{\n";
    o += std::format("  \"format\": {},\n  \"version\": 1,\n", jsonString(formatName));
    o += std::format("  \"savedAt\": {},\n  \"firmware\": {},\n", jsonString(savedAt), jsonString(p.firmware));
    o += std::format("  \"pollingRateHz\": {},\n", pollingRatesHz[static_cast<std::size_t>(std::clamp(p.rateIdx, 0, 6))]);
    o += std::format("  \"globalActuationUm\": {},\n  \"globalBlock\": \"{}\",\n", p.globalActUm, block);
    o += "  \"keys\": " + rows(keyIdx, [&](std::size_t i) {
        const auto& k = p.keys[i];
        std::string r = std::format("{{\"key\": {}, \"hid\": {}, \"mode\": {}, \"act\": {}, \"rtPress\": {}, \"rtRelease\": {}, "
                                    "\"topDz\": {}, \"botDz\": {}, \"sel567\": [{}, {}, {}], \"layers\": [{}, {}, {}, {}]",
            jsonString(keymap[i].name), keymap[i].hid, k.mode, k.actUm, k.rtPressUm, k.rtReleaseUm, k.topDzUm, k.botDzUm, k.sel5,
            k.sel6, k.sel7, k.map[0], k.map[1], k.map[2], k.map[3]);
        if (k.keyType() == 9)
            r += std::format(", \"rsWith\": {}", k.rsPairHid);
        if (k.keyType() == 6)
            r += std::format(", \"macroSlot\": {}, \"macroEvents\": {}", k.macroSlot, k.macroCount);
        return r + "}";
    }) + ",\n";
    o += "  \"socd\": " + rows(p.socd, [](const SocdPair& s) {
        return std::format("{{\"a\": {}, \"b\": {}, \"mode\": {}, \"delay\": {}, \"flags\": {}, \"kcA\": {}, \"kcB\": {}}}",
            s.keyA, s.keyB, s.mode, s.delay, s.flags, s.kcA, s.kcB);
    }) + ",\n";
    o += "  \"macros\": " + rows(p.macros, [](const ProfileMacro& m) {
        std::string ev;
        for (const auto& [kc, w] : m.events)
            ev += std::format("{}[{}, {}]", ev.empty() ? "" : ", ", kc, w);
        return std::format("{{\"slot\": {}, \"name\": {}, \"flags\": {}, \"loop\": {}, \"repeat\": {}, \"gap\": {}, \"events\": [{}]}}",
            m.slot, jsonString(m.name), m.flags, m.loopMode, m.repeat, m.gap, ev);
    });
    if (p.keyColors)
        o += ",\n  \"keyColors\": " + encodeKeyColors(*p.keyColors);
    return o + "\n}\n";
}

std::string parseProfileJson(const std::string& text, ProfileData& out, std::string& savedAt) {
    Json j;
    if (!JsonParser(text).parse(j) || j.kind != Json::Kind::Object)
        return "This file is not valid JSON";
    if (j.text("format") != formatName)
        return "This file is not an mg75-pro profile";
    if (const auto v = j.integer("version", 0, 0, 1000000); v != 1)
        return v > 1 ? "This profile was saved by a newer version of mg75-pro" : "This profile has no version";

    ProfileData p = defaultProfile();
    p.firmware = j.text("firmware");
    savedAt = j.text("savedAt");
    const auto hz = static_cast<int>(j.integer("pollingRateHz", 8000, 0, 100000));
    const auto rate = std::ranges::find(pollingRatesHz, hz);
    if (rate == pollingRatesHz.end())
        return std::format("Unknown polling rate: {} Hz", hz);
    p.rateIdx = static_cast<int>(rate - pollingRatesHz.begin());
    p.globalActUm = static_cast<std::uint16_t>(j.integer("globalActuationUm", 2000, 100, 3400));
    if (const auto b = j.text("globalBlock"); !b.empty()) {
        if (b.size() != p.block.size() * 2)
            return "The profile's global settings are damaged";
        for (std::size_t i = 0; i < p.block.size(); ++i) {
            const auto [e, ec] = std::from_chars(b.data() + i * 2, b.data() + i * 2 + 2, p.block[i], 16);
            if (ec != std::errc{} || e != b.data() + i * 2 + 2)
                return "The profile's global settings are damaged";
        }
    }

    for (const auto& r : j.list("keys")) {
        const auto idx = findKeyByHid(static_cast<Byte>(r.integer("hid", 0, 0, 255)));
        if (!idx || !keymap[*idx].configurable)
            continue;
        auto& k = p.keys[*idx];
        auto num = [&](std::string_view n, std::uint16_t def, unsigned min, unsigned max) {
            return static_cast<std::uint16_t>(r.integer(n, def, min, max));
        };
        k.mode = static_cast<Byte>(num("mode", 0, 0, 0x3F));
        k.actUm = num("act", k.actUm, 100, 3400);
        k.rtPressUm = num("rtPress", k.rtPressUm, 10, 2000);
        k.rtReleaseUm = num("rtRelease", k.rtReleaseUm, 10, 2000);
        k.topDzUm = num("topDz", k.topDzUm, 0, 1000);
        k.botDzUm = num("botDz", k.botDzUm, 0, 1000);
        if (const auto& s = r.list("sel567"); s.size() == 3) {
            k.sel5 = static_cast<std::uint16_t>(Json::toInt(&s[0], k.sel5, 5, 3500));
            k.sel6 = static_cast<std::uint16_t>(Json::toInt(&s[1], k.sel6, 5, 3500));
            k.sel7 = static_cast<std::uint16_t>(Json::toInt(&s[2], k.sel7, 5, 3500));
        }
        const auto& l = r.list("layers");
        for (std::size_t i = 0; i < 4 && i < l.size(); ++i)
            k.map[i] = static_cast<std::uint16_t>(Json::toInt(&l[i], k.map[i], 0, 0xFFFF));
        if (k.keyType() == 9)
            k.rsPairHid = static_cast<Byte>(num("rsWith", 0, 0, 255));
        if (k.keyType() == 6) {
            k.macroSlot = static_cast<Byte>(num("macroSlot", 0xFF, 0, 0xFF));
            k.macroCount = static_cast<Byte>(num("macroEvents", 0, 0, maxMacroEvents));
        }
    }
    for (const auto& r : j.list("socd")) {
        SocdPair s;
        s.keyA = static_cast<Byte>(r.integer("a", 0, 0, 255));
        s.keyB = static_cast<Byte>(r.integer("b", 0, 0, 255));
        s.mode = static_cast<Byte>(r.integer("mode", 0, 0, 255));
        s.delay = static_cast<Byte>(r.integer("delay", 0, 0, 255));
        s.flags = static_cast<Byte>(r.integer("flags", 0, 0, 255));
        s.kcA = static_cast<std::uint16_t>(r.integer("kcA", 0, 0, 0xFFFF));
        s.kcB = static_cast<std::uint16_t>(r.integer("kcB", 0, 0, 0xFFFF));
        p.socd.push_back(s);
    }
    for (const auto& r : j.list("macros")) {
        ProfileMacro m;
        const auto slot = r.integer("slot", 255, 0, 255);
        const auto& ev = r.list("events");
        if (slot > 15 || findMacro(p.macros, static_cast<int>(slot)) || ev.size() > maxMacroEvents)
            return "The profile has a damaged macro";
        m.slot = static_cast<Byte>(slot);
        m.name = r.text("name");
        m.flags = static_cast<Byte>(r.integer("flags", 0, 0, 255));
        m.loopMode = static_cast<Byte>(r.integer("loop", 0, 0, 3));
        m.repeat = static_cast<std::uint16_t>(r.integer("repeat", 1, 0, 0xFFFF));
        m.gap = r.integer("gap", 0, 0, 0xFFFFFF);
        for (const auto& e : ev) {
            const auto kc = e.items.size() == 2 ? Json::toInt(&e.items[0], 0, 0, 0xFFFF) : 0;
            if (kc == 0 || kc == 0xFFFF)
                return "The profile has a damaged macro";
            m.events.push_back({static_cast<std::uint16_t>(kc), Json::toInt(&e.items[1], 0, 0, 0xFFFFFFFFu)});
        }
        p.macros.push_back(std::move(m));
    }
    p.keyColors = parseKeyColors(j.get("keyColors"));
    if (j.get("keyColors") && !p.keyColors)
        return "The profile's key colours are damaged";
    out = std::move(p);
    return {};
}

} // namespace mg75
