#include "app_settings.h"
#include "hid_internal.h"
#include "keymap.h"
#include "lights.h"
#include "mg75.h"
#include "press_trace.h"
#include "profile.h"
#include "profile_store.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <string_view>
#include <thread>

namespace {

using mg75::ProfileData;

int failures = 0;
void check(const std::string& what, bool ok, const std::string& detail = {}) {
    std::cout << (ok ? "  ok    " : "  FAIL  ") << what << (detail.empty() ? "" : " - " + detail) << "\n";
    failures += !ok;
}
void show(const std::vector<mg75::ProfileChange>& d) {
    for (const auto& c : d)
        std::cout << "          " << c.what << ": " << c.detail << "\n";
}

// A profile that uses everything a profile can hold.
ProfileData busyProfile() {
    auto p = mg75::defaultProfile();
    auto key = [&](std::uint8_t hid) -> mg75::ProfileKey& { return p.keys[*mg75::findKeyByHid(hid)]; };
    p.firmware = "App V1.1.12";
    p.rateIdx = 1;
    p.globalActUm = 1900;
    for (auto& k : p.keys)
        k.actUm = 1900;
    p.setBlockByte(41, 0x31);
    p.setBlockByte(42, 2);
    p.setBlockByte(43, 3);
    p.setBlockByte(11, 0x12);
    key(0x1A).mode = 0x20; // W: RT + Intent + flag
    key(0x1A).actUm = 1600;
    key(0x1A).rtPressUm = 150;
    key(0x1A).rtReleaseUm = 160;
    key(0x1A).topDzUm = 110;
    key(0x1A).botDzUm = 120;
    key(0x1A).sel5 = mg75::encodeSel5(true, 100);
    key(0x1A).sel6 = 2075;
    key(0x1A).sel7 = 200;
    key(0x39).map = {0x4D, 0x05, 0x06, 0x07}; // Caps: all four layers
    p.socd.push_back({0x04, 0x07, 4, 8, 0x2A, 64, 0}); // A/D
    key(0x04).mode = 0x28;
    key(0x07).mode = 0x18;
    key(0x50).mode = key(0x4F).mode = 0x19; // arrows: RS
    key(0x50).rsPairHid = 0x4F;
    key(0x4F).rsPairHid = 0x50;
    mg75::ProfileMacro m;
    m.slot = 0;
    m.name = "caf\u00e9 \"quoted\"";
    m.events = {{0x04, 0x01000000u}, {0x04, 0x0800000Au}, {0x05, 0x01000005u}, {0x05, 0x08000005u}};
    p.macros.push_back(m);
    m.slot = 5; // long: more than one packet, chained into slot 7
    m.name.clear();
    m.flags = 0x71;
    m.loopMode = 2;
    m.repeat = 0xFFFF;
    m.gap = 25;
    m.events.clear();
    for (int i = 0; i < 42; ++i) {
        m.events.push_back({0x06, 0x01000001u});
        m.events.push_back({0x06, 0x08000002u});
    }
    p.macros.push_back(m);
    m.slot = 7;
    m.flags = 0;
    m.events.resize(9);
    p.macros.push_back(m);
    key(0x42).mode = 0x16; // F9: macro key
    key(0x42).macroSlot = 0;
    key(0x42).macroCount = 4;
    key(0x43).map[1] = 0xF605; // FN+F10: layer macro
    return p;
}

// No keyboard needed: file format, diff and firmware fitting.
void testProfileLogic() {
    std::cout << "Profile logic\n";
    const auto p = busyProfile();
    std::vector<std::string> w;
    const auto fit = mg75::adaptProfile(p, 10112, w);
    check("a full profile fits App V1.1.12 unchanged", w.empty() && fit.sameSettings(p), w.empty() ? "" : w.front());
    show(mg75::diffProfiles(p, fit));

    ProfileData back;
    std::string at;
    const auto json = mg75::encodeProfileJson(p, "2026-01-02 03:04:05");
    const auto err = mg75::parseProfileJson(json, back, at);
    check("JSON round trip", err.empty() && back.sameSettings(p) && at == "2026-01-02 03:04:05" &&
              back.macros[0].name == p.macros[0].name, err);

    bool each = true;
    auto differs = [&](const std::function<void(ProfileData&)>& f) {
        auto q = p;
        f(q);
        each &= !q.sameSettings(p) && !mg75::diffProfiles(p, q).empty();
    };
    for (std::size_t b = 0; b < p.block.size(); ++b)
        for (int bit = 0; bit < 8; ++bit)
            differs([&](ProfileData& q) { q.block[b] ^= static_cast<std::uint8_t>(1 << bit); });
    differs([](ProfileData& q) { q.rateIdx = 2; });
    differs([](ProfileData& q) { q.globalActUm = 1000; });
    differs([](ProfileData& q) { q.socd[0].delay ^= 1; });
    differs([](ProfileData& q) { q.socd.clear(); });
    differs([](ProfileData& q) { std::swap(q.socd[0].keyA, q.socd[0].keyB); });
    differs([](ProfileData& q) { q.macros[1].events[80].second ^= 1; });
    differs([](ProfileData& q) { q.macros.pop_back(); });
    for (int f = 0; f < 15; ++f)
        differs([f](ProfileData& q) {
            auto& k = q.keys[20];
            std::uint16_t* n[] = {&k.actUm, &k.sel5, &k.sel6, &k.sel7, &k.rtPressUm, &k.rtReleaseUm, &k.topDzUm, &k.botDzUm,
                &k.map[0], &k.map[1], &k.map[2], &k.map[3]};
            if (f < 12) *n[f] ^= 1;
            else if (f == 12) k.mode ^= 0x10;
            else if (f == 13) k.rsPairHid ^= 4;
            else k.macroSlot = 3;
        });
    check("every setting shows up in the diff", each);

    w.clear();
    const auto old = mg75::adaptProfile(p, 10100, w);
    check("stock firmware: V1.1.x features dropped with warnings", old.macros.empty() && old.socd.empty() && !old.rawAdc() &&
              old.keys[*mg75::findKeyByHid(0x1A)].sel5 == 1000 && old.keys[*mg75::findKeyByHid(0x43)].map[1] == 0x10EA && w.size() >= 5,
        std::format("{} warnings", w.size()));
    std::vector<std::string> w2;
    check("fitting twice changes nothing more", mg75::adaptProfile(old, 10100, w2).sameSettings(old));

    auto bad = p;
    bad.keys[10].map[0] = 0xF100;                     // Factory Reset where stock has none
    bad.keys[*mg75::findKeyByHid(0x4F)].rsPairHid = 0x51; // broken RS pair
    bad.keys[11].mode = 0x21;                         // DKS
    bad.macros.erase(bad.macros.begin() + 2);         // chain target
    w.clear();
    const auto safe = mg75::adaptProfile(bad, 10112, w);
    int resets = 0;
    for (const auto& k : safe.keys)
        resets += static_cast<int>(std::ranges::count(k.map, 0xF100));
    check("Factory Reset is never placed on another key", resets == 1);
    check("broken pairs, DKS keys and chains are dropped", safe.keys[11].mode == 0x20 && safe.macros[1].flags == 0 &&
              safe.keys[*mg75::findKeyByHid(0x50)].keyType() == 0 && safe.keys[*mg75::findKeyByHid(0x4F)].keyType() == 0 && w.size() == 3,
        std::format("{} warnings", w.size()));

    int accepted = 0;
    for (std::size_t n = 0; n + 2 < json.size(); n += 7)
        accepted += mg75::parseProfileJson(json.substr(0, n), back, at).empty();
    for (const char* t : {"", "{}", "[]", "null", "{\"format\":\"mg75-pro-profile\"}", "{\"format\":\"mg75-pro-profile\",\"version\":2}"})
        accepted += mg75::parseProfileJson(t, back, at).empty();
    accepted += mg75::parseProfileJson(std::string(100000, '['), back, at).empty();
    check("damaged files are refused", accepted == 0);
    check("odd names are cleaned", mg75::cleanProfileName("a/b:c. ") == "abc" && mg75::cleanProfileName("con") == "_con" &&
              mg75::cleanProfileName("  ") == "Untitled" && mg75::cleanProfileName(std::string(79, 'x') + "\u00e9") == std::string(79, 'x'));
}

// No keyboard needed: what counts as "something in a profile", and the Fn+F1..F4 profile keys.
void testProfileKeys() {
    std::cout << "Profile keys and summary\n";
    auto p = mg75::defaultProfile();
    auto fn = [&](std::uint8_t hid) -> std::uint16_t& { return p.keys[*mg75::findKeyByHid(hid)].map[1]; };
    check("factory settings have an empty summary", mg75::profileSummary(p).empty(), mg75::profileSummary(p));
    for (auto& k : p.keys)
        k.mode = 0x10;
    check("Fixed at the factory depth is not a change", mg75::profileSummary(p).empty(), mg75::profileSummary(p));
    fn(0x3A) = 0;      // F1: disabled
    fn(0x3C) = 0x10CD; // F3: the user's own action
    check("free keys are counted", mg75::missingProfileKeys(p) == 3);
    check("only free keys are taken", mg75::addProfileKeys(p) == 3 && fn(0x3A) == 0xF108 && fn(0x3B) == 0xF109 &&
              fn(0x3C) == 0x10CD && fn(0x3D) == 0xF10C && mg75::missingProfileKeys(p) == 0 && mg75::addProfileKeys(p) == 0);
    check("only the user's own action counts", mg75::profileSummary(p) == "1 remapped key", mg75::profileSummary(p));
    const auto busy = mg75::profileSummary(busyProfile());
    check("a full profile lists its parts", busy == "80 tuned keys · 3 remapped keys · 1 SOCD pair · 1 Deepest Key pair · 3 macros · "
                                                    "Super-Responsive · raw ADC · 4000 Hz · own lighting", busy);

    mg75::AppSettings s{true, {0x123456, 0xFF0000}};
    check("settings round trip", mg75::parseAppSettings(mg75::encodeAppSettings(s)) == s);
    s.palette.clear();
    check("an empty palette stays empty", mg75::parseAppSettings(mg75::encodeAppSettings(s)) == s);
    check("damaged settings take the defaults", mg75::parseAppSettings("{") == mg75::AppSettings{});
}

// No keyboard needed: the recording behind the press graph.
void testPressTrace() {
    std::cout << "Press graph\n";
    using mg75::TraceSample;
    const auto demo = mg75::demoTrace();
    const auto sw = demo.lastSwitch();
    check("a 4 ms overlap is measured", sw && sw->overlap && std::abs(sw->ms - 4) < 0.01, sw ? std::format("{} ms", sw->ms) : "none");
    check("velocity presses are marked", std::ranges::any_of(demo.samples, [](const auto& s) { return s.flags[0] & TraceSample::Intent; }));

    const auto a = *mg75::findKeyByHid(0x04), d = *mg75::findKeyByHid(0x07);
    mg75::PressTrace tr;
    tr.configure(int(a), int(d));
    mg75::TelemetryFrame rest, down;
    down.depthUm[a] = 2000;
    down.pressState[a] = 1;
    check("rest records nothing", !tr.feed(1000, rest) && !tr.feed(1004, rest) && tr.snapshot().samples.empty());
    tr.feed(2000, rest);
    tr.feedOutput(2009, a, true);
    tr.feed(2010, down);
    tr.feed(2012, down);
    check("key repeat is ignored", !tr.feedOutput(2015, a, true) && !tr.feedOutput(2015, 0, true));
    tr.feedOutput(2020, a, false);
    tr.feed(2021, rest);
    tr.markIntent(a); // the report arrives after the tap ended
    auto s = tr.snapshot();
    check("a late report marks the finished tap", s.samples.size() == 3 && (s.samples[0].flags[0] & TraceSample::Intent) &&
              (s.samples[1].flags[0] & TraceSample::Intent) && !(s.samples[2].flags[0] & TraceSample::Intent));
    tr.feedOutput(2032.5, d, true);
    check("a gap is measured", tr.snapshot().lastSwitch() && !tr.snapshot().lastSwitch()->overlap &&
              std::abs(tr.snapshot().lastSwitch()->ms - 12.5) < 0.01);
    tr.feedOutput(2040, d, false);
    tr.feed(2041, rest);
    const double before = tr.snapshot().now;
    check("a long rest stops the clock", !tr.feed(9000, rest) && tr.snapshot().now == before);
    tr.feedOutput(10000, a, true);
    s = tr.snapshot();
    check("the rest is cut out, not timed as a gap", s.breaks.size() == 1 && s.now - before < 10 &&
              s.lastSwitch() && std::abs(s.lastSwitch()->ms - 12.5) < 0.01);
    for (double t = 10001; t < 30000; t += 2)
        tr.feed(t, down);
    s = tr.snapshot();
    check("only the last seconds are kept", s.now - s.samples.front().t <= mg75::PressTrace::keepMs && s.breaks.empty());
    tr.configure(int(a), int(d));
    const bool kept = !tr.snapshot().samples.empty();
    tr.configure(int(a), -1);
    check("changing keys starts over", kept && tr.snapshot().samples.empty());
}

// No keyboard needed: saved looks and key colours.
void testLightLogic() {
    std::cout << "Light logic\n";
    mg75::LightLook look;
    look.name = "Test";
    look.light = {true, true, mg75::perKeyEffect, 2, 1, 0x123456};
    look.keys.emplace();
    for (std::size_t i = 0; i < mg75::keyCount; ++i)
        (*look.keys)[i] = static_cast<std::uint32_t>(i * 0x030507u) & 0xFFFFFFu;
    const auto json = mg75::encodeLookJson(look);
    mg75::LightLook back;
    back.name = look.name;
    const auto err = mg75::parseLookJson(json, back);
    check("look round trip", err.empty() && mg75::sameLight(back.light, look.light) && back.keys == look.keys, err);

    int accepted = 0;
    for (std::size_t n = 0; n + 2 < json.size(); n += 5)
        accepted += mg75::parseLookJson(json.substr(0, n), back).empty();
    for (const char* t : {"", "{}", "[]", "null"})
        accepted += mg75::parseLookJson(t, back).empty();
    check("damaged looks are refused", accepted == 0, std::format("{} accepted", accepted));
    check("hex colours", mg75::parseHexColor("#FF8800") == 0xFF8800u && mg75::parseHexColor("f80") == 0xFF8800u &&
              !mg75::parseHexColor("") && !mg75::parseHexColor("GG0000") && !mg75::parseHexColor("12345"));

    auto a = look.light, b = look.light;
    b.speed = 4;
    b.color = 1;
    check("unused settings do not make a look differ", mg75::sameLight(a, b));
    b.brightness = 0;
    check("used ones do", !mg75::sameLight(a, b));

    auto p = busyProfile(), q = p;
    p.keyColors = look.keys;
    check("key colours show in a profile diff", !p.sameSettings(q) && !mg75::diffProfiles(q, p).empty());
    ProfileData r;
    std::string at;
    const auto perr = mg75::parseProfileJson(mg75::encodeProfileJson(p, ""), r, at);
    check("key colours survive a profile file", perr.empty() && r.keyColors == p.keyColors, perr);
}

// Writes the effect settings of the active slot and puts them back. Never writes per-key colours:
// they cannot be read, so they could not be restored.
void testLightsOnKeyboard() {
    std::cout << "Lights on the keyboard\n";
    const auto snap = mg75::readFullSnapshot();
    if (!snap.snapshot)
        return check("read", false, snap.error);
    const auto& g = snap.snapshot->global;
    const int slot = g.profileIndex;
    ProfileData before, after;
    if (const auto err = mg75::readSlotProfile(slot, before); !err.empty())
        return check("read slot", false, err);
    std::string name;
    if (const auto err = mg75::backUpSlot(slot, before, name); !err.empty())
        return check("back up slot", false, err);
    std::cout << "  backup \"" << name << "\"\n";
    const mg75::LightSettings old{g.ledOn, g.ledDirection, g.ledMode, g.ledBrightness, g.ledSpeed,
        g.ledColor};
    check("another slot is refused", !mg75::writeLights((slot + 1) % 4, old, nullptr).empty());
    for (const mg75::LightSettings& l : {mg75::LightSettings{true, false, 0, 2, 3, 0x3060C0},
             mg75::LightSettings{true, false, 0, 4, 3, mg75::rainbowColor},
             mg75::LightSettings{true, true, 7, 4, 1, 0x3060C0}, mg75::LightSettings{false, false, 21, 0, 0, 0xFFFFFF}}) {
        const auto err = mg75::writeLights(slot, l, nullptr);
        const auto now = mg75::readFullSnapshot();
        check(std::format("effect {} reads back", l.mode), err.empty() && now.snapshot && now.snapshot->global.ledOn == l.on &&
                  now.snapshot->global.ledDirection == l.direction && now.snapshot->global.ledMode == l.mode &&
                  now.snapshot->global.ledBrightness == l.brightness && now.snapshot->global.ledSpeed == l.speed &&
                  now.snapshot->global.ledColor == l.color, err);
    }
    // The whole block, not writeLights(): the test colours replaced the first palette entry.
    std::string err2;
    {
        mg75::hid::Transaction t;
        err2 = t.open();
        mg75::hid::Packet b{};
        if (err2.empty() && t.readGlobalBlock(b, err2)) {
            std::ranges::copy(before.block, b.begin() + 5);
            t.writeGlobalBlock(b, err2);
        }
    }
    check("restore", err2.empty(), err2);
    std::this_thread::sleep_for(std::chrono::milliseconds(1200)); // the firmware saves about 0.5 s later
    const auto err = mg75::readSlotProfile(slot, after);
    check("the slot is as it was", err.empty() && after.sameSettings(before), err);
    if (err.empty())
        show(mg75::diffProfiles(before, after));
}

// Backs up all four slots to files, exercises P4, then puts P4 back and proves nothing changed.
void testProfilesOnKeyboard() {
    constexpr int slot = 3;
    std::cout << "Profiles on the keyboard (test slot P4)\n";
    std::array<ProfileData, 4> before;
    for (int i = 0; i < 4; ++i) {
        if (const auto err = mg75::readSlotProfile(i, before[i]); !err.empty())
            return check(std::format("read P{}", i + 1), false, err);
        std::string name;
        if (const auto err = mg75::backUpSlot(i, before[i], name); !err.empty())
            return check(std::format("back up P{}", i + 1), false, err);
        std::cout << std::format("  P{}: {} (backup \"{}\")\n", i + 1, mg75::profileSummary(before[i]), name);
        show(mg75::diffProfiles(mg75::defaultProfile(), before[i]));
    }
    if (!mg75::unsavedContentWarning(before[slot]).empty())
        return check("P4 can be restored", false, "it has DKS/MPT-type keys; test skipped");
    const auto snap = mg75::readFullSnapshot();
    const int active = snap.snapshot ? snap.snapshot->global.profileIndex : -1;

    auto apply = [&](const char* what, const ProfileData& p) {
        std::vector<std::string> w;
        const auto fit = mg75::adaptProfile(p, mg75::parseAppVersion(before[slot].firmware), w);
        const auto t0 = std::chrono::steady_clock::now();
        const auto r = mg75::applyProfileToSlot(slot, fit, [](const ProfileData&) { return std::string{}; });
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(std::format("{} ({:.1f} s)", what, sec), r.error.empty(), r.error);
        show(r.mismatches);
    };
    const auto refused = mg75::applyProfileToSlot(slot, busyProfile(), [](const ProfileData&) { return std::string("no backup"); });
    check("no backup, no write", refused.error == "no backup" && !refused.written);
    apply("full profile reads back from flash", busyProfile());
    apply("restore P4", before[slot]);

    for (int i = 0; i < 4; ++i) {
        ProfileData now;
        const auto err = mg75::readSlotProfile(i, now);
        check(std::format("P{} is as it was", i + 1), err.empty() && now.sameSettings(before[i]), err);
        if (err.empty())
            show(mg75::diffProfiles(before[i], now));
    }
    const auto after = mg75::readFullSnapshot();
    check("active slot is as it was", after.snapshot && after.snapshot->global.profileIndex == active, after.error);
}

// Puts the profile keys on every slot as the Profiles tab does, then restores each slot it changed.
void testProfileKeysOnKeyboard() {
    std::cout << "Profile keys on the keyboard\n";
    std::array<ProfileData, 4> before, with;
    if (const auto err = mg75::readAllSlots(false, before); !err.empty())
        return check("read all slots", false, err);
    for (int i = 0; i < 4; ++i) {
        if (!mg75::unsavedContentWarning(before[i]).empty())
            return check(std::format("P{} can be restored", i + 1), false, "it has DKS/MPT-type keys; test skipped");
        std::string name;
        if (const auto err = mg75::backUpSlot(i, before[i], name); !err.empty())
            return check(std::format("back up P{}", i + 1), false, err);
        std::cout << std::format("  P{} backup \"{}\"\n", i + 1, name);
    }
    auto err = mg75::readAllSlots(true, with);
    check("add the keys", err.empty(), err);
    for (int i = 0; i < 4; ++i) {
        auto want = before[i];
        const int added = mg75::addProfileKeys(want);
        if (err.empty())
            check(std::format("P{}: {} key(s) added, nothing else changed", i + 1, added), with[i].sameSettings(want));
        if (added == 0)
            continue;
        const auto r = mg75::applyProfileToSlot(i, before[i], [](const ProfileData&) { return std::string{}; });
        check(std::format("P{} restored and read back", i + 1), r.error.empty(), r.error);
        show(r.mismatches);
    }
}

} // namespace

int main(int argc, char** argv) {
    // Recovery: --restore-slot <1-4> <profile.json> writes a saved profile or backup to a slot.
    if (argc == 4 && std::string_view(argv[1]) == "--restore-slot") {
        const int slot = argv[2][0] - '1';
        std::ifstream f(argv[3], std::ios::binary);
        const std::string text(std::istreambuf_iterator<char>(f), {});
        ProfileData p;
        std::string savedAt;
        if (const auto err = mg75::parseProfileJson(text, p, savedAt); !err.empty()) {
            std::cerr << err << "\n";
            return 1;
        }
        const auto snap = mg75::readFullSnapshot();
        std::vector<std::string> warnings;
        p = mg75::adaptProfile(p, snap.snapshot ? mg75::parseAppVersion(snap.snapshot->global.firmwareVersion) : 0, warnings);
        for (const auto& w : warnings)
            std::cout << w << "\n";
        const auto r = mg75::applyProfileToSlot(slot, p, [&](const ProfileData& cur) {
            show(mg75::diffProfiles(cur, p));
            return std::string{};
        });
        std::cout << (r.error.empty() ? std::string("Restored and read back") : r.error) << "\n";
        return r.error.empty() ? 0 : 1;
    }
    // Switches the active slot as Fn+F1..F4 do, to check that a running app follows.
    if (argc == 3 && std::string_view(argv[1]) == "--switch" && argv[2][0] >= '1' && argv[2][0] <= '4') {
        const auto err = mg75::writeProfileIndex(argv[2][0] - '1');
        std::cout << (err.empty() ? "switched" : err) << "\n";
        return err.empty() ? 0 : 1;
    }
    // Reads every slot and says what it holds. Switches slots, writes nothing.
    if (argc == 2 && std::string_view(argv[1]) == "--slots") {
        const auto seconds = [](auto from) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count(); };
        auto t0 = std::chrono::steady_clock::now();
        int slot = -1;
        ProfileData active;
        auto err = mg75::readActiveProfile(slot, active);
        std::cout << std::format("active P{} read in {:.2f} s {}\n", slot + 1, seconds(t0), err);
        t0 = std::chrono::steady_clock::now();
        std::array<ProfileData, 4> all;
        err = mg75::readAllSlots(false, all);
        for (std::size_t i = 0; i < all.size() && err.empty(); ++i)
            std::cout << std::format("P{}: [{}] {} profile keys missing\n", i + 1, mg75::profileSummary(all[i]), mg75::missingProfileKeys(all[i]));
        std::cout << std::format("all read in {:.2f} s {}\n", seconds(t0), err);
        return err.empty() ? 0 : 1;
    }
    for (int i = 1; i < argc; ++i) {
        const std::string_view a(argv[i]);
        if (a != "--test-profile-logic" && a != "--test-profiles" && a != "--test-profile-keys" && a != "--test-lights")
            continue;
        testProfileLogic();
        testProfileKeys();
        testLightLogic();
        testPressTrace();
        if (a == "--test-lights" && failures == 0)
            testLightsOnKeyboard();
        if (a == "--test-profiles" && failures == 0)
            testProfilesOnKeyboard();
        if (a == "--test-profile-keys" && failures == 0)
            testProfileKeysOnKeyboard();
        std::cout << (failures ? "FAILED\n" : "All passed\n");
        return failures ? 1 : 0;
    }
    bool showAll = false;
    bool trigger = false;
    bool layerMacroTest = false;
    bool rtBelowActTest = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--all")
            showAll = true;
        if (std::string_view(argv[i]) == "--trigger")
            trigger = true;
        if (std::string_view(argv[i]) == "--test-layer-macro")
            layerMacroTest = true;
        if (std::string_view(argv[i]) == "--test-rt-below-act")
            rtBelowActTest = true;
    }

    // Hardware test (App V1.1.11+): turn "RT below actuation only" on for F9 and read sel 5 back,
    // check that an Intent-off write keeps the flag, then turn it off and confirm sel 5 is restored.
    // Needs F9 with Intent off (its sel 6/7 are rewritten to OFF by the Intent step).
    if (rtBelowActTest) {
        constexpr std::uint8_t f9 = 0x42;
        const auto idx = *mg75::findKeyByHid(f9);
        auto sel5Now = [idx]() -> int {
            const auto r = mg75::readFullSnapshot();
            return r.snapshot ? r.snapshot->keys[idx].sel5 : -1;
        };
        const auto before = mg75::readFullSnapshot();
        if (!before.snapshot) {
            std::cerr << "Error: " << before.error << "\n";
            return 1;
        }
        const auto& kc = before.snapshot->keys[idx];
        if (kc.intentEnabled() || kc.keyType() == 1 || kc.keyType() == 2) {
            std::cerr << "F9 has Intent or DKS/MPT; test skipped\n";
            return 1;
        }
        const int orig = kc.sel5;
        const int rf = mg75::sel5RtFastUm(kc.sel5);
        int rc = 0;
        auto check = [&rc](const char* step, const std::string& err, int got, int want) {
            const bool ok = err.empty() && got == want;
            std::cout << std::format("{:28s} sel5={} (want {}) {}{}\n", step, got, want, ok ? "OK" : "FAILED",
                err.empty() ? "" : " — " + err);
            if (!ok)
                rc = 1;
        };
        std::cout << std::format("F9 sel5 before = {}\n", orig);
        auto err = mg75::writeKeyRtBelowAct({f9}, true);
        check("flag on", err, sel5Now(), mg75::encodeSel5(true, static_cast<std::uint16_t>(rf)));
        err = mg75::writeKeyIntent({f9}, false, 600, 80, 0);
        check("Intent off keeps flag", err, sel5Now(), mg75::encodeSel5(true, 0));
        err = mg75::writeKeyRtBelowAct({f9}, false);
        const int now = sel5Now();
        check("flag off (restore)", err, now, orig);
        return rc;
    }

    // Hardware test (App V1.1.10+): map FN+F4 to a one-tap macro through a free slot, check
    // the read-back, then restore F4's FN keycode. The slot it used stays unreferenced (free).
    if (layerMacroTest) {
        constexpr std::uint8_t f4 = 0x3D;
        const auto before = mg75::readFullSnapshot();
        if (!before.snapshot) {
            std::cerr << "Error: " << before.error << "\n";
            return 1;
        }
        const auto f4Idx = *mg75::findKeyByHid(f4);
        const std::uint16_t orig = before.snapshot->keys[f4Idx].mapFn;
        const auto compiled = mg75::compileMacroDsl("tap A 10ms\n");
        int slot = -1;
        const auto err = mg75::writeLayerMacro(f4, 1, compiled.events, compiled.header, slot);
        int rc = 0;
        if (!err.empty()) {
            std::cerr << "writeLayerMacro: " << err << "\n";
            rc = 1;
        } else {
            const auto after = mg75::readFullSnapshot();
            const std::uint16_t got = after.snapshot ? after.snapshot->keys[f4Idx].mapFn : 0;
            std::cout << std::format("slot {}  FN+F4 = 0x{:04X} (want 0x{:04X})\n", slot, got, 0xF600 | slot);
            if (got != (0xF600 | slot))
                rc = 1;
        }
        const auto restoreErr = mg75::writeKeyMapping({f4}, 1, orig);
        const auto restored = mg75::readFullSnapshot();
        const std::uint16_t now = restored.snapshot ? restored.snapshot->keys[f4Idx].mapFn : 0;
        std::cout << std::format("restored FN+F4 = 0x{:04X} (was 0x{:04X}) {}\n", now, orig,
            restoreErr.empty() && now == orig ? "OK" : "FAILED");
        return (rc == 0 && now == orig) ? 0 : 1;
    }

    // Read-only cmd 0x1E trigger report (App V1.1.10+): the newest Intent-key presses.
    if (trigger) {
        mg75::TriggerReport rep;
        if (const auto err = mg75::readTriggerReport(rep); !err.empty()) {
            std::cerr << "Error: " << err << "\n";
            return 1;
        }
        static constexpr const char* reasons[] = {"?", "normal", "intent", "rt", "rt_fast"};
        std::cout << std::format("Trigger report: seq={} now_ms={} entries={}\n", rep.seq, rep.nowMs,
            rep.entries.size());
        for (const auto& e : rep.entries) {
            const auto idx = mg75::findKeyByMatrix(e.row, e.col);
            std::cout << std::format("  {:9s} {:8s} raw={:4d} um  v={:4d} mm/s  age={} ms\n",
                idx ? mg75::keymap[*idx].name : "?", e.reason <= 4 ? reasons[e.reason] : "?", e.rawUm, e.vMmS,
                static_cast<std::uint16_t>(rep.nowMs - e.tMs));
        }
        return 0;
    }

    const auto res = mg75::readFullSnapshot();
    if (!res.snapshot) {
        std::cerr << "Error: " << res.error << "\n";
        return 1;
    }
    const auto& s = *res.snapshot;
    std::cout << std::format("Firmware: {}  |  Rate: {} Hz  |  Profile: {}  |  WinLock: {}  |  SR: {}\n",
        s.global.firmwareVersion, mg75::pollingRatesHz[s.global.pollingRateIdx], s.global.profileIndex + 1,
        s.global.winLocked ? "ON" : "OFF", s.global.superResponsive ? "ON" : "OFF");
    std::cout << std::format("Lighting: {}  mode={}  bri={}/4  spd={}/4  dir={}  RGB=({},{},{})\n",
        s.global.ledOn ? "ON" : "OFF", s.global.ledMode, s.global.ledBrightness, s.global.ledSpeed,
        s.global.ledDirection ? 1 : 0, (s.global.ledColor >> 16) & 0xFF, (s.global.ledColor >> 8) & 0xFF, s.global.ledColor & 0xFF);
    std::cout << std::format("Calibration: {}/{} keys calibrated (span > {} counts)\n",
        s.cal.calibratedCount(), mg75::keyCount, mg75::calGoodSpan);

    for (std::size_t i = 0; i < mg75::keyCount; ++i) {
        const auto& kd = mg75::keymap[i];
        const auto& kc = s.keys[i];
        const bool interesting = showAll || kc.mode != 0 || kc.intentEnabled() || kc.rtBelowActOnly() || kc.actUm != 2000;
        if (!kd.configurable || !interesting)
            continue;
        std::cout << std::format("  {:9s} (0x{:02X})  mode=0x{:02X}  act={:.2f}mm  RT=({:.2f}/{:.2f})  DZ=({:.2f}/{:.2f})  span={}",
            kd.name, kd.hid, kc.mode, kc.actUm / 1000.0, kc.rtPressUm / 1000.0, kc.rtReleaseUm / 1000.0,
            kc.topDzUm / 1000.0, kc.botDzUm / 1000.0, s.cal.span(i));
        if (kc.intentEnabled())
            std::cout << std::format("  INTENT(d_min={:.2f}mm, v={}mm/s, rt_fast={})",
                kc.intentDMinUm() / 1000.0, kc.intentVThresh(), kc.intentRtFastUm());
        if (kc.rtBelowActOnly())
            std::cout << "  RT_BELOW_ACT_ONLY";
        std::cout << "\n";
    }
    for (const auto& sp : s.socdPairs) {
        std::cout << std::format("SOCD: {} <-> {}  mode={}  ov={:.3f}..{:.3f}ms ({})  hyst={}um  bot={}\n",
            mg75::keyNameByHid(sp.keyA), mg75::keyNameByHid(sp.keyB), sp.mode,
            sp.ovMinTicks() * 0.125, sp.ovMaxTicks() * 0.125, sp.uniformDist() ? "uniform" : "tri",
            sp.hystUm(), sp.bothCancel() ? "both-cancel" : "last-to-bottom");
    }
    return 0;
}
