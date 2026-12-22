#pragma once

// Internal to the mg75 library: whole-file reads and writes for the app's own files (UTF-8 paths).

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace mg75 {

inline constexpr std::uintmax_t maxFileSize = 4u << 20;

inline std::filesystem::path fromUtf8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
inline std::string toUtf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {u.begin(), u.end()};
}

inline std::string readFile(const std::filesystem::path& p, std::string& text) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec)
        return "Could not read " + toUtf8(p.filename());
    if (size > maxFileSize)
        return toUtf8(p.filename()) + " is too large";
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return "Could not read " + toUtf8(p.filename());
    text.assign(std::istreambuf_iterator<char>(f), {});
    return {};
}

// Writes next to the target and swaps it in, so a failed write never leaves half a file.
inline std::string writeFile(const std::filesystem::path& p, const std::string& text) {
    auto tmp = p;
    tmp += ".tmp";
    bool ok = false;
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << text;
        f.close();
        ok = f.good();
    }
    std::error_code ec;
    if (ok)
        std::filesystem::rename(tmp, p, ec);
    if (ok && !ec)
        return {};
    std::error_code ignored;
    std::filesystem::remove(tmp, ignored);
    return "Could not write " + toUtf8(p);
}

} // namespace mg75
