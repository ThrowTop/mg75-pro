#pragma once

// Internal to the mg75 library: the small JSON reader and string writer behind the app's own files.

#include "mg75.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mg75 {

struct Json {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
    double num = 0; // Number, and Bool as 0/1
    std::string str;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> fields;

    const Json* get(std::string_view name) const {
        for (const auto& [k, v] : fields)
            if (k == name)
                return &v;
        return nullptr;
    }
    std::string text(std::string_view name) const {
        const auto* v = get(name);
        return v && v->kind == Kind::String ? v->str : std::string{};
    }
    static std::uint32_t toInt(const Json* v, std::uint32_t def, std::uint32_t min, std::uint32_t max) {
        if (!v || (v->kind != Kind::Number && v->kind != Kind::Bool) || !std::isfinite(v->num))
            return def;
        return static_cast<std::uint32_t>(std::clamp(std::round(v->num), double(min), double(max)));
    }
    std::uint32_t integer(std::string_view name, std::uint32_t def, std::uint32_t min, std::uint32_t max) const {
        return toInt(get(name), def, min, max);
    }
    const std::vector<Json>& list(std::string_view name) const {
        static const std::vector<Json> none;
        const auto* v = get(name);
        return v && v->kind == Kind::Array ? v->items : none;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view s) : s_(s) {}

    bool parse(Json& out) {
        if (s_.starts_with("\xEF\xBB\xBF"))
            i_ = 3;
        if (!value(out, 0))
            return false;
        space();
        return i_ == s_.size();
    }

private:
    void space() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r'))
            ++i_;
    }
    bool take(char c) {
        space();
        if (i_ >= s_.size() || s_[i_] != c)
            return false;
        ++i_;
        return true;
    }
    bool word(std::string_view w) {
        if (!s_.substr(i_).starts_with(w))
            return false;
        i_ += w.size();
        return true;
    }
    bool hex4(unsigned& v) {
        if (i_ + 4 > s_.size())
            return false;
        const char* b = s_.data() + i_;
        const auto [p, ec] = std::from_chars(b, b + 4, v, 16);
        i_ += 4;
        return ec == std::errc{} && p == b + 4;
    }
    static void utf8(std::string& o, unsigned c) {
        auto put = [&](unsigned b) { o.push_back(static_cast<char>(b)); };
        if (c < 0x80) {
            put(c);
        } else if (c < 0x800) {
            put(0xC0 | (c >> 6)), put(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            put(0xE0 | (c >> 12)), put(0x80 | ((c >> 6) & 0x3F)), put(0x80 | (c & 0x3F));
        } else {
            put(0xF0 | (c >> 18)), put(0x80 | ((c >> 12) & 0x3F)), put(0x80 | ((c >> 6) & 0x3F)), put(0x80 | (c & 0x3F));
        }
    }
    bool string(std::string& o) {
        if (!take('"'))
            return false;
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"')
                return true;
            if (c != '\\') {
                o.push_back(c);
                continue;
            }
            if (i_ >= s_.size())
                return false;
            switch (const char e = s_[i_++]) {
            case '"': case '\\': case '/': o.push_back(e); break;
            case 'b': o.push_back('\b'); break;
            case 'f': o.push_back('\f'); break;
            case 'n': o.push_back('\n'); break;
            case 'r': o.push_back('\r'); break;
            case 't': o.push_back('\t'); break;
            case 'u': {
                unsigned v = 0, low = 0;
                if (!hex4(v))
                    return false;
                if (v >= 0xD800 && v < 0xDC00) {
                    if (!word("\\u") || !hex4(low) || low < 0xDC00 || low > 0xDFFF)
                        return false;
                    v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00);
                } else if (v >= 0xDC00 && v < 0xE000) {
                    return false;
                }
                utf8(o, v);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool value(Json& o, int depth) {
        if (depth > 16)
            return false;
        space();
        if (i_ >= s_.size())
            return false;
        switch (s_[i_]) {
        case '{':
            ++i_;
            o.kind = Json::Kind::Object;
            if (take('}'))
                return true;
            do {
                std::string name;
                Json v;
                if (!string(name) || !take(':') || !value(v, depth + 1))
                    return false;
                o.fields.emplace_back(std::move(name), std::move(v));
            } while (take(','));
            return take('}');
        case '[':
            ++i_;
            o.kind = Json::Kind::Array;
            if (take(']'))
                return true;
            do {
                if (!value(o.items.emplace_back(), depth + 1))
                    return false;
            } while (take(','));
            return take(']');
        case '"': o.kind = Json::Kind::String; return string(o.str);
        case 't': o.kind = Json::Kind::Bool; o.num = 1; return word("true");
        case 'f': o.kind = Json::Kind::Bool; return word("false");
        case 'n': return word("null");
        default: {
            o.kind = Json::Kind::Number;
            const auto [p, ec] = std::from_chars(s_.data() + i_, s_.data() + s_.size(), o.num);
            i_ = static_cast<std::size_t>(p - s_.data());
            return ec == std::errc{};
        }
        }
    }

    std::string_view s_;
    std::size_t i_ = 0;
};

inline std::string jsonString(std::string_view s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\')
            (o += '\\') += c;
        else if (static_cast<unsigned char>(c) < 0x20)
            o += std::format("\\u{:04x}", static_cast<unsigned>(c));
        else
            o += c;
    }
    return o + '"';
}

// [[hid, "RRGGBB"], ...], shared by profiles and saved lights (lights.cpp).
std::string encodeKeyColors(const KeyColors& c);
std::optional<KeyColors> parseKeyColors(const Json* v); // empty if missing or damaged

} // namespace mg75
