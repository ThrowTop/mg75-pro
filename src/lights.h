#pragma once

// Lighting: the effect settings of cmd 0x18, the per-key colours of cmd 0x2A, and saved looks.
// Looks are %APPDATA%\mg75-pro\lights\<name>.json. The firmware never reads per-key colours back,
// so the app keeps what it last painted on each slot in %APPDATA%\mg75-pro\key-colors.json.
// Functions return "" or an error to show.

#include "mg75.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mg75 {

inline constexpr int ledEffectCount = 22;
inline constexpr int staticEffect = 0;
inline constexpr int perKeyEffect = 21;

// Which settings an effect uses, from the vendor app's table for this keyboard.
// Every other effect is covered by the slot's painted keys: the firmware draws it only where the key
// colour is black. So the keyboard gets the painted colours for perKeyEffect and black otherwise.
constexpr KeyColors keyColorsFor(int mode, const KeyColors& painted) { return mode == perKeyEffect ? painted : KeyColors{}; }

constexpr bool effectUsesColor(int mode) { return mode == staticEffect; }
constexpr bool effectUsesSpeed(int mode) { return mode != staticEffect && mode != perKeyEffect; }
constexpr bool effectUsesDirection(int mode) { return mode >= 1 && mode <= 16; }

struct LightSettings {
    bool on = true;
    bool direction = false;
    int mode = staticEffect;
    int brightness = 4; // 0..4
    int speed = 3;      // 0..4
    std::uint32_t color = 0xFF0000; // 0xRRGGBB or rainbowColor

    bool operator==(const LightSettings&) const = default;
};

struct LightLook {
    std::string name;
    LightSettings light;
    std::optional<KeyColors> keys; // with perKeyEffect
    std::string error;             // set when the file could not be read

    bool operator==(const LightLook&) const = default;
};

// Same light on the keyboard: settings the effect does not use are ignored.
bool sameLight(const LightSettings& a, const LightSettings& b);

std::optional<std::uint32_t> parseHexColor(std::string text); // "#FF8800", "ff8800" or "f80"

// Writes the lighting of the active slot, which must be `slot`: the keyboard's own FN keys can switch
// it behind the app's back. Leaves the performance flags and unknown bytes alone. `keys` (the
// painted colours) also replaces the slot's per-key colours, by keyColorsFor(); they cannot be read
// back to check them.
std::string writeLights(int slot, const LightSettings& light, const KeyColors* keys);

// By name. The first call on a PC adds a few looks to start from.
std::vector<LightLook> loadLightLooks();
std::string freeLookName(const std::string& wanted);
std::string saveLightLook(const LightLook& look);
std::string renameLightLook(const std::string& from, const std::string& to);
std::string deleteLightLook(const std::string& name);

std::string encodeLookJson(const LightLook& look);
std::string parseLookJson(const std::string& text, LightLook& out); // leaves out.name alone

using SlotKeyColors = std::array<std::optional<KeyColors>, 4>;
SlotKeyColors loadSlotKeyColors();
std::string saveSlotKeyColors(const SlotKeyColors& colors);

} // namespace mg75
