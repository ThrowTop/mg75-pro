#include "profile_store.h"

#include "files.h"
#include "macro_store.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace mg75 {
namespace {

namespace fs = std::filesystem;

fs::path folder(bool backup) {
    auto dir = macroLibraryDir().parent_path() / "profiles";
    if (backup)
        dir /= "backups";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

fs::path fileOf(const std::string& name, bool backup) { return folder(backup) / fromUtf8(cleanProfileName(name) + ".json"); }

std::string localTime(const char* pattern) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    return std::vformat(pattern, std::make_format_args(t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond));
}

} // namespace

std::string profileFolder() { return toUtf8(folder(false)); }

std::string cleanProfileName(const std::string& raw) {
    std::string s;
    for (char c : raw)
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F)
            s.push_back(c);
    if (s.size() > 80) {
        s.resize(80);
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80)
            s.pop_back(); // do not cut a character in half
        if (!s.empty() && static_cast<unsigned char>(s.back()) >= 0xC0)
            s.pop_back();
    }
    s = sanitizeMacroName(s);
    // Windows device names are not usable as file names, with or without an extension.
    std::string stem = s.substr(0, s.find('.'));
    std::ranges::transform(stem, stem.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const bool numbered = stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && std::isdigit(static_cast<unsigned char>(stem[3]));
    if (numbered || stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL")
        s = "_" + s;
    return s;
}

std::string freeProfileName(const std::string& wanted, bool backup) {
    const auto base = cleanProfileName(wanted);
    std::string name = base;
    std::error_code ec;
    for (int n = 2; fs::exists(fileOf(name, backup), ec); ++n)
        name = std::format("{} {}", base, n);
    return name;
}

std::vector<StoredProfile> loadStoredProfiles() {
    std::vector<StoredProfile> out;
    for (const bool backup : {false, true}) {
        const auto first = static_cast<std::ptrdiff_t>(out.size());
        std::error_code ec;
        for (fs::directory_iterator it(folder(backup), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code fe;
            if (!it->is_regular_file(fe) || it->path().extension() != ".json")
                continue;
            StoredProfile p;
            p.name = toUtf8(it->path().stem());
            p.backup = backup;
            std::string text;
            p.error = readFile(it->path(), text);
            if (p.error.empty())
                p.error = parseProfileJson(text, p.data, p.savedAt);
            out.push_back(std::move(p));
        }
        std::sort(out.begin() + first, out.end(), [backup](const StoredProfile& a, const StoredProfile& b) {
            return backup && a.savedAt != b.savedAt ? a.savedAt > b.savedAt : a.name < b.name;
        });
    }
    return out;
}

std::string saveStoredProfile(const std::string& name, bool backup, const ProfileData& data) {
    return writeFile(fileOf(name, backup), encodeProfileJson(data, localTime("{0:04}-{1:02}-{2:02} {3:02}:{4:02}:{5:02}")));
}

std::string renameStoredProfile(const std::string& from, bool fromBackup, const std::string& to) {
    const auto a = fileOf(from, fromBackup), b = fileOf(to, false);
    if (a == b)
        return {};
    std::error_code ec;
    // A change of upper/lower case finds the same file, which is fine.
    if (fs::exists(b, ec) && !fs::equivalent(a, b, ec))
        return std::format("A profile named \"{}\" already exists", cleanProfileName(to));
    fs::rename(a, b, ec);
    return ec ? "Could not rename the profile" : std::string{};
}

std::string deleteStoredProfile(const std::string& name, bool backup) {
    std::error_code ec;
    return fs::remove(fileOf(name, backup), ec) && !ec ? std::string{} : "Could not delete " + name;
}

std::string backUpSlot(int slot, const ProfileData& data, std::string& nameOut) {
    for (const auto& p : loadStoredProfiles())
        if (p.error.empty() && p.data.sameSettings(data)) {
            nameOut = p.name;
            return {};
        }
    nameOut = freeProfileName(std::format("P{} ", slot + 1) + localTime("{0:04}-{1:02}-{2:02} {3:02}.{4:02}.{5:02}"), true);
    return saveStoredProfile(nameOut, true, data);
}

std::string importProfileFile(const std::string& path, std::string& nameOut) {
    std::string text, savedAt;
    ProfileData data;
    if (auto err = readFile(fromUtf8(path), text); !err.empty())
        return err;
    if (auto err = parseProfileJson(text, data, savedAt); !err.empty())
        return err;
    nameOut = freeProfileName(toUtf8(fromUtf8(path).stem()));
    return writeFile(fileOf(nameOut, false), encodeProfileJson(data, savedAt));
}

std::string exportProfileFile(const std::string& path, const ProfileData& data) {
    auto p = fromUtf8(path);
    if (p.extension() != ".json")
        p += ".json";
    return writeFile(p, encodeProfileJson(data, localTime("{0:04}-{1:02}-{2:02} {3:02}:{4:02}:{5:02}")));
}

namespace {
fs::path slotCopyPath(int slot) { return folder(false) / "slots" / std::format("P{}.json", slot + 1); }
} // namespace

SlotCopies loadSlotCopies() {
    SlotCopies out;
    for (int s = 0; s < slotCount; ++s) {
        std::string text, savedAt;
        ProfileData p;
        if (readFile(slotCopyPath(s), text).empty() && parseProfileJson(text, p, savedAt).empty())
            out[static_cast<std::size_t>(s)] = std::move(p);
    }
    return out;
}

std::string saveSlotCopy(int slot, const ProfileData& data) {
    std::error_code ec;
    fs::create_directories(slotCopyPath(slot).parent_path(), ec);
    return writeFile(slotCopyPath(slot), encodeProfileJson(data, localTime("{0:04}-{1:02}-{2:02} {3:02}:{4:02}:{5:02}")));
}

namespace {
fs::path slotNamesPath() { return macroLibraryDir().parent_path() / "profile-slots.txt"; }
} // namespace

SlotNames loadSlotNames() {
    SlotNames names;
    std::ifstream f(slotNamesPath(), std::ios::binary);
    for (std::string line; std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.size() > 2 && line[0] >= '1' && line[0] <= '4' && line[1] == ' ')
            names[static_cast<std::size_t>(line[0] - '1')] = line.substr(2);
    }
    return names;
}

void saveSlotNames(const SlotNames& names) {
    folder(false); // makes the app's folder
    std::string text;
    for (std::size_t i = 0; i < names.size(); ++i)
        if (!names[i].empty())
            text += std::format("{} {}\n", i + 1, names[i]);
    writeFile(slotNamesPath(), text);
}

} // namespace mg75
