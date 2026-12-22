#include "app_settings.h"

#include "files.h"
#include "json.h"
#include "lights.h"
#include "macro_store.h"

#include <filesystem>
#include <format>

namespace mg75 {
namespace {

constexpr const char* formatName = "mg75-pro-settings";

std::filesystem::path settingsPath() { return macroLibraryDir().parent_path() / "settings.json"; }

} // namespace

std::string encodeAppSettings(const AppSettings& s) {
    std::string colors;
    for (const auto c : s.palette)
        colors += std::format("{}\"{:06X}\"", colors.empty() ? "" : ", ", c);
    return std::format("{{\n  \"format\": {},\n  \"version\": 1,\n  \"profileKeys\": {},\n  \"palette\": [{}]\n}}\n",
        jsonString(formatName), s.profileKeys, colors);
}

AppSettings parseAppSettings(const std::string& text) {
    AppSettings s;
    Json j;
    if (!JsonParser(text).parse(j) || j.text("format") != formatName)
        return s;
    s.profileKeys = j.integer("profileKeys", 0, 0, 1) != 0;
    if (j.get("palette")) {
        s.palette.clear(); // an emptied palette stays empty
        for (const auto& c : j.list("palette"))
            if (const auto rgb = parseHexColor(c.str))
                s.palette.push_back(*rgb);
    }
    return s;
}

AppSettings loadAppSettings() {
    std::string text;
    return readFile(settingsPath(), text).empty() ? parseAppSettings(text) : AppSettings{};
}

std::string saveAppSettings(const AppSettings& s) {
    std::error_code ec;
    std::filesystem::create_directories(settingsPath().parent_path(), ec);
    return writeFile(settingsPath(), encodeAppSettings(s));
}

} // namespace mg75
