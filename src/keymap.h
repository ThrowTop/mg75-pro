#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace mg75 {

struct KeyDef {
    std::uint8_t row;
    std::uint8_t col;
    std::uint8_t hid;      // HID Usage Page 0x07 code used in cmd 0x23/0x2C/0x2D
    bool configurable;     // false for Fn (0xF001 internal)
    const char* label;     // Short keycap legend
    const char* name;      // Canonical CLI/config name (e.g. "A", "LSHIFT")
    float x;               // x (px in design space)
    float y;               // Exact hid.irok.cc MG75_PRO y (px in design space)
    float w;               // Exact hid.irok.cc MG75_PRO keycap width
    float h;               // Exact hid.irok.cc MG75_PRO keycap height
};

// MG75_PRO visual geometry from hid.irok.cc (class iMt / kDt, square 36.5x36.5, gap 2, y_number 10), corrected to
// the real keyboard: Down sits exactly under Up, and Right in the Del / Ins / PgUp / PgDn column.
inline constexpr float keyboardDesignW = 598.0f;
inline constexpr float keyboardDesignH = 237.0f;

// Exact 81-key matrix extracted from stock MG75 PRO App V1.1.0 (aAbcdefl @ 0x0805F720)
// paired with hid.irok.cc MG75_PRO visual layout coordinates.
inline constexpr std::array<KeyDef, 81> keymap = {{
    // Row 0 (15 keys, y = 0.0, h = 36.5)
    {0,  0, 0x29, true,  "Esc",   "ESC",         2.0f,   0.0f, 36.5f, 36.5f},
    {0,  1, 0x3A, true,  "F1",    "F1",         46.5f,   0.0f, 36.5f, 36.5f},
    {0,  2, 0x3B, true,  "F2",    "F2",         85.0f,   0.0f, 36.5f, 36.5f},
    {0,  3, 0x3C, true,  "F3",    "F3",        123.5f,   0.0f, 36.5f, 36.5f},
    {0,  4, 0x3D, true,  "F4",    "F4",        162.0f,   0.0f, 36.5f, 36.5f},
    {0,  5, 0x3E, true,  "F5",    "F5",        204.5f,   0.0f, 36.5f, 36.5f},
    {0,  6, 0x3F, true,  "F6",    "F6",        243.0f,   0.0f, 36.5f, 36.5f},
    {0,  7, 0x40, true,  "F7",    "F7",        281.5f,   0.0f, 36.5f, 36.5f},
    {0,  8, 0x41, true,  "F8",    "F8",        320.0f,   0.0f, 36.5f, 36.5f},
    {0,  9, 0x42, true,  "F9",    "F9",        362.5f,   0.0f, 36.5f, 36.5f},
    {0, 10, 0x43, true,  "F10",   "F10",       401.0f,   0.0f, 36.5f, 36.5f},
    {0, 11, 0x44, true,  "F11",   "F11",       439.5f,   0.0f, 36.5f, 36.5f},
    {0, 12, 0x45, true,  "F12",   "F12",       478.0f,   0.0f, 36.5f, 36.5f},
    {0, 13, 0x46, true,  "Prt",   "PRTSC",     520.5f,   0.0f, 36.5f, 36.5f},
    {0, 14, 0x4C, true,  "Del",   "DEL",       559.5f,   0.0f, 36.5f, 36.5f},

    // Row 1 (15 keys, y = 46.5, h = 36.5)
    {1,  0, 0x35, true,  "`",     "GRAVE",       2.0f,  46.5f, 36.5f, 36.5f},
    {1,  1, 0x1E, true,  "1",     "1",          40.5f,  46.5f, 36.5f, 36.5f},
    {1,  2, 0x1F, true,  "2",     "2",          79.0f,  46.5f, 36.5f, 36.5f},
    {1,  3, 0x20, true,  "3",     "3",         117.5f,  46.5f, 36.5f, 36.5f},
    {1,  4, 0x21, true,  "4",     "4",         156.0f,  46.5f, 36.5f, 36.5f},
    {1,  5, 0x22, true,  "5",     "5",         194.5f,  46.5f, 36.5f, 36.5f},
    {1,  6, 0x23, true,  "6",     "6",         233.0f,  46.5f, 36.5f, 36.5f},
    {1,  7, 0x24, true,  "7",     "7",         271.5f,  46.5f, 36.5f, 36.5f},
    {1,  8, 0x25, true,  "8",     "8",         310.0f,  46.5f, 36.5f, 36.5f},
    {1,  9, 0x26, true,  "9",     "9",         348.5f,  46.5f, 36.5f, 36.5f},
    {1, 10, 0x27, true,  "0",     "0",         387.0f,  46.5f, 36.5f, 36.5f},
    {1, 11, 0x2D, true,  "-",     "MINUS",     425.5f,  46.5f, 36.5f, 36.5f},
    {1, 12, 0x2E, true,  "=",     "EQUAL",     464.0f,  46.5f, 36.5f, 36.5f},
    {1, 13, 0x2A, true,  "Bksp",  "BACKSPACE", 502.5f,  46.5f, 55.0f, 36.5f},
    {1, 14, 0x49, true,  "Ins",   "INS",       559.5f,  46.5f, 36.5f, 36.5f},

    // Row 2 (15 keys, y = 85.0, h = 36.5)
    {2,  0, 0x2B, true,  "Tab",   "TAB",         2.0f,  85.0f, 47.0f, 36.5f},
    {2,  1, 0x14, true,  "Q",     "Q",          51.0f,  85.0f, 36.5f, 36.5f},
    {2,  2, 0x1A, true,  "W",     "W",          89.5f,  85.0f, 36.5f, 36.5f},
    {2,  3, 0x08, true,  "E",     "E",         128.0f,  85.0f, 36.5f, 36.5f},
    {2,  4, 0x15, true,  "R",     "R",         166.5f,  85.0f, 36.5f, 36.5f},
    {2,  5, 0x17, true,  "T",     "T",         205.0f,  85.0f, 36.5f, 36.5f},
    {2,  6, 0x1C, true,  "Y",     "Y",         243.5f,  85.0f, 36.5f, 36.5f},
    {2,  7, 0x18, true,  "U",     "U",         282.0f,  85.0f, 36.5f, 36.5f},
    {2,  8, 0x0C, true,  "I",     "I",         320.5f,  85.0f, 36.5f, 36.5f},
    {2,  9, 0x12, true,  "O",     "O",         359.0f,  85.0f, 36.5f, 36.5f},
    {2, 10, 0x13, true,  "P",     "P",         397.5f,  85.0f, 36.5f, 36.5f},
    {2, 11, 0x2F, true,  "[",     "LBRACKET",  436.0f,  85.0f, 36.5f, 36.5f},
    {2, 12, 0x30, true,  "]",     "RBRACKET",  474.5f,  85.0f, 36.5f, 36.5f},
    {2, 13, 0x31, true,  "\\",    "BACKSLASH", 513.0f,  85.0f, 44.5f, 36.5f},
    {2, 14, 0x4B, true,  "PgUp",  "PGUP",      559.5f,  85.0f, 36.5f, 36.5f},

    // Row 3 (14 keys, y = 123.5, h = 36.5)
    {3,  0, 0x39, true,  "Caps",  "CAPSLOCK",    2.0f, 123.5f, 48.0f, 36.5f},
    {3,  1, 0x04, true,  "A",     "A",          52.0f, 123.5f, 36.5f, 36.5f},
    {3,  2, 0x16, true,  "S",     "S",          90.5f, 123.5f, 36.5f, 36.5f},
    {3,  3, 0x07, true,  "D",     "D",         129.0f, 123.5f, 36.5f, 36.5f},
    {3,  4, 0x09, true,  "F",     "F",         167.5f, 123.5f, 36.5f, 36.5f},
    {3,  5, 0x0A, true,  "G",     "G",         206.0f, 123.5f, 36.5f, 36.5f},
    {3,  6, 0x0B, true,  "H",     "H",         244.5f, 123.5f, 36.5f, 36.5f},
    {3,  7, 0x0D, true,  "J",     "J",         283.0f, 123.5f, 36.5f, 36.5f},
    {3,  8, 0x0E, true,  "K",     "K",         321.5f, 123.5f, 36.5f, 36.5f},
    {3,  9, 0x0F, true,  "L",     "L",         360.0f, 123.5f, 36.5f, 36.5f},
    {3, 10, 0x33, true,  ";",     "SEMICOLON", 398.5f, 123.5f, 36.5f, 36.5f},
    {3, 11, 0x34, true,  "'",     "QUOTE",     437.0f, 123.5f, 36.5f, 36.5f},
    {3, 13, 0x28, true,  "Enter", "ENTER",     475.5f, 123.5f, 82.0f, 36.5f},
    {3, 14, 0x4E, true,  "PgDn",  "PGDN",      559.5f, 123.5f, 36.5f, 36.5f},

    // Row 4 (13 keys, y = 162.0, h = 36.5)
    {4,  0, 0xE1, true,  "Shift", "LSHIFT",      2.0f, 162.0f, 70.0f, 36.5f},
    {4,  2, 0x1D, true,  "Z",     "Z",          74.0f, 162.0f, 36.5f, 36.5f},
    {4,  3, 0x1B, true,  "X",     "X",         112.5f, 162.0f, 36.5f, 36.5f},
    {4,  4, 0x06, true,  "C",     "C",         151.0f, 162.0f, 36.5f, 36.5f},
    {4,  5, 0x19, true,  "V",     "V",         189.5f, 162.0f, 36.5f, 36.5f},
    {4,  6, 0x05, true,  "B",     "B",         228.0f, 162.0f, 36.5f, 36.5f},
    {4,  7, 0x11, true,  "N",     "N",         266.5f, 162.0f, 36.5f, 36.5f},
    {4,  8, 0x10, true,  "M",     "M",         305.0f, 162.0f, 36.5f, 36.5f},
    {4,  9, 0x36, true,  ",",     "COMMA",     343.5f, 162.0f, 36.5f, 36.5f},
    {4, 10, 0x37, true,  ".",     "DOT",       382.0f, 162.0f, 36.5f, 36.5f},
    {4, 11, 0x38, true,  "/",     "SLASH",     420.5f, 162.0f, 36.5f, 36.5f},
    {4, 13, 0xE5, true,  "RShft", "RSHIFT",    459.0f, 162.0f, 60.0f, 36.5f},
    {4, 14, 0x52, true,  "Up",    "UP",        521.0f, 162.0f, 36.5f, 36.5f},

    // Row 5 (9 keys, y = 200.5, h = 36.5)
    {5,  0, 0xE0, true,  "Ctrl",  "LCTRL",       2.0f, 200.5f, 52.0f, 36.5f},
    {5,  1, 0xE3, true,  "Win",   "LGUI",       56.0f, 200.5f, 52.0f, 36.5f},
    {5,  2, 0xE2, true,  "Alt",   "LALT",      110.0f, 200.5f, 52.0f, 36.5f},
    {5,  6, 0x2C, true,  "Space", "SPACE",     164.0f, 200.5f,194.0f, 36.5f},
    {5, 10, 0xE6, true,  "RAlt",  "RALT",      360.0f, 200.5f, 52.0f, 36.5f},
    {5, 11, 0x01, false, "Fn",    "FN",        414.0f, 200.5f, 52.0f, 36.5f},
    {5, 12, 0x50, true,  "Left",  "LEFT",      482.5f, 200.5f, 36.5f, 36.5f},
    {5, 13, 0x51, true,  "Down",  "DOWN",      521.0f, 200.5f, 36.5f, 36.5f},
    {5, 14, 0x4F, true,  "Right", "RIGHT",     559.5f, 200.5f, 36.5f, 36.5f},
}};

inline constexpr std::size_t keyCount = keymap.size();

inline std::optional<std::size_t> findKeyByHid(std::uint8_t hid) {
    for (std::size_t i = 0; i < keymap.size(); ++i)
        if (keymap[i].hid == hid)
            return i;
    return std::nullopt;
}

inline std::optional<std::size_t> findKeyByMatrix(std::uint8_t row, std::uint8_t col) {
    for (std::size_t i = 0; i < keymap.size(); ++i)
        if (keymap[i].row == row && keymap[i].col == col)
            return i;
    return std::nullopt;
}

inline const char* keyNameByHid(std::uint8_t hid) {
    if (const auto idx = findKeyByHid(hid))
        return keymap[*idx].name;
    return "?";
}

// Map USB HID Usage Page 0x07 codes to Windows Virtual-Key codes (VK_*)
// so live telemetry can compare pre-SOCD Hall actuation against real OS HID output.
inline constexpr int hidToWindowsVk(std::uint8_t hid) {
    if (hid >= 0x04 && hid <= 0x1D)
        return 'A' + (hid - 0x04);
    if (hid >= 0x1E && hid <= 0x26)
        return '1' + (hid - 0x1E);
    if (hid == 0x27)
        return '0';
    if (hid >= 0x3A && hid <= 0x45)
        return 0x70 + (hid - 0x3A); // VK_F1..VK_F12
    switch (hid) {
    case 0x28: return 0x0D; // VK_RETURN
    case 0x29: return 0x1B; // VK_ESCAPE
    case 0x2A: return 0x08; // VK_BACK
    case 0x2B: return 0x09; // VK_TAB
    case 0x2C: return 0x20; // VK_SPACE
    case 0x2D: return 0xBD; // VK_OEM_MINUS
    case 0x2E: return 0xBB; // VK_OEM_PLUS
    case 0x2F: return 0xDB; // VK_OEM_4 '['
    case 0x30: return 0xDD; // VK_OEM_6 ']'
    case 0x31: return 0xDC; // VK_OEM_5 '\'
    case 0x33: return 0xBA; // VK_OEM_1 ';'
    case 0x34: return 0xDE; // VK_OEM_7 '\''
    case 0x35: return 0xC0; // VK_OEM_3 '`'
    case 0x36: return 0xBC; // VK_OEM_COMMA
    case 0x37: return 0xBE; // VK_OEM_PERIOD
    case 0x38: return 0xBF; // VK_OEM_2 '/'
    case 0x39: return 0x14; // VK_CAPITAL
    case 0x46: return 0x2C; // VK_SNAPSHOT (PrtSc)
    case 0x49: return 0x2D; // VK_INSERT
    case 0x4B: return 0x21; // VK_PRIOR (PgUp)
    case 0x4C: return 0x2E; // VK_DELETE
    case 0x4E: return 0x22; // VK_NEXT (PgDn)
    case 0x4F: return 0x27; // VK_RIGHT
    case 0x50: return 0x25; // VK_LEFT
    case 0x51: return 0x28; // VK_DOWN
    case 0x52: return 0x26; // VK_UP
    case 0xE0: return 0xA2; // VK_LCONTROL
    case 0xE1: return 0xA0; // VK_LSHIFT
    case 0xE2: return 0xA4; // VK_LMENU
    case 0xE3: return 0x5B; // VK_LWIN
    case 0xE5: return 0xA1; // VK_RSHIFT
    case 0xE6: return 0xA5; // VK_RMENU
    default:   return 0;
    }
}

} // namespace mg75
