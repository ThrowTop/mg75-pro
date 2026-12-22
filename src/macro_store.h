#pragma once

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace mg75 {

struct SavedMacroFile {
    std::string name; // Filename stem (e.g. "Quick Tap")
    std::string source;

    bool operator==(const SavedMacroFile&) const = default;
};

inline std::filesystem::path macroLibraryDir() {
#ifdef _WIN32
    char* raw = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&raw, &len, "APPDATA") == 0 && raw && raw[0] != '\0') {
        std::filesystem::path p = std::filesystem::path(raw) / "mg75-pro" / "macros";
        std::free(raw);
        return p;
    }
    if (raw)
        std::free(raw);
#else
    if (const char* appData = std::getenv("APPDATA"); appData && appData[0] != '\0')
        return std::filesystem::path(appData) / "mg75-pro" / "macros";
#endif
    return std::filesystem::current_path() / "macros";
}

inline std::string sanitizeMacroName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            continue;
        out.push_back(c);
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.'))
        out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    if (out.empty())
        out = "Untitled";
    return out;
}

inline void seedStarterMacrosIfEmpty(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    bool any = false;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".macro") {
            any = true;
            break;
        }
    }
    if (any)
        return;

    struct Starter {
        const char* name;
        const char* body;
    };
    static constexpr Starter starters[] = {
        {"Quick Tap",
            "# Runs once when pressed\n"
            "@mode once\n\n"
            "down LSHIFT\n"
            "wait 10ms\n"
            "tap W 20ms\n"
            "wait 10ms\n"
            "up LSHIFT\n"},
        {"Copy Chord",
            "# Single-key Ctrl+C chord\n"
            "@mode once\n\n"
            "chord LCTRL+C 20ms\n"},
        {"Rapid Click",
            "# Loops while held, stops immediately on release\n"
            "@mode hold\n"
            "@interval 25ms\n\n"
            "click left 15ms\n"},
    };
    for (const auto& st : starters) {
        std::ofstream f(dir / (std::string(st.name) + ".macro"), std::ios::binary);
        if (f)
            f << st.body;
    }
}

inline std::vector<SavedMacroFile> loadMacroLibrary() {
    const auto dir = macroLibraryDir();
    seedStarterMacrosIfEmpty(dir);

    std::vector<SavedMacroFile> list;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".macro")
            continue;
        std::ifstream f(entry.path(), std::ios::binary);
        if (!f)
            continue;
        std::ostringstream ss;
        ss << f.rdbuf();
        list.push_back({entry.path().stem().string(), ss.str()});
    }
    std::sort(list.begin(), list.end(),
        [](const SavedMacroFile& a, const SavedMacroFile& b) { return a.name < b.name; });
    return list;
}

inline std::string saveMacroFile(const std::string& name, const std::string& source) {
    const auto dir = macroLibraryDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string clean = sanitizeMacroName(name);
    std::ofstream f(dir / (clean + ".macro"), std::ios::binary | std::ios::trunc);
    if (!f)
        return "Could not write macro file to " + dir.string();
    f << source;
    return {};
}

inline std::string deleteMacroFile(const std::string& name) {
    const auto dir = macroLibraryDir();
    const std::string clean = sanitizeMacroName(name);
    std::error_code ec;
    std::filesystem::remove(dir / (clean + ".macro"), ec);
    return ec ? ec.message() : std::string{};
}

// Which library macro sits in which onboard slot, per profile. The firmware stores no names,
// so the app remembers them in %APPDATA%\\mg75-pro\\macro-slots.txt ("profile slot name" lines).
using MacroSlotNames = std::array<std::array<std::string, 16>, 4>;

inline std::filesystem::path macroSlotNamesPath() { return macroLibraryDir().parent_path() / "macro-slots.txt"; }

inline MacroSlotNames loadMacroSlotNames() {
    MacroSlotNames names{};
    std::ifstream f(macroSlotNamesPath(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        int profile = -1, slot = -1;
        if (!(in >> profile >> slot) || profile < 0 || profile > 3 || slot < 0 || slot > 15)
            continue;
        std::string name;
        std::getline(in >> std::ws, name);
        if (!name.empty() && name.back() == '\r')
            name.pop_back();
        names[profile][slot] = name;
    }
    return names;
}

inline void saveMacroSlotNames(const MacroSlotNames& names) {
    std::error_code ec;
    std::filesystem::create_directories(macroSlotNamesPath().parent_path(), ec);
    std::ofstream f(macroSlotNamesPath(), std::ios::binary | std::ios::trunc);
    for (int p = 0; p < 4; ++p)
        for (int s = 0; s < 16; ++s)
            if (!names[p][s].empty())
                f << p << ' ' << s << ' ' << names[p][s] << '\n';
}

} // namespace mg75
