#pragma once

// A profile is everything one onboard slot (P1..P4) holds that the vendor channel can read back:
// polling rate, the cmd 0x18 block (lighting, Super-Responsive, raw ADC), every key's settings on
// all four layers, SOCD / RS pairs and macros. Left out, because it cannot be carried:
// calibration (per keyboard, not per slot) and the contents of DKS/MPT/MT/TGL/END/Combo keys.
// Per-key colours cannot be read back (cmd 0x2A never answers), so the caller fills them in from
// the app's own copy (lights.h).

#include "mg75.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mg75 {

inline constexpr int slotCount = 4;

struct ProfileKey {
    std::uint8_t mode = 0; // KeyConfig::mode: actuation mode | KeyType
    std::uint16_t actUm = 2000;
    std::uint16_t sel5 = 1000;
    std::uint16_t sel6 = 2000;
    std::uint16_t sel7 = 3000;
    std::uint16_t rtPressUm = 300;
    std::uint16_t rtReleaseUm = 300;
    std::uint16_t topDzUm = 200;
    std::uint16_t botDzUm = 200;
    std::array<std::uint16_t, 4> map{0, 1, 1, 1}; // Standard, FN, FN2, FN3
    std::uint8_t rsPairHid = 0;     // KeyType 9
    std::uint8_t macroSlot = 0xFF;  // KeyType 6
    std::uint8_t macroCount = 0;    // KeyType 6: bound action count (0 = whole slot)

    std::uint8_t keyType() const { return mode & 0x0Fu; }
    bool operator==(const ProfileKey&) const = default;
};

// One slot of the macro engine, kept as raw words so nothing is lost.
struct ProfileMacro {
    std::uint8_t slot = 0;
    std::uint8_t flags = 0;    // GAP_125US, EXCLUSIVE, CHAIN_NEXT | next slot << 4
    std::uint8_t loopMode = 0; // MacroLoopMode
    std::uint16_t repeat = 1;
    std::uint32_t gap = 0;     // 24 bits
    std::vector<std::pair<std::uint16_t, std::uint32_t>> events; // {keycode, event word}
    std::string name;          // library macro it came from (app only, not on the keyboard)

    bool sameOnDevice(const ProfileMacro& o) const {
        return slot == o.slot && flags == o.flags && loopMode == o.loopMode && repeat == o.repeat && gap == o.gap &&
               events == o.events;
    }
};

struct ProfileData {
    std::string firmware; // version it was read from ("App V1.1.12")
    int rateIdx = 0;
    std::array<std::uint8_t, 42> block{}; // cmd 0x18 bytes 5..46
    std::uint16_t globalActUm = 2000;     // cmd 0x29: actuation of keys in Global mode
    std::array<ProfileKey, keyCount> keys{};
    std::vector<SocdPair> socd;
    std::vector<ProfileMacro> macros; // slots in use, by slot
    std::optional<KeyColors> keyColors; // empty = unknown: applying leaves the slot's colours alone

    std::uint8_t blockByte(int packetIndex) const { return block[static_cast<std::size_t>(packetIndex - 5)]; }
    void setBlockByte(int packetIndex, std::uint8_t v) { block[static_cast<std::size_t>(packetIndex - 5)] = v; }
    bool superResponsive() const { return (blockByte(41) & 0x10u) != 0; }
    bool rawAdc() const { return (blockByte(41) & 0x20u) != 0; }

    // Same settings on the keyboard (ignores the firmware version and macro names).
    bool sameSettings(const ProfileData& o) const;
};

// Factory settings of an untouched slot.
ProfileData defaultProfile();

// What a profile holds beyond factory settings: "14 tuned keys · 1 SOCD pair · 2 macros", or "" for
// nothing. The profile keys below do not count: they can be on every slot.
std::string profileSummary(const ProfileData& p);

// Fn+F1..F4 switching to P1..P4.
struct ProfileShortcut {
    std::uint8_t hid;
    std::uint16_t keycode;
};
inline constexpr std::array<ProfileShortcut, slotCount> profileShortcuts = {
    {{0x3A, 0xF108}, {0x3B, 0xF109}, {0x3C, 0xF10A}, {0x3D, 0xF10C}}};

// How many of them could be added: Fn keys still on their factory action, or on none. A key given
// another action is left alone.
int missingProfileKeys(const ProfileData& p);
int addProfileKeys(ProfileData& p); // returns how many were added

struct ProfileChange {
    std::string what;   // "A, D" or "Lighting"
    std::string detail; // "Actuation 2.00 → 1.60 mm · Intent off → 0.20 mm @ 75 mm/s"

    bool operator==(const ProfileChange&) const = default;
};

// What changes when a slot holding `from` gets `to`. Keys with the same change share one row.
// Empty exactly when from.sameSettings(to).
std::vector<ProfileChange> diffProfiles(const ProfileData& from, const ProfileData& to);

// Fits `p` to a firmware version and to what the app can write. Every loss is reported in `warnings`.
ProfileData adaptProfile(const ProfileData& p, int appVersion, std::vector<std::string>& warnings);

// Settings in a slot that a backup cannot bring back (DKS/MPT/... keys); empty if none.
std::string unsavedContentWarning(const ProfileData& p);

// --- Keyboard ---------------------------------------------------------------------------------
// Each call holds the vendor channel for its whole run and puts the active slot back when done.

// slot -1 reads the active slot. Reading another slot switches to it for about a second.
std::string readSlotProfile(int slot, ProfileData& out);

// The active slot, without switching. `slot` is the one it was.
std::string readActiveProfile(int& slot, ProfileData& out);

// Reads all four slots, about a second each. With `addKeys` it first writes the missing profile keys
// (above) to each slot, and what it returns was read back from flash.
std::string readAllSlots(bool addKeys, std::array<ProfileData, slotCount>& out);

struct ApplyResult {
    std::string error;                     // empty: written, and read back from flash
    std::vector<ProfileChange> mismatches; // read-back differences (error is set too)
    bool written = false;                  // the slot was touched
};

// Writes `p` (already fitted with adaptProfile) to `slot`. The read-back covers everything but
// keyColors. `backup` receives the slot's current
// contents first; if it returns an error nothing is written.
ApplyResult applyProfileToSlot(int slot, const ProfileData& p,
    const std::function<std::string(const ProfileData&)>& backup);

// --- File format ------------------------------------------------------------------------------

std::string encodeProfileJson(const ProfileData& p, const std::string& savedAt);
// Unknown fields are ignored and missing ones take the factory value; numbers are clamped to
// what the firmware accepts. Returns an error for anything that is not a profile.
std::string parseProfileJson(const std::string& text, ProfileData& out, std::string& savedAt);

} // namespace mg75
