#include "lights.h"

#include "files.h"
#include "hid_internal.h"
#include "json.h"
#include "macro_store.h"
#include "profile_store.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <thread>

namespace mg75 {

using hid::Byte;
using hid::Packet;

bool sameLight(const LightSettings& a, const LightSettings& b) {
    if (a.on != b.on || (!a.on && !b.on))
        return a.on == b.on;
    return a.mode == b.mode && a.brightness == b.brightness && (!effectUsesColor(a.mode) || a.color == b.color) &&
           (!effectUsesSpeed(a.mode) || a.speed == b.speed) && (!effectUsesDirection(a.mode) || a.direction == b.direction);
}

std::optional<std::uint32_t> parseHexColor(std::string text) {
    std::erase_if(text, [](char c) { return c == ' ' || c == '\t' || c == '#'; });
    if (text.size() == 3)
        text = {text[0], text[0], text[1], text[1], text[2], text[2]};
    std::uint32_t v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v, 16);
    if (text.size() != 6 || ec != std::errc{} || end != text.data() + text.size())
        return std::nullopt;
    return v;
}

// ----------------------------------------------------------------------------------------------
// Keyboard

namespace {

// Super-Responsive Mode redraws only when r[5..44] of the cmd 0x18 block change. For anything else,
// flip one bit of a blue byte long enough for its 16 ms check to see it.
bool redraw(hid::Transaction& t, const Packet& block, std::string& err) {
    if ((block[41] & 0x10u) == 0)
        return true;
    Packet nudge = block;
    nudge[9] ^= 1u;
    if (!t.writeGlobalBlock(nudge, err))
        return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return t.writeGlobalBlock(block, err);
}

} // namespace

bool hid::writeKeyColors(Transaction& t, const KeyColors& colors, std::string& err) {
    // [hid, r, g, b] entries, 14 to a packet, then FE FE FE FE saves them to the slot's flash at once.
    // The firmware never answers cmd 0x2A, so the packets are spaced out instead.
    for (std::size_t off = 0; off < keyCount; off += 14) {
        std::vector<Byte> msg = {0x5C, 0, 0x2A, 0, 0x01};
        for (std::size_t i = off; i < std::min(off + 14, keyCount); ++i)
            msg.insert(msg.end(), {keymap[i].hid, static_cast<Byte>(colors[i] >> 16), static_cast<Byte>(colors[i] >> 8),
                                      static_cast<Byte>(colors[i])});
        if (!t.send(msg)) {
            err = "cmd 0x2A write failed";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    if (!t.send({0x5C, 0, 0x2A, 0, 0x01, 0xFE, 0xFE, 0xFE, 0xFE})) {
        err = "cmd 0x2A save failed";
        return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(60));

    // The read also shows the keyboard is still answering.
    Packet block{};
    if (!t.readGlobalBlock(block, err))
        return false;
    return redraw(t, block, err);
}

namespace {

void putLight(Packet& b, const LightSettings& l) {
    // A new colour goes into the first entry, so the other six stay as they are for FN+].
    if (l.color == rainbowColor) {
        b[46] = 7;
    } else if (l.color != staticColor(std::span<const Byte>(b).subspan(5))) {
        b[9] = static_cast<Byte>(l.color);
        b[10] = static_cast<Byte>(l.color >> 8);
        b[11] = static_cast<Byte>(l.color >> 16);
        b[46] = 0;
    }
    b[41] = static_cast<Byte>((b[41] & ~0x03u) | (l.on ? 0x01u : 0u) | (l.direction ? 0x02u : 0u));
    b[42] = static_cast<Byte>(std::clamp(l.brightness, 0, 4));
    b[43] = static_cast<Byte>(std::clamp(l.mode, 0, ledEffectCount - 1));
    b[44] = static_cast<Byte>(std::clamp(l.speed, 0, 4));
}

std::string writeLightsIn(hid::Transaction& t, int slot, const LightSettings& light, const KeyColors* keys) {
    std::string err;
    int active = 0;
    if (err = t.activeSlot(active); !err.empty())
        return err;
    if (active != slot)
        return std::format("The keyboard is on P{} now, so the light was not changed", active + 1);
    Packet block{};
    if (!t.readGlobalBlock(block, err))
        return err;
    if (keys && !hid::writeKeyColors(t, keyColorsFor(light.mode, *keys), err))
        return err;
    const Byte oldEntry = block[46];
    putLight(block, light);
    if (!t.writeGlobalBlock(block, err) || (block[46] != oldEntry && !redraw(t, block, err)))
        return err;
    Packet now{};
    if (!t.readGlobalBlock(now, err))
        return err;
    return std::equal(block.begin() + 5, block.begin() + 47, now.begin() + 5) ? std::string{}
                                                                             : "The keyboard did not take the light settings";
}

} // namespace

std::string writeLights(int slot, const LightSettings& light, const KeyColors* keys) {
    hid::Transaction t;
    std::string err = t.open();
    if (err.empty() && !(err = writeLightsIn(t, slot, light, keys)).empty())
        t.close();
    return err;
}

// ----------------------------------------------------------------------------------------------
// Files

std::string encodeKeyColors(const KeyColors& c) {
    std::string o;
    for (std::size_t i = 0; i < keyCount; ++i)
        o += std::format("{}[{}, \"{:06X}\"]", i ? ", " : "", keymap[i].hid, c[i] & 0xFFFFFFu);
    return "[" + o + "]";
}

std::optional<KeyColors> parseKeyColors(const Json* v) {
    if (!v || v->kind != Json::Kind::Array)
        return std::nullopt;
    KeyColors out{};
    for (const auto& e : v->items) {
        if (e.items.size() != 2 || e.items[1].kind != Json::Kind::String)
            return std::nullopt;
        const auto idx = findKeyByHid(static_cast<Byte>(Json::toInt(&e.items[0], 0, 0, 255)));
        const auto rgb = parseHexColor(e.items[1].str);
        if (!rgb)
            return std::nullopt;
        if (idx)
            out[*idx] = *rgb;
    }
    return out;
}

namespace {

namespace fs = std::filesystem;

constexpr std::string_view lookFormat = "mg75-pro-light";
constexpr std::string_view slotFormat = "mg75-pro-key-colors";

fs::path appFolder() { return macroLibraryDir().parent_path(); }
fs::path lookFile(const std::string& name) { return appFolder() / "lights" / fromUtf8(cleanProfileName(name) + ".json"); }

void addStarterLooks() {
    auto save = [](const char* name, int mode, std::uint32_t color, int brightness = 4) {
        LightLook l;
        l.name = name;
        l.light.mode = mode;
        l.light.color = color;
        l.light.brightness = brightness;
        saveLightLook(l);
    };
    save("White", staticEffect, 0xFFFFFF);
    save("Night Red", staticEffect, 0xFF0000, 1);
    save("Rainbow Wave", 12, 0xFF0000); // Wave Motion
    LightLook fps;
    fps.name = "WASD";
    fps.light.mode = perKeyEffect;
    fps.keys.emplace().fill(0x000018);
    for (const Byte h : {0x1A, 0x04, 0x16, 0x07})
        (*fps.keys)[*findKeyByHid(h)] = 0xFF0000;
    for (const Byte h : {0xE1, 0xE0, 0x2C, 0x14, 0x08, 0x15, 0x09, 0x0A, 0x2B})
        (*fps.keys)[*findKeyByHid(h)] = 0xFF7000;
    saveLightLook(fps);
}

} // namespace

std::string encodeLookJson(const LightLook& look) {
    const auto& l = look.light;
    std::string o = std::format("{{\n  \"format\": {},\n  \"version\": 1,\n  \"on\": {},\n  \"effect\": {},\n  \"brightness\": {},\n"
                                "  \"speed\": {},\n  \"direction\": {},\n  \"color\": \"{}\"",
        jsonString(lookFormat), l.on, l.mode, l.brightness, l.speed, l.direction ? 1 : 0,
        l.color == rainbowColor ? std::string("rainbow") : std::format("{:06X}", l.color & 0xFFFFFFu));
    if (look.keys)
        o += ",\n  \"keyColors\": " + encodeKeyColors(*look.keys);
    return o + "\n}\n";
}

std::string parseLookJson(const std::string& text, LightLook& out) {
    Json j;
    if (!JsonParser(text).parse(j) || j.kind != Json::Kind::Object || j.text("format") != lookFormat)
        return "This file is not a saved light";
    if (j.integer("version", 0, 0, 1000000) != 1)
        return "This light was saved by a newer version of mg75-pro";
    LightSettings l;
    l.on = j.integer("on", 1, 0, 1) != 0;
    l.direction = j.integer("direction", 0, 0, 1) != 0;
    l.mode = static_cast<int>(j.integer("effect", 0, 0, ledEffectCount - 1));
    l.brightness = static_cast<int>(j.integer("brightness", 4, 0, 4));
    l.speed = static_cast<int>(j.integer("speed", 3, 0, 4));
    const auto colorText = j.text("color");
    const auto color = colorText == "rainbow" ? std::optional(rainbowColor) : parseHexColor(colorText);
    std::optional<KeyColors> keys = parseKeyColors(j.get("keyColors"));
    if (!color || (j.get("keyColors") && !keys))
        return "The colours in this light are damaged";
    l.color = *color;
    out.light = l;
    out.keys = keys;
    return {};
}

std::vector<LightLook> loadLightLooks() {
    std::error_code ec;
    const auto dir = appFolder() / "lights";
    if (fs::create_directories(dir, ec))
        addStarterLooks();
    std::vector<LightLook> out;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fe;
        if (!it->is_regular_file(fe) || it->path().extension() != ".json")
            continue;
        LightLook l;
        l.name = toUtf8(it->path().stem());
        std::string text;
        l.error = readFile(it->path(), text);
        if (l.error.empty())
            l.error = parseLookJson(text, l);
        out.push_back(std::move(l));
    }
    std::ranges::sort(out, {}, &LightLook::name);
    return out;
}

std::string freeLookName(const std::string& wanted) {
    const auto base = cleanProfileName(wanted);
    std::string name = base;
    std::error_code ec;
    for (int n = 2; fs::exists(lookFile(name), ec); ++n)
        name = std::format("{} {}", base, n);
    return name;
}

std::string saveLightLook(const LightLook& look) {
    std::error_code ec;
    fs::create_directories(appFolder() / "lights", ec);
    return writeFile(lookFile(look.name), encodeLookJson(look));
}

std::string renameLightLook(const std::string& from, const std::string& to) {
    const auto a = lookFile(from), b = lookFile(to);
    if (a == b)
        return {};
    std::error_code ec;
    if (fs::exists(b, ec) && !fs::equivalent(a, b, ec))
        return std::format("A light named \"{}\" already exists", cleanProfileName(to));
    fs::rename(a, b, ec);
    return ec ? "Could not rename the light" : std::string{};
}

std::string deleteLightLook(const std::string& name) {
    std::error_code ec;
    return fs::remove(lookFile(name), ec) && !ec ? std::string{} : "Could not delete " + name;
}

SlotKeyColors loadSlotKeyColors() {
    SlotKeyColors out;
    std::string text;
    Json j;
    if (!readFile(appFolder() / "key-colors.json", text).empty() || !JsonParser(text).parse(j) || j.text("format") != slotFormat)
        return out;
    const auto& slots = j.list("slots");
    for (std::size_t i = 0; i < out.size() && i < slots.size(); ++i)
        out[i] = parseKeyColors(&slots[i]);
    return out;
}

std::string saveSlotKeyColors(const SlotKeyColors& colors) {
    std::error_code ec;
    fs::create_directories(appFolder(), ec);
    std::string o = std::format("{{\n  \"format\": {},\n  \"version\": 1,\n  \"slots\": [", jsonString(slotFormat));
    for (std::size_t i = 0; i < colors.size(); ++i)
        o += (i ? ",\n    " : "\n    ") + (colors[i] ? encodeKeyColors(*colors[i]) : std::string("null"));
    return writeFile(appFolder() / "key-colors.json", o + "\n  ]\n}\n");
}

} // namespace mg75
