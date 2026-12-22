#pragma once

#include "keymap.h"

#include <array>
#include <cstdint>
#include <format>
#include <span>
#include <string>

namespace mg75 {

enum class ActionGroup : int {
    BaseChar = 0,
    SpecChar = 1,
    Mouse = 2,
    Multimedia = 3,
    DeviceFn = 4,
    Unbind = 6, // Off and Pass: always shown beside the category picker
    Macro = 5, // the local macro library, played through 0xF600|slot (App V1.1.10+)
};

struct ActionDef {
    std::uint16_t code;
    const char* shortLabel;
    const char* name;
    ActionGroup group;
    const char* symbol = nullptr; // Optional SF Symbol listed in symbols.txt
};

// Exact default Windows Layer 1 (FN) bindings from stock App V1.1.0 (0x0805F720 + 0xFC).
// Every other key defaults to 0x0001 (Transparent / pass-through to Standard layer).
inline constexpr std::uint16_t defaultFnKeycode(std::uint8_t hid) {
    switch (hid) {
    case 0x3A: return 0x1194; // F1  -> File Explorer
    case 0x3B: return 0x1223; // F2  -> Browser Home
    case 0x3C: return 0x118A; // F3  -> Mail
    case 0x3D: return 0x1183; // F4  -> Media Player
    case 0x3E: return 0x10B6; // F5  -> Prev Track
    case 0x3F: return 0x10B5; // F6  -> Next Track
    case 0x40: return 0x10CD; // F7  -> Play / Pause
    case 0x41: return 0x10B7; // F8  -> Stop
    case 0x42: return 0x10E9; // F9  -> Volume Up
    case 0x43: return 0x10EA; // F10 -> Volume Down
    case 0x44: return 0x10E2; // F11 -> Mute
    case 0x45: return 0x1192; // F12 -> Calculator
    case 0x2A: return 0xF317; // Backspace -> Toggle Lighting
    case 0x2F: return 0xF310; // [ -> Next RGB Effect
    case 0x30: return 0xF339; // ] -> Static RGB Color Cycle
    case 0x16: return 0xF102; // S -> Mac Mode (hold 3s)
    case 0x52: return 0xF312; // Up -> Brightness Up
    case 0xE3: return 0xF309; // Win -> Win Lock
    case 0xE6: return 0xF002; // RAlt -> Fn2
    case 0x50: return 0xF315; // Left -> Effect Speed Down
    case 0x51: return 0xF313; // Down -> Brightness Down
    case 0x4F: return 0xF314; // Right -> Effect Speed Up
    default:   return 0x0001; // Transparent (pass-through)
    }
}

inline constexpr std::uint16_t defaultKeycodeForLayer(std::uint8_t hid, int layer) {
    return layer == 1 ? defaultFnKeycode(hid) : static_cast<std::uint16_t>(hid);
}

// Verified MG75 PRO internal 16-bit keycodes (cmd 0x23 sel 0..3, sub_8053188, sub_8051344, sub_80477CC).
inline constexpr std::array<ActionDef, 152> actionDefs = {{
    // --- Base Char (47) ---
    {0x0004, "A", "A", ActionGroup::BaseChar},
    {0x0005, "B", "B", ActionGroup::BaseChar},
    {0x0006, "C", "C", ActionGroup::BaseChar},
    {0x0007, "D", "D", ActionGroup::BaseChar},
    {0x0008, "E", "E", ActionGroup::BaseChar},
    {0x0009, "F", "F", ActionGroup::BaseChar},
    {0x000A, "G", "G", ActionGroup::BaseChar},
    {0x000B, "H", "H", ActionGroup::BaseChar},
    {0x000C, "I", "I", ActionGroup::BaseChar},
    {0x000D, "J", "J", ActionGroup::BaseChar},
    {0x000E, "K", "K", ActionGroup::BaseChar},
    {0x000F, "L", "L", ActionGroup::BaseChar},
    {0x0010, "M", "M", ActionGroup::BaseChar},
    {0x0011, "N", "N", ActionGroup::BaseChar},
    {0x0012, "O", "O", ActionGroup::BaseChar},
    {0x0013, "P", "P", ActionGroup::BaseChar},
    {0x0014, "Q", "Q", ActionGroup::BaseChar},
    {0x0015, "R", "R", ActionGroup::BaseChar},
    {0x0016, "S", "S", ActionGroup::BaseChar},
    {0x0017, "T", "T", ActionGroup::BaseChar},
    {0x0018, "U", "U", ActionGroup::BaseChar},
    {0x0019, "V", "V", ActionGroup::BaseChar},
    {0x001A, "W", "W", ActionGroup::BaseChar},
    {0x001B, "X", "X", ActionGroup::BaseChar},
    {0x001C, "Y", "Y", ActionGroup::BaseChar},
    {0x001D, "Z", "Z", ActionGroup::BaseChar},
    {0x001E, "1", "1", ActionGroup::BaseChar},
    {0x001F, "2", "2", ActionGroup::BaseChar},
    {0x0020, "3", "3", ActionGroup::BaseChar},
    {0x0021, "4", "4", ActionGroup::BaseChar},
    {0x0022, "5", "5", ActionGroup::BaseChar},
    {0x0023, "6", "6", ActionGroup::BaseChar},
    {0x0024, "7", "7", ActionGroup::BaseChar},
    {0x0025, "8", "8", ActionGroup::BaseChar},
    {0x0026, "9", "9", ActionGroup::BaseChar},
    {0x0027, "0", "0", ActionGroup::BaseChar},
    {0x0035, "`~", "Grave (`~)", ActionGroup::BaseChar},
    {0x002D, "-_", "Minus (-_)", ActionGroup::BaseChar},
    {0x002E, "=+", "Equal (=+)", ActionGroup::BaseChar},
    {0x002F, "[{", "Left Bracket ([{)", ActionGroup::BaseChar},
    {0x0030, "]}", "Right Bracket (]})", ActionGroup::BaseChar},
    {0x0031, "\\|", "Backslash (\\|)", ActionGroup::BaseChar},
    {0x0033, ";:", "Semicolon (;:)", ActionGroup::BaseChar},
    {0x0034, "'\"", "Quote ('\")", ActionGroup::BaseChar},
    {0x0036, ",<", "Comma (,<)", ActionGroup::BaseChar},
    {0x0037, ".>", "Period (.>)", ActionGroup::BaseChar},
    {0x0038, "/?", "Slash (/?)", ActionGroup::BaseChar},

    // --- Unbind (2) ---
    {0x0000, "Off", "Disabled (Unbound)", ActionGroup::Unbind, "nosign"},
    {0x0001, "Pass", "Transparent (Pass-through)", ActionGroup::Unbind, "circle.dashed"},
    // --- Spec Char (57) ---
    {0x0029, "Esc", "Escape", ActionGroup::SpecChar},
    {0x002B, "Tab", "Tab", ActionGroup::SpecChar},
    {0x0039, "Caps", "Caps Lock", ActionGroup::SpecChar},
    {0x0028, "Enter", "Enter", ActionGroup::SpecChar},
    {0x002A, "Bksp", "Backspace", ActionGroup::SpecChar},
    {0x002C, "Space", "Space", ActionGroup::SpecChar},
    {0x00E0, "LCtrl", "Left Ctrl", ActionGroup::SpecChar},
    {0x00E1, "LShft", "Left Shift", ActionGroup::SpecChar},
    {0x00E2, "LAlt", "Left Alt", ActionGroup::SpecChar},
    {0x00E3, "LWin", "Left Win / Cmd", ActionGroup::SpecChar},
    {0x00E4, "RCtrl", "Right Ctrl", ActionGroup::SpecChar},
    {0x00E5, "RShft", "Right Shift", ActionGroup::SpecChar},
    {0x00E6, "RAlt", "Right Alt", ActionGroup::SpecChar},
    {0x00E7, "RWin", "Right Win / Cmd", ActionGroup::SpecChar},
    {0x0065, "Menu", "Context Menu", ActionGroup::SpecChar},
    {0x003A, "F1", "F1", ActionGroup::SpecChar},
    {0x003B, "F2", "F2", ActionGroup::SpecChar},
    {0x003C, "F3", "F3", ActionGroup::SpecChar},
    {0x003D, "F4", "F4", ActionGroup::SpecChar},
    {0x003E, "F5", "F5", ActionGroup::SpecChar},
    {0x003F, "F6", "F6", ActionGroup::SpecChar},
    {0x0040, "F7", "F7", ActionGroup::SpecChar},
    {0x0041, "F8", "F8", ActionGroup::SpecChar},
    {0x0042, "F9", "F9", ActionGroup::SpecChar},
    {0x0043, "F10", "F10", ActionGroup::SpecChar},
    {0x0044, "F11", "F11", ActionGroup::SpecChar},
    {0x0045, "F12", "F12", ActionGroup::SpecChar},
    {0x0046, "PrtSc", "Print Screen", ActionGroup::SpecChar},
    {0x0047, "ScrLk", "Scroll Lock", ActionGroup::SpecChar},
    {0x0048, "Pause", "Pause / Break", ActionGroup::SpecChar},
    {0x0049, "Ins", "Insert", ActionGroup::SpecChar},
    {0x004A, "Home", "Home", ActionGroup::SpecChar},
    {0x004B, "PgUp", "Page Up", ActionGroup::SpecChar},
    {0x004C, "Del", "Delete", ActionGroup::SpecChar},
    {0x004D, "End", "End", ActionGroup::SpecChar},
    {0x004E, "PgDn", "Page Down", ActionGroup::SpecChar},
    {0x0052, "Up", "Arrow Up", ActionGroup::SpecChar},
    {0x0051, "Down", "Arrow Down", ActionGroup::SpecChar},
    {0x0050, "Left", "Arrow Left", ActionGroup::SpecChar},
    {0x004F, "Right", "Arrow Right", ActionGroup::SpecChar},
    {0x0053, "NumLk", "Num Lock", ActionGroup::SpecChar},
    {0x0054, "KP/", "Numpad /", ActionGroup::SpecChar},
    {0x0055, "KP*", "Numpad *", ActionGroup::SpecChar},
    {0x0056, "KP-", "Numpad -", ActionGroup::SpecChar},
    {0x0057, "KP+", "Numpad +", ActionGroup::SpecChar},
    {0x0058, "KPEnt", "Numpad Enter", ActionGroup::SpecChar},
    {0x0059, "KP1", "Numpad 1", ActionGroup::SpecChar},
    {0x005A, "KP2", "Numpad 2", ActionGroup::SpecChar},
    {0x005B, "KP3", "Numpad 3", ActionGroup::SpecChar},
    {0x005C, "KP4", "Numpad 4", ActionGroup::SpecChar},
    {0x005D, "KP5", "Numpad 5", ActionGroup::SpecChar},
    {0x005E, "KP6", "Numpad 6", ActionGroup::SpecChar},
    {0x005F, "KP7", "Numpad 7", ActionGroup::SpecChar},
    {0x0060, "KP8", "Numpad 8", ActionGroup::SpecChar},
    {0x0061, "KP9", "Numpad 9", ActionGroup::SpecChar},
    {0x0062, "KP0", "Numpad 0", ActionGroup::SpecChar},
    {0x0063, "KP.", "Numpad .", ActionGroup::SpecChar},

    // --- Mouse (11 — verified from sub_8051344 case 0x301..0x30B) ---
    {0x7301, "LMB", "Left Click", ActionGroup::Mouse, "computermouse.fill"},
    {0x7302, "RMB", "Right Click", ActionGroup::Mouse, "computermouse.fill"},
    {0x7303, "MMB", "Middle Click", ActionGroup::Mouse, "computermouse.fill"},
    {0x730B, "MB4", "Mouse Back", ActionGroup::Mouse, "arrow.uturn.backward"},
    {0x730A, "MB5", "Mouse Forward", ActionGroup::Mouse, "arrow.uturn.forward"},
    {0x7308, "Whl+", "Wheel Up", ActionGroup::Mouse, "chevron.up"},
    {0x7309, "Whl-", "Wheel Down", ActionGroup::Mouse, "chevron.down"},
    {0x7304, "MLeft", "Move Left", ActionGroup::Mouse, "arrow.left"},
    {0x7305, "MRght", "Move Right", ActionGroup::Mouse, "arrow.right"},
    {0x7306, "MUp", "Move Up", ActionGroup::Mouse, "arrow.up"},
    {0x7307, "MDown", "Move Down", ActionGroup::Mouse, "arrow.down"},

    // --- Multimedia / Consumer (17 — verified from word_8058B58 & 0x0805F720) ---
    {0x10CD, "Play", "Play / Pause", ActionGroup::Multimedia, "playpause.fill"},
    {0x10B6, "Prev", "Previous Track", ActionGroup::Multimedia, "backward.end.fill"},
    {0x10B5, "Next", "Next Track", ActionGroup::Multimedia, "forward.end.fill"},
    {0x10B7, "Stop", "Stop Media", ActionGroup::Multimedia, "stop.fill"},
    {0x10E2, "Mute", "Mute", ActionGroup::Multimedia, "speaker.slash.fill"},
    {0x10EA, "Vol-", "Volume Down", ActionGroup::Multimedia, "speaker.wave.1.fill"},
    {0x10E9, "Vol+", "Volume Up", ActionGroup::Multimedia, "speaker.wave.3.fill"},
    {0x1183, "Media", "Media Player", ActionGroup::Multimedia, "music.note"},
    {0x118A, "Mail", "Mail", ActionGroup::Multimedia, "envelope.fill"},
    {0x1192, "Calc", "Calculator", ActionGroup::Multimedia, "plus.forwardslash.minus"},
    {0x1194, "Files", "File Explorer", ActionGroup::Multimedia, "folder.fill"},
    {0x1221, "Srch", "Search", ActionGroup::Multimedia, "magnifyingglass"},
    {0x1223, "Home", "Browser Home", ActionGroup::Multimedia, "house.fill"},
    {0x1224, "Back", "Browser Back", ActionGroup::Multimedia, "chevron.left"},
    {0x1225, "Fwd", "Browser Forward", ActionGroup::Multimedia, "chevron.right"},
    {0x1227, "Refr", "Refresh", ActionGroup::Multimedia, "arrow.clockwise"},
    {0x122A, "Bkmk", "Bookmarks", ActionGroup::Multimedia, "bookmark.fill"},

    // --- Device Functions (18 — verified from sub_80477CC; Factory Reset 0xF100 omitted for safety) ---
    {0xF108, "P1", "Profile 1", ActionGroup::DeviceFn, "1.square.fill"},
    {0xF109, "P2", "Profile 2", ActionGroup::DeviceFn, "2.square.fill"},
    {0xF10A, "P3", "Profile 3", ActionGroup::DeviceFn, "3.square.fill"},
    {0xF10C, "P4", "Profile 4", ActionGroup::DeviceFn, "4.square.fill"},
    {0xF110, "P++", "Cycle Profiles", ActionGroup::DeviceFn, "square.stack.3d.up.fill"},
    {0xF309, "WLock", "Win Lock", ActionGroup::DeviceFn, "lock.fill"},
    {0xF317, "LED", "Toggle RGB", ActionGroup::DeviceFn, "lightbulb.fill"},
    {0xF310, "FX", "Next Effect", ActionGroup::DeviceFn, "sparkles"},
    {0xF339, "Color", "Color Cycle", ActionGroup::DeviceFn, "paintpalette.fill"},
    {0xF311, "Dir", "RGB Direction", ActionGroup::DeviceFn, "arrow.left.arrow.right"},
    {0xF312, "Bri+", "Brightness +", ActionGroup::DeviceFn, "sun.max.fill"},
    {0xF313, "Bri-", "Brightness -", ActionGroup::DeviceFn, "sun.min.fill"},
    {0xF314, "Spd+", "Light Speed +", ActionGroup::DeviceFn, "dial.high.fill"},
    {0xF315, "Spd-", "Light Speed -", ActionGroup::DeviceFn, "dial.low.fill"},
    {0xF101, "Win", "Windows (3s)", ActionGroup::DeviceFn, "desktopcomputer"},
    {0xF102, "Mac", "Mac Mode (3s)", ActionGroup::DeviceFn, "apple.logo"},
    {0xF10F, "W/M", "Win / Mac (3s)", ActionGroup::DeviceFn, "laptopcomputer"},
    {0xF10B, "WASD", "WASD / Arrows", ActionGroup::DeviceFn, "gamecontroller.fill"},
}};

inline const ActionDef* findActionDef(std::uint16_t code) {
    for (const auto& a : actionDefs)
        if (a.code == code)
            return &a;
    return nullptr;
}

// App V1.1.10 layer macro keycode: 0xF600 | slot plays persistent macro slot 0..15.
inline constexpr bool isLayerMacroKeycode(std::uint16_t code) { return (code & 0xFFF0u) == 0xF600u; }

inline const char* formatKeycodeSymbol(std::uint16_t code) {
    if (isLayerMacroKeycode(code))
        return "bolt.fill";
    if (const auto* a = findActionDef(code))
        return a->symbol;
    return nullptr;
}

inline std::string formatKeycodeShort(std::uint16_t code) {
    if (code == 0xF001) return "Fn";
    if (code == 0xF002) return "Fn2";
    if (code == 0xF003) return "Fn3";
    if (isLayerMacroKeycode(code)) return std::format("M{}", code & 0x0F);
    if (const auto* a = findActionDef(code))
        return a->shortLabel;
    if (code <= 0xFFu) {
        if (const auto idx = findKeyByHid(static_cast<std::uint8_t>(code)))
            return keymap[*idx].label;
    }
    return std::format("{:04X}", code);
}

inline std::string formatKeycodeName(std::uint16_t code) {
    if (code == 0xF001) return "Fn Layer 1";
    if (code == 0xF002) return "Fn Layer 2";
    if (code == 0xF003) return "Fn Layer 3";
    if (isLayerMacroKeycode(code)) return std::format("Macro slot {}", code & 0x0F);
    if (const auto* a = findActionDef(code))
        return a->name;
    if (code <= 0xFFu) {
        if (const auto idx = findKeyByHid(static_cast<std::uint8_t>(code)))
            return keymap[*idx].name;
    }
    return std::format("0x{:04X}", code);
}

} // namespace mg75
