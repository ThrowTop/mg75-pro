#pragma once

// The app's own preferences, in %APPDATA%\mg75-pro\settings.json.

#include <cstdint>
#include <string>
#include <vector>

namespace mg75 {

struct AppSettings {
    bool profileKeys = false; // put Fn+F1..F4 = Profile 1..4 on every slot and new profile (profile.h)
    std::vector<std::uint32_t> palette = {0xFF0000, 0xFF6A00, 0xFFD000, 0x00FF00, 0x00FFC8, 0x0066FF, 0x8000FF, 0xFF00A0,
        0xFFFFFF}; // 0xRRGGBB, the colours beside the light's colour well

    bool operator==(const AppSettings&) const = default;
};

std::string encodeAppSettings(const AppSettings& s);
AppSettings parseAppSettings(const std::string& text); // anything missing or damaged takes its default

AppSettings loadAppSettings();
std::string saveAppSettings(const AppSettings& s); // "" or an error to show

} // namespace mg75
