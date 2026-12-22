#include "mg75.h"

#include "hid_internal.h"
#include "hidapi.h"
#include "keycodes.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <format>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace mg75 {
namespace {

using Byte = std::uint8_t;
using Packet = std::array<Byte, 64>;

constexpr std::array<Byte, 8> heartbeatPrefix = {0x5C, 0x04, 0x80, 0x14, 0x00, 0x70, 0x00, 0xFF};

std::mutex& deviceMutex() {
    static std::mutex m;
    return m;
}

// The firmware saves key, SOCD, RS and lighting writes to flash about 0.5 s after the last one,
// and switching the onboard slot or changing the polling rate before that loses them. Both wait
// this long after the last write first.
constexpr auto deferredSaveSettle = std::chrono::milliseconds(1000);

std::chrono::steady_clock::time_point& lastConfigWrite() {
    static std::chrono::steady_clock::time_point t{};
    return t;
}

bool isConfigWrite(const Packet& pkt) {
    switch (pkt[2]) {
    case 0x18: case 0x20: case 0x23: case 0x29: case 0x2A: case 0x2C: case 0x2D: return pkt[4] != 0;
    case 0x21: return pkt[4] == 1 || pkt[4] == 2; // 3 and 4 are slot readbacks
    case 0x00: return pkt[4] == 0x50 && pkt[5] != 0xFF;
    default: return false;
    }
}

std::mutex& logMutex() {
    static std::mutex m;
    return m;
}

struct PacketLogStore {
    std::deque<PacketLogEntry> entries;
    std::uint64_t nextSeq = 1;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    std::atomic<bool> includeTelemetry{false};
    void (*notifier)(void*) = nullptr;
    void* notifierCtx = nullptr;
};

PacketLogStore& logStore() {
    static PacketLogStore s;
    return s;
}

std::string describePacket(bool isTx, const Packet& pkt) {
    const Byte cmd = pkt[2];
    const Byte base = static_cast<Byte>(cmd & 0x7Fu);
    switch (base) {
    case 0x00: {
        const Byte sub = isTx ? pkt[4] : pkt[5];
        if (sub == 0x0C) return "System: Start Calibration";
        if (sub == 0x0D) return "System: Save Calibration";
        if (sub == 0x20) return "System: Win-Lock";
        if (sub == 0x50) return "System: Polling Rate";
        if (sub == 0x70) return "System: Profile Slot";
        return std::format("System (sub 0x{:02X})", sub);
    }
    case 0x01: return "Version Query";
    case 0x1E: return isTx ? "Trigger Report Read" : "Trigger Report Reply";
    case 0x12: return std::format("Telemetry page {} sub {}", isTx ? pkt[4] : pkt[5], isTx ? pkt[5] : pkt[4]);
    case 0x18: return isTx ? (pkt[4] ? "Global/RGB Write" : "Global/RGB Read") : "Global/RGB Reply";
    case 0x20: return isTx ? (pkt[4] ? "Macro Events Write" : "Macro Events Read") : "Macro Events Reply";
    case 0x21: return isTx ? (pkt[4] ? "Macro Meta Write" : "Macro Meta Read") : "Macro Meta Reply";
    case 0x29: return isTx ? (pkt[4] ? "Global Actuation Write" : "Global Actuation Read") : "Global Actuation Reply";
    case 0x23: return isTx ? (pkt[4] ? "Key Param Write" : "Key Param Read") : "Key Param Reply";
    case 0x2C: return isTx ? (pkt[4] ? "SOCD Write" : "SOCD Read") : "SOCD Reply";
    case 0x2D: return isTx ? (pkt[4] ? "RS Write" : "RS Read") : "RS Reply";
    default:   return std::format("Cmd 0x{:02X}", cmd);
    }
}

thread_local bool quietPackets = false; // set around polls that would fill the log

void recordPacket(bool isTx, const Packet& pkt) {
    if (quietPackets)
        return;
    auto& s = logStore();
    const Byte base = static_cast<Byte>(pkt[2] & 0x7Fu);
    // The Lab polls the trigger report alongside telemetry; both stay out of the log unless asked.
    if ((base == 0x12 || base == 0x1E) && !s.includeTelemetry.load(std::memory_order_relaxed))
        return;

    void (*cb)(void*) = nullptr;
    void* cbCtx = nullptr;
    {
        std::scoped_lock lock(logMutex());
        PacketLogEntry e;
        e.seq = s.nextSeq++;
        e.relSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.t0).count();
        e.isTx = isTx;
        e.cmd = pkt[2];
        e.payloadLen = pkt[1];
        e.raw = pkt;
        e.summary = describePacket(isTx, pkt);
        s.entries.push_back(std::move(e));
        while (s.entries.size() > 200)
            s.entries.pop_front();
        cb = s.notifier;
        cbCtx = s.notifierCtx;
    }
    if (cb)
        cb(cbCtx);
}

class HidSession {
public:
    HidSession() = default;
    ~HidSession() { close(); }
    HidSession(const HidSession&) = delete;
    HidSession& operator=(const HidSession&) = delete;

    std::string open() {
        if (dev_)
            return {};
        if (hid_init() != 0)
            return "hid_init failed";
        hid_device_info* devs = hid_enumerate(vendorId, productId);
        std::string targetPath;
        for (hid_device_info* cur = devs; cur; cur = cur->next) {
            if (cur->usage_page == vendorUsagePage && cur->path) {
                targetPath = cur->path;
                break;
            }
        }
        hid_free_enumeration(devs);
        if (targetPath.empty())
            return "IROK MG75 PRO not found (close hid.irok.cc and check USB)";
        dev_ = hid_open_path(targetPath.c_str());
        if (!dev_)
            return "Could not open MG75 PRO HID channel (close hid.irok.cc)";
        return {};
    }

    bool isOpen() const { return dev_ != nullptr; }

    void close() {
        if (dev_) {
            hid_close(dev_);
            dev_ = nullptr;
        }
    }

    void drain() {
        if (!dev_)
            return;
        Packet tmp{};
        while (hid_read_timeout(dev_, tmp.data(), tmp.size(), 2) > 0) {
        }
    }

    static Packet frame(const std::vector<Byte>& raw) {
        Packet pkt{};
        const std::size_t n = std::min<std::size_t>(raw.size(), 64);
        std::copy_n(raw.begin(), n, pkt.begin());
        if (n >= 4) {
            pkt[1] = static_cast<Byte>(n - 4);
            pkt[3] = static_cast<Byte>((53u + pkt[0] + pkt[1] + pkt[2] + pkt[n - 1]) & 0xFFu);
        }
        return pkt;
    }

    bool writePacket(const Packet& pkt) {
        std::array<Byte, 65> out{};
        out[0] = 0x00; // Report ID 0
        std::copy(pkt.begin(), pkt.end(), out.begin() + 1);
        const bool ok = hid_write(dev_, out.data(), out.size()) >= 0;
        if (isConfigWrite(pkt))
            lastConfigWrite() = std::chrono::steady_clock::now();
        if (ok)
            recordPacket(true, pkt);
        return ok;
    }

    bool txrx(const Packet& pkt, Packet& reply, int timeoutMs = 400, bool drainFirst = true) {
        if (!dev_)
            return false;
        if (drainFirst)
            drain();
        if (!writePacket(pkt))
            return false;
        // "Profile 1 is active" is byte for byte the heartbeat, so it counts as a reply when asked for.
        const bool wantsProfile = pkt[2] == 0x00 && pkt[4] == 0x70;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            Packet r{};
            const int got = hid_read_timeout(dev_, r.data(), r.size(), 30);
            if (got <= 0)
                continue;
            if (!wantsProfile && std::equal(heartbeatPrefix.begin(), heartbeatPrefix.end(), r.begin()))
                continue;
            if (r[0] == 0x5C && r[2] == static_cast<Byte>(pkt[2] | 0x80u)) {
                reply = r;
                recordPacket(false, reply);
                return true;
            }
        }
        return false;
    }

    bool txrxCmd(const std::vector<Byte>& msg, Packet& reply, std::string& err, const char* label) {
        const Packet pkt = frame(msg);
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (txrx(pkt, reply)) {
                if (reply[4] == 0)
                    return true;
                err = std::format("{}: device error status {}", label, reply[4]);
                return false;
            }
        }
        err = std::format("{}: no reply from keyboard", label);
        return false;
    }

    // Non-blocking: throws away replies already queued (late packets of an earlier read)
    // without the 2 ms wait drain() costs, so the Lab's zero-sleep loop (firmware without cmd 0x1E) keeps its rate.
    void drainQueued() {
        if (!dev_)
            return;
        Packet tmp{};
        while (hid_read_timeout(dev_, tmp.data(), tmp.size(), 0) > 0) {
        }
    }

    enum class PageRead { Ok, Corrupt, Timeout };

    // A cmd 0x12 reply is 3 packets. Only packet 1 has a header (5c .. 92 .. page), and it
    // carries no sub (page 2 sub 1 and sub 2 both start 5c 80 92 a3 00 02 00 00), so packets
    // 2 and 3 cannot be checked directly. Queued input is dropped before the request, and a
    // second 5c .. 92 header inside the reply means packets from another read are mixed in:
    // the whole read is Corrupt and the caller asks again.
    PageRead readTelemetryPage(Byte page, Byte sub, std::array<Byte, 192>& out) {
        if (!dev_)
            return PageRead::Timeout;
        drainQueued();
        const Packet pkt = frame({0x5C, 0, 0x12, 0, page, sub, 0xFF, 0xFF});
        if (!writePacket(pkt))
            return PageRead::Timeout;
        int got = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(60);
        while (got < 3 && std::chrono::steady_clock::now() < deadline) {
            Packet r{};
            const int n = hid_read_timeout(dev_, r.data(), r.size(), 10);
            if (n <= 0)
                continue;
            if (std::equal(heartbeatPrefix.begin(), heartbeatPrefix.end(), r.begin()))
                continue;
            const bool header = r[0] == 0x5C && r[2] == 0x92;
            if (got == 0) {
                if (!header || r[5] != page)
                    continue;
            } else if (header) {
                return PageRead::Corrupt;
            }
            std::copy(r.begin(), r.end(), out.begin() + got * 64);
            ++got;
        }
        return got == 3 ? PageRead::Ok : PageRead::Timeout;
    }

    // Retries a Corrupt read; a Timeout fails at once (the keyboard is gone or busy).
    bool readTelemetryPageRetry(Byte page, Byte sub, std::array<Byte, 192>& out) {
        for (int attempt = 0; attempt < 3; ++attempt) {
            const PageRead r = readTelemetryPage(page, sub, out);
            if (r == PageRead::Ok)
                return true;
            if (r == PageRead::Timeout)
                return false;
        }
        return false;
    }

private:
    hid_device* dev_ = nullptr;
};

// Keep one shared persistent session under deviceMutex() so 60 Hz telemetry
// never re-opens/re-enumerates HID on every frame.
HidSession& sharedSession() {
    static HidSession s;
    return s;
}

std::string ensureOpen(HidSession& s) {
    return s.open();
}

std::uint16_t readU16Le(const Byte* p) {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t readU32Le(const Byte* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

bool readKeyParamBatch(HidSession& s, const std::vector<Byte>& hids, Byte selector,
    std::array<std::uint16_t, 256>& outValues, std::string& err) {
    for (std::size_t off = 0; off < hids.size(); off += 14) {
        const std::size_t chunk = std::min<std::size_t>(14, hids.size() - off);
        std::vector<Byte> msg = {0x5C, 0, 0x23, 0, 0x00};
        msg.reserve(5 + chunk * 4);
        for (std::size_t i = 0; i < chunk; ++i) {
            msg.push_back(hids[off + i]);
            msg.push_back(selector);
            msg.push_back(0x00);
            msg.push_back(0x00);
        }
        Packet r{};
        if (!s.txrxCmd(msg, r, err, "cmd 0x23 read"))
            return false;
        for (std::size_t i = 0; i < chunk; ++i) {
            const std::size_t pos = 5 + i * 4;
            if (pos + 3 < r.size() && r[pos] == hids[off + i])
                outValues[hids[off + i]] = readU16Le(&r[pos + 2]);
        }
    }
    return true;
}

using hid::ParamEntry;

bool writeKeyParamEntries(HidSession& s, const std::vector<ParamEntry>& entries, std::string& err) {
    for (std::size_t off = 0; off < entries.size(); off += 14) {
        const std::size_t chunk = std::min<std::size_t>(14, entries.size() - off);
        std::vector<Byte> msg = {0x5C, 0, 0x23, 0, 0x01};
        msg.reserve(5 + chunk * 4);
        for (std::size_t i = 0; i < chunk; ++i) {
            const auto& e = entries[off + i];
            msg.push_back(e.hid);
            msg.push_back(e.sel);
            msg.push_back(static_cast<Byte>(e.val & 0xFFu));
            msg.push_back(static_cast<Byte>((e.val >> 8) & 0xFFu));
        }
        Packet r{};
        if (!s.txrxCmd(msg, r, err, "cmd 0x23 write"))
            return false;
    }
    return true;
}

bool readCalibrationUnlocked(HidSession& s, CalibrationData& cal) {
    std::array<Byte, 192> min1{}, min2{}, rest1{}, rest2{};
    if (!s.readTelemetryPageRetry(7, 1, min1) || !s.readTelemetryPageRetry(7, 2, min2) ||
        !s.readTelemetryPageRetry(8, 1, rest1) || !s.readTelemetryPageRetry(8, 2, rest2))
        return false;
    for (std::size_t i = 0; i < keyCount; ++i) {
        const auto& k = keymap[i];
        const std::size_t idx = static_cast<std::size_t>((k.row % 3) * 21 + k.col);
        const auto& mBuf = (k.row < 3) ? min1 : min2;
        const auto& rBuf = (k.row < 3) ? rest1 : rest2;
        cal.minCal[i] = readU16Le(&mBuf[6 + idx * 2]);
        cal.restCal[i] = readU16Le(&rBuf[6 + idx * 2]);
    }
    return true;
}

// "App V1.1.9" from cmd 0x01, or "" on failure. Caller holds deviceMutex().
std::string readVersionUnlocked(HidSession& s) {
    Packet r{};
    std::string err;
    if (!s.txrxCmd({0x5C, 0, 0x01, 0, 0xFF, 0xFF}, r, err, "getVersion"))
        return {};
    std::string ver;
    for (std::size_t i = 30; i < 44 && r[i] != 0; ++i)
        if (r[i] >= 32 && r[i] < 127)
            ver.push_back(static_cast<char>(r[i]));
    return ver;
}

Packet globalBlockRequest() {
    Packet p{};
    p[0] = 0x5C;
    p[1] = 44;
    p[2] = 0x18;
    p[3] = static_cast<Byte>((53u + p[0] + p[1] + p[2] + 0u) & 0xFFu);
    return p;
}

bool readRateUnlocked(HidSession& s, int& rateIdx, std::string& err) {
    Packet r{};
    if (!s.txrxCmd({0x5C, 0, 0x00, 0, 0x50, 0xFF, 0xFF}, r, err, "getRate"))
        return false;
    rateIdx = std::clamp<int>(r[6], 0, 6);
    return true;
}

bool readSlotUnlocked(HidSession& s, int& slot, std::string& err) {
    Packet r{};
    if (!s.txrxCmd({0x5C, 0, 0x00, 0, 0x70, 0xFF, 0xFF}, r, err, "getProfile"))
        return false;
    slot = std::clamp<int>(r[6], 0, 3);
    return true;
}

// Polls until the keyboard answers again after a USB re-enumeration (polling rate change).
std::string waitForReconnect(HidSession& s) {
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    s.close();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    std::string err;
    while (std::chrono::steady_clock::now() < deadline) {
        int slot = 0;
        err = s.open();
        if (err.empty() && readSlotUnlocked(s, slot, err))
            return {};
        s.close();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return "The keyboard did not come back after a polling rate change: " + err;
}

std::string writeRateUnlocked(HidSession& s, int rateIdx) {
    Packet r{};
    std::string err;
    int before = -1;
    if (!readRateUnlocked(s, before, err)) {
        s.close();
        return err;
    }
    if (before == rateIdx)
        return {};
    // The USB restart drops a pending save (seen on App V1.1.12: key writes made just before were lost).
    std::this_thread::sleep_until(lastConfigWrite() + deferredSaveSettle);
    if (!s.txrxCmd({0x5C, 0, 0x00, 0, 0x50, static_cast<Byte>(rateIdx), 0xFF, 0xFF}, r, err, "setRate")) {
        s.close();
        return err;
    }
    return waitForReconnect(s);
}

std::string selectSlotUnlocked(HidSession& s, int slot) {
    std::string err;
    int cur = -1;
    int rateBefore = -1;
    if (!readSlotUnlocked(s, cur, err) || !readRateUnlocked(s, rateBefore, err)) {
        s.close();
        return err;
    }
    if (cur == slot)
        return {};
    std::this_thread::sleep_until(lastConfigWrite() + deferredSaveSettle);

    Packet r{};
    if (!s.txrxCmd({0x5C, 0, 0x00, 0, 0x70, static_cast<Byte>(slot), 0xFF, 0xFF}, r, err, "setProfile")) {
        s.close();
        return err;
    }
    // The polling rate belongs to the slot, so a switch can re-enumerate USB.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    int rateAfter = -1;
    std::string rerr;
    if (!readRateUnlocked(s, rateAfter, rerr) || rateAfter != rateBefore)
        if (auto e = waitForReconnect(s); !e.empty())
            return e;
    if (!readSlotUnlocked(s, cur, err)) {
        s.close();
        return err;
    }
    return cur == slot ? std::string{} : std::format("The keyboard stayed on P{} instead of switching to P{}", cur + 1, slot + 1);
}

std::vector<Byte> allConfigurableHids() {
    std::vector<Byte> out;
    out.reserve(keyCount);
    for (const auto& k : keymap)
        if (k.configurable)
            out.push_back(k.hid);
    return out;
}

} // namespace

namespace hid {

Transaction::Transaction() : lock_(deviceMutex()) {}
std::string Transaction::open() { return ensureOpen(sharedSession()); }
void Transaction::close() { sharedSession().close(); }
std::string Transaction::version() { return readVersionUnlocked(sharedSession()); }

bool Transaction::cmd(const std::vector<Byte>& msg, Packet& reply, std::string& err, const char* label) {
    return sharedSession().txrxCmd(msg, reply, err, label);
}
bool Transaction::send(const std::vector<Byte>& msg) {
    auto& s = sharedSession();
    return s.isOpen() && s.writePacket(HidSession::frame(msg));
}
bool Transaction::readParams(const std::vector<Byte>& hids, Byte sel, std::array<std::uint16_t, 256>& out,
    std::string& err) {
    return readKeyParamBatch(sharedSession(), hids, sel, out, err);
}
bool Transaction::writeParams(const std::vector<ParamEntry>& entries, std::string& err) {
    return writeKeyParamEntries(sharedSession(), entries, err);
}
bool Transaction::readGlobalBlock(Packet& out, std::string& err) {
    if (sharedSession().txrx(globalBlockRequest(), out) && out[4] == 0)
        return true;
    err = "cmd 0x18 read failed";
    return false;
}
bool Transaction::writeGlobalBlock(const Packet& block, std::string& err) {
    Packet w = block;
    w[0] = 0x5C;
    w[1] = 44;
    w[2] = 0x18;
    w[4] = 0x01;
    w[47] = 0xFF;
    std::fill(w.begin() + 48, w.end(), Byte{0});
    w[3] = static_cast<Byte>((53u + w[0] + w[1] + w[2] + w[47]) & 0xFFu);
    Packet reply{};
    if (sharedSession().txrx(w, reply) && reply[4] == 0)
        return true;
    err = "cmd 0x18 write failed";
    return false;
}
bool Transaction::readRate(int& rateIdx, std::string& err) { return readRateUnlocked(sharedSession(), rateIdx, err); }
std::string Transaction::writeRate(int rateIdx) { return writeRateUnlocked(sharedSession(), rateIdx); }
std::string Transaction::activeSlot(int& slot) {
    std::string err;
    return readSlotUnlocked(sharedSession(), slot, err) ? std::string{} : err;
}
std::string Transaction::selectSlot(int slot) { return selectSlotUnlocked(sharedSession(), slot); }

} // namespace hid

SnapshotResult readFullSnapshot() {
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    SnapshotResult res;
    if (auto err = ensureOpen(s); !err.empty()) {
        res.error = std::move(err);
        return res;
    }

    DeviceSnapshot snap;
    Packet r{};
    std::string err;

    // 1. Firmware version (cmd 0x01)
    if (!s.txrxCmd({0x5C, 0, 0x01, 0, 0xFF, 0xFF}, r, err, "getVersion")) {
        s.close();
        res.error = err;
        return res;
    }
    {
        std::string ver;
        for (std::size_t i = 30; i < 44 && r[i] != 0; ++i)
            if (r[i] >= 32 && r[i] < 127)
                ver.push_back(static_cast<char>(r[i]));
        snap.global.firmwareVersion = ver.empty() ? "Unknown" : ver;
    }

    // 2. Global items (cmd 0x00 sub 0x50 rate, 0x70 profile, 0x20 winlock)
    if (s.txrxCmd({0x5C, 0, 0x00, 0, 0x50, 0xFF, 0xFF}, r, err, "getRate"))
        snap.global.pollingRateIdx = std::clamp<int>(r[6], 0, 6);
    if (s.txrxCmd({0x5C, 0, 0x00, 0, 0x70, 0xFF, 0xFF}, r, err, "getProfile"))
        snap.global.profileIndex = std::clamp<int>(r[6], 0, 3);
    if (s.txrxCmd({0x5C, 0, 0x00, 0, 0x20, 0xFF, 0xFF}, r, err, "getWinLock"))
        snap.global.winLocked = (r[6] != 0);

    // 3. Global RGB / flags (cmd 0x18 read)
    {
        if (s.txrx(globalBlockRequest(), r) && r[4] == 0) {
            snap.global.raw18 = r;
            snap.global.ledColor = staticColor(std::span<const Byte>(r).subspan(5));
            snap.global.ledOn = (r[41] & 0x01u) != 0;
            snap.global.ledDirection = (r[41] & 0x02u) != 0;
            snap.global.superResponsive = (r[41] & 0x10u) != 0;
            snap.global.rawAdc = (r[41] & 0x20u) != 0;
            snap.global.ledBrightness = std::clamp<int>(r[42], 0, 4);
            snap.global.ledMode = std::clamp<int>(r[43], 0, 21);
            snap.global.ledSpeed = std::clamp<int>(r[44], 0, 4);
        }
    }

    // 4. Per-key parameters for all 80 configurable keys (cmd 0x23)
    const auto hids = allConfigurableHids();
    std::array<std::uint16_t, 256> vMap0{}, vMap1{}, vMode{}, vAct{}, vS5{}, vS6{}, vS7{}, vRtp{}, vRtr{}, vTdz{}, vBdz{};
    vMap1.fill(0x0001);
    vS5.fill(1000);
    vS6.fill(2000);
    vS7.fill(3000);
    if (!readKeyParamBatch(s, hids, 0, vMap0, err) ||
        !readKeyParamBatch(s, hids, 1, vMap1, err) ||
        !readKeyParamBatch(s, hids, 8, vMode, err) ||
        !readKeyParamBatch(s, hids, 4, vAct, err) ||
        !readKeyParamBatch(s, hids, 5, vS5, err) ||
        !readKeyParamBatch(s, hids, 6, vS6, err) ||
        !readKeyParamBatch(s, hids, 7, vS7, err) ||
        !readKeyParamBatch(s, hids, 20, vRtp, err) ||
        !readKeyParamBatch(s, hids, 21, vRtr, err) ||
        !readKeyParamBatch(s, hids, 22, vTdz, err) ||
        !readKeyParamBatch(s, hids, 23, vBdz, err)) {
        s.close();
        res.error = err;
        return res;
    }

    std::set<std::pair<Byte, Byte>> seenSocd;
    std::vector<Byte> rsKeys;
    std::vector<Byte> macroKeys;

    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable)
            continue;
        const Byte h = keymap[i].hid;
        auto& kc = snap.keys[i];
        kc.mapStd = vMap0[h];
        kc.mapFn = vMap1[h];
        kc.mode = static_cast<Byte>(vMode[h] & 0x3Fu);
        kc.actUm = vAct[h];
        kc.sel5 = vS5[h];
        kc.sel6 = vS6[h];
        kc.sel7 = vS7[h];
        kc.rtPressUm = vRtp[h];
        kc.rtReleaseUm = vRtr[h];
        kc.topDzUm = vTdz[h];
        kc.botDzUm = vBdz[h];

        if (kc.keyType() == 6) {
            macroKeys.push_back(h);
        } else if (kc.keyType() == 8) {
            Packet sr{};
            std::string serr;
            if (s.txrxCmd({0x5C, 0, 0x2C, 0, 0x00, h, 0x00}, sr, serr, "readSocd")) {
                const Byte ka = sr[5];
                const Byte kb = sr[6];
                if (ka != 0 && kb != 0) {
                    const auto sig = std::minmax(ka, kb);
                    if (seenSocd.insert(sig).second) {
                        SocdPair sp;
                        sp.keyA = ka;
                        sp.keyB = kb;
                        sp.kcA = readU16Le(&sr[7]);
                        sp.kcB = readU16Le(&sr[9]);
                        sp.flags = sr[11];
                        sp.mode = sr[12];
                        sp.delay = sr[13];
                        snap.socdPairs.push_back(sp);
                    }
                }
            }
        } else if (kc.keyType() == 9) {
            rsKeys.push_back(h);
        }
    }

    // 5. Read RS pairs (cmd 0x2D) for any KeyType 9 keys
    if (!rsKeys.empty()) {
        for (std::size_t off = 0; off < rsKeys.size(); off += 14) {
            const std::size_t chunk = std::min<std::size_t>(14, rsKeys.size() - off);
            std::vector<Byte> msg = {0x5C, 0, 0x2D, 0, 0x00};
            for (std::size_t i = 0; i < chunk; ++i) {
                msg.push_back(rsKeys[off + i]);
                msg.push_back(0x00);
            }
            Packet rr{};
            std::string rerr;
            if (s.txrxCmd(msg, rr, rerr, "readRs")) {
                for (std::size_t i = 0; i < chunk; ++i) {
                    const Byte k = rr[5 + i * 2];
                    const Byte p = rr[6 + i * 2];
                    if (const auto idx = findKeyByHid(k))
                        snap.keys[*idx].rsPairHid = (p == 0xFF) ? 0 : p;
                }
            }
        }
    }

    // 5b. Read macro bindings (cmd 0x21 + cmd 0x23 sel 19) for any KeyType 6 keys
    if (!macroKeys.empty()) {
        const bool v119 = parseAppVersion(snap.global.firmwareVersion) >= appV119;
        std::array<std::uint16_t, 256> vEvtCnt{};
        std::string merr;
        readKeyParamBatch(s, macroKeys, 19, vEvtCnt, merr);
        for (Byte h : macroKeys) {
            Packet mr{};
            std::string rerr;
            if (s.txrxCmd({0x5C, 0, 0x21, 0, 0x00, h, 0x00}, mr, rerr, "readMacroMeta")) {
                MacroKeyBinding b;
                b.hid = h;
                // mr[7] was the event-count high byte (always 0 for <= 84 events); App V1.1.9 turns it
                // into hdr0[31:24] header flags.
                const Byte flags = v119 ? mr[7] : Byte{0};
                const std::uint16_t hdrCnt = v119 ? mr[6] : readU16Le(&mr[6]);
                const std::uint8_t selCnt = static_cast<Byte>(vEvtCnt[h] & 0xFFu);
                b.eventCount = selCnt > 0 ? selCnt : static_cast<Byte>(std::min<std::uint16_t>(hdrCnt, maxMacroEvents));
                b.header.loopMode = static_cast<MacroLoopMode>(std::min<Byte>(mr[9], 3));
                b.header.repeatCount = readU16Le(&mr[10]);
                const std::uint32_t gap = readU32Le(&mr[12]) & 0x00FFFFFFu;
                b.header.intervalTicks = (flags & macroHdrGap125us) ? gap : gap * macroTicksPerMs;
                b.header.exclusive = (flags & macroHdrExclusive) != 0;
                snap.macroBindings.push_back(b);
            }
        }
    }

    // 6. Calibration spans (cmd 0x12 page 7/8)
    s.drain();
    readCalibrationUnlocked(s, snap.cal);

    res.snapshot = std::move(snap);
    return res;
}

std::string writeKeyActuation(const std::vector<Byte>& hids, ActMode actMode, std::uint16_t actUm,
    std::uint16_t rtPressUm, std::uint16_t rtReleaseUm, std::uint16_t topDzUm, std::uint16_t botDzUm) {
    if (hids.empty())
        return {};
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    std::array<std::uint16_t, 256> curMode{};
    std::string err;
    if (!readKeyParamBatch(s, hids, 8, curMode, err)) {
        s.close();
        return err;
    }

    actUm = std::clamp<std::uint16_t>(actUm, 100, 3400);
    rtPressUm = std::clamp<std::uint16_t>(rtPressUm, 10, 2000);
    rtReleaseUm = std::clamp<std::uint16_t>(rtReleaseUm, 10, 2000);
    topDzUm = std::clamp<std::uint16_t>(topDzUm, 0, 1000);
    botDzUm = std::clamp<std::uint16_t>(botDzUm, 0, 1000);

    std::vector<ParamEntry> entries;
    entries.reserve(hids.size() * 6);
    for (Byte h : hids) {
        const auto newMode = static_cast<std::uint16_t>(static_cast<Byte>(actMode) | (curMode[h] & 0x0Fu));
        entries.push_back({h, 8, newMode});
        entries.push_back({h, 4, actUm});
        entries.push_back({h, 20, rtPressUm});
        entries.push_back({h, 21, rtReleaseUm});
        entries.push_back({h, 22, topDzUm});
        entries.push_back({h, 23, botDzUm});
    }
    if (!writeKeyParamEntries(s, entries, err)) {
        s.close();
        return err;
    }
    return {};
}

std::string writeKeyIntent(const std::vector<Byte>& hids, bool enabled, std::uint16_t dMinUm,
    std::uint16_t vThreshMmS, std::uint16_t rtFastUm) {
    if (hids.empty())
        return {};
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    std::array<std::uint16_t, 256> curMode{};
    std::string err;
    if (!readKeyParamBatch(s, hids, 8, curMode, err)) {
        s.close();
        return err;
    }
    for (Byte h : hids) {
        const Byte kt = static_cast<Byte>(curMode[h] & 0x0Fu);
        if (kt == 1 || kt == 2)
            return std::format("Key {} is in DKS/MPT mode; clear it before enabling Intent Trigger", keyNameByHid(h));
    }

    // sel 5 also carries the V1.1.11 "RT below actuation only" flag: keep each key's flag.
    std::array<std::uint16_t, 256> curS5{};
    curS5.fill(1000);
    if (!readKeyParamBatch(s, hids, 5, curS5, err)) {
        s.close();
        return err;
    }
    const bool v1111 = parseAppVersion(readVersionUnlocked(s)) >= appV1111;

    std::uint16_t rf = 0, s6 = 2000, s7 = 3000;
    if (enabled) {
        s7 = std::clamp<std::uint16_t>(dMinUm, 50, 2000);
        s6 = static_cast<std::uint16_t>(2000 + std::clamp<std::uint16_t>(vThreshMmS, 5, 1500));
        rf = rtFastUm;
    }

    std::vector<ParamEntry> entries;
    entries.reserve(hids.size() * 3);
    for (Byte h : hids) {
        entries.push_back({h, 5, encodeSel5(v1111 && sel5HasRtBelowAct(curS5[h]), rf)});
        entries.push_back({h, 6, s6});
        entries.push_back({h, 7, s7});
    }
    if (!writeKeyParamEntries(s, entries, err)) {
        s.close();
        return err;
    }
    return {};
}

std::string writeKeyRtBelowAct(const std::vector<Byte>& hids, bool on) {
    if (hids.empty())
        return {};
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;
    // Older firmware reads sel 5 >= 1000 as rt_fast off: never send the flag there.
    if (parseAppVersion(readVersionUnlocked(s)) < appV1111)
        return "RT below actuation only needs App V1.1.11 firmware";

    std::array<std::uint16_t, 256> curMode{};
    std::array<std::uint16_t, 256> curS5{};
    curS5.fill(1000);
    std::string err;
    if (!readKeyParamBatch(s, hids, 8, curMode, err) || !readKeyParamBatch(s, hids, 5, curS5, err)) {
        s.close();
        return err;
    }
    std::vector<ParamEntry> entries;
    entries.reserve(hids.size());
    for (Byte h : hids) {
        const Byte kt = static_cast<Byte>(curMode[h] & 0x0Fu);
        if (kt == 1 || kt == 2)
            continue; // DKS/MPT keep their sel 5 travel point
        const auto v = encodeSel5(on, sel5RtFastUm(curS5[h]));
        if (v != curS5[h])
            entries.push_back({h, 5, v});
    }
    if (!entries.empty() && !writeKeyParamEntries(s, entries, err)) {
        s.close();
        return err;
    }
    return {};
}

std::string resetKeyPerformance(const std::vector<Byte>& hids) {
    if (hids.empty())
        return {};
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    std::array<std::uint16_t, 256> curMode{};
    std::string err;
    if (!readKeyParamBatch(s, hids, 8, curMode, err)) {
        s.close();
        return err;
    }

    // Resets actuation, Rapid Trigger, deadzones, and Intent Trigger on selected keys
    // without touching key mappings (sel 0..3) or action/KeyType low nibble.
    std::vector<ParamEntry> entries;
    entries.reserve(hids.size() * 9);
    for (Byte h : hids) {
        const auto keepKt = static_cast<std::uint16_t>(curMode[h] & 0x0Fu);
        entries.push_back({h, 8, keepKt}); // ActMode::Global (0x00) | existing KeyType
        entries.push_back({h, 4, 2000});   // 2.00 mm actuation
        entries.push_back({h, 20, 300});   // 0.30 mm RT press
        entries.push_back({h, 21, 300});   // 0.30 mm RT release
        entries.push_back({h, 22, 200});   // 0.20 mm top deadzone
        entries.push_back({h, 23, 200});   // 0.20 mm bottom deadzone
        if (keepKt != 1 && keepKt != 2) {  // Preserve DKS/MPT travel points in sel 5/6/7
            entries.push_back({h, 5, 1000});
            entries.push_back({h, 6, 2000});
            entries.push_back({h, 7, 3000});
        }
    }
    if (!writeKeyParamEntries(s, entries, err)) {
        s.close();
        return err;
    }
    return {};
}

std::string writeKeyMapping(const std::vector<Byte>& hids, int layer, std::uint16_t keycode) {
    if (hids.empty())
        return {};
    const Byte sel = (layer == 1) ? 1 : 0;
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    std::vector<ParamEntry> entries;
    entries.reserve(hids.size());
    for (Byte h : hids)
        entries.push_back({h, sel, keycode});
    std::string err;
    if (!writeKeyParamEntries(s, entries, err)) {
        s.close();
        return err;
    }
    return {};
}

std::string resetKeyMapping(const std::vector<Byte>& hids, int layer) {
    if (hids.empty())
        return {};
    const Byte sel = (layer == 1) ? 1 : 0;
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    std::vector<ParamEntry> entries;
    entries.reserve(hids.size());
    for (Byte h : hids)
        entries.push_back({h, sel, defaultKeycodeForLayer(h, layer)});
    std::string err;
    if (!writeKeyParamEntries(s, entries, err)) {
        s.close();
        return err;
    }
    return {};
}

std::string writeKeyMacro(Byte hid, const std::vector<MacroEvent>& events, const MacroHeader& header) {
    if (hid == 0)
        return "Select a trigger key for the macro";
    if (events.empty() || events.size() > maxMacroEvents)
        return std::format("Macro must contain 1..{} events", maxMacroEvents);

    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    // The V1.1.9 event/header flags mean something else to older firmware (cmd 0x21 p[3] is the
    // event-count high byte there), so refuse them unless the device really runs V1.1.9+.
    const bool v119 = parseAppVersion(readVersionUnlocked(s)) >= appV119;
    if (!v119) {
        if (header.needsV119())
            return "Exclusive playback and sub-millisecond loop gaps need App V1.1.9 firmware";
        for (const auto& ev : events)
            if (ev.delay.needsV119())
                return "Random and sub-millisecond waits need App V1.1.9 firmware";
    }

    // Check current KeyTypes across all configurable keys so we preserve actMode and enforce the
    // persistence limit: 8 slots (4 KB) before App V1.1.9, 16 slots (8 KB) from App V1.1.9.
    const auto allHids = allConfigurableHids();
    std::array<std::uint16_t, 256> curMode{};
    std::string err;
    if (!readKeyParamBatch(s, allHids, 8, curMode, err)) {
        s.close();
        return err;
    }
    const bool alreadyMacro = (curMode[hid] & 0x0Fu) == 6u;
    std::size_t usedSlots = 0;
    for (Byte h : allHids)
        if ((curMode[h] & 0x0Fu) == 6u)
            ++usedSlots;
    const std::size_t slotLimit = persistentMacroSlots(v119);
    if (!alreadyMacro && usedSlots >= slotLimit) {
        return std::format("All {} persistent macro slots in this profile are used — clear an existing macro key first",
            slotLimit);
    }

    // Step 1: Arm staging slot for `hid` via cmd 0x23 sel 8 = (actMode | 6).
    const auto newMode = static_cast<std::uint16_t>((curMode[hid] & 0x30u) | 6u);
    if (!writeKeyParamEntries(s, {{hid, 8, newMode}}, err)) {
        s.close();
        return err;
    }

    // Step 2: Upload events into staging buffer (0x2000C838/0x2000C8E8) via cmd 0x20 (up to 9 events/packet).
    std::vector<MacroEvent> padded = events;
    if (padded.size() < maxMacroEvents)
        padded.push_back({0x0000, false, {}}); // Clean terminator sentinel in staging buffer

    for (std::size_t off = 0; off < padded.size(); off += 9) {
        const std::size_t chunk = std::min<std::size_t>(9, padded.size() - off);
        std::vector<Byte> msg;
        msg.reserve(8 + chunk * 6);
        msg.push_back(0x5C);
        msg.push_back(0x00);
        msg.push_back(0x20);
        msg.push_back(0x00);
        msg.push_back(0x01); // Write
        msg.push_back(static_cast<Byte>(off & 0xFFu));
        msg.push_back(static_cast<Byte>((off >> 8) & 0xFFu));
        msg.push_back(static_cast<Byte>(chunk));
        for (std::size_t k = 0; k < chunk; ++k) {
            const auto& ev = padded[off + k];
            const std::uint32_t w = ev.packedWord();
            msg.push_back(static_cast<Byte>(ev.keycode & 0xFFu));
            msg.push_back(static_cast<Byte>((ev.keycode >> 8) & 0xFFu));
            msg.push_back(static_cast<Byte>(w & 0xFFu));
            msg.push_back(static_cast<Byte>((w >> 8) & 0xFFu));
            msg.push_back(static_cast<Byte>((w >> 16) & 0xFFu));
            msg.push_back(static_cast<Byte>((w >> 24) & 0xFFu));
        }
        Packet r{};
        if (!s.txrxCmd(msg, r, err, "writeMacroEvents")) {
            s.close();
            return err;
        }
    }

    // Step 3: Commit staging buffer -> slot SRAM -> flash (sub_804BE10) via cmd 0x21.
    // p[3] is the event-count high byte on stock (0 for <= 84 events) and hdr0[31:24] flags on V1.1.9.
    const auto evCount = static_cast<std::uint16_t>(events.size());
    const std::uint16_t rep = (header.loopMode == MacroLoopMode::FixedRepeat)
        ? std::max<std::uint16_t>(1, header.repeatCount)
        : 0xFFFFu;
    const std::uint32_t iv = header.gapPayload();
    const Byte flags = v119 ? header.flagsByte() : Byte{0};
    const std::vector<Byte> metaMsg = {
        0x5C, 0x00, 0x21, 0x00,
        0x01, // Write
        hid,
        static_cast<Byte>(evCount & 0xFFu),
        flags,
        static_cast<Byte>(evCount & 0xFFu),
        static_cast<Byte>(header.loopMode),
        static_cast<Byte>(rep & 0xFFu),
        static_cast<Byte>((rep >> 8) & 0xFFu),
        static_cast<Byte>(iv & 0xFFu),
        static_cast<Byte>((iv >> 8) & 0xFFu),
        static_cast<Byte>((iv >> 16) & 0xFFu),
        static_cast<Byte>((iv >> 24) & 0xFFu),
    };
    Packet mr{};
    if (!s.txrxCmd(metaMsg, mr, err, "commitMacroMeta")) {
        s.close();
        return err;
    }

    // Allow KB thread to finish committing 0x2000C834 -> 0x2000A834 -> flash before caller re-reads snapshot.
    std::this_thread::sleep_for(std::chrono::milliseconds(45));
    return {};
}

// Layer macro (App V1.1.10+): put the macro in a free persistent slot with the direct
// slot path, then map `layer` of `hid` to keycode 0xF600|slot. A key that already plays a
// layer macro on that layer keeps its slot. See docs/firmware-contract.md §3.
std::string writeLayerMacro(Byte hid, int layer, const std::vector<MacroEvent>& events, const MacroHeader& header,
    int& slotOut) {
    slotOut = -1;
    if (hid == 0)
        return "Select a key";
    if (layer < 0 || layer > 3)
        return "Unknown layer";
    if (events.empty() || events.size() > maxMacroEvents)
        return std::format("Macro must contain 1..{} events", maxMacroEvents);

    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;
    if (parseAppVersion(readVersionUnlocked(s)) < appV1110)
        return "Macros as key actions need App V1.1.10 firmware";

    std::string err;
    const Byte sel = static_cast<Byte>(layer);
    std::array<std::uint16_t, 256> cur{};
    if (!readKeyParamBatch(s, {hid}, sel, cur, err)) {
        s.close();
        return err;
    }

    auto slotQuery = [&](Byte rw, Packet& r) {
        return s.txrxCmd({0x5C, 0, 0x21, 0, rw, 0xF0, hid, 0, 0, 0, 0, 0, 0, 0, 0, 0}, r, err, "cmd 0x21 slot readback");
    };
    int slot = -1;
    if ((cur[hid] & 0xFFF0u) == 0xF600u) {
        slot = cur[hid] & 0x0F;
    } else {
        Packet r{};
        if (!slotQuery(4, r)) {
            s.close();
            return err;
        }
        const std::uint16_t used = readU16Le(&r[10]);
        for (int i = 0; i < 16 && slot < 0; ++i)
            if ((used & (1u << i)) == 0)
                slot = i;
        if (slot < 0)
            return "All 16 macro slots in this profile are used: clear a macro key or layer macro first";
    }

    // Events, 9 per packet, into the slot's SRAM (saved to flash by the header write).
    std::vector<MacroEvent> padded = events;
    if (padded.size() < maxMacroEvents)
        padded.push_back({0x0000, false, {}}); // terminator
    for (std::size_t off = 0; off < padded.size(); off += 9) {
        const std::size_t chunk = std::min<std::size_t>(9, padded.size() - off);
        std::vector<Byte> msg = {0x5C, 0, 0x20, 0, 0x01, static_cast<Byte>(off), static_cast<Byte>(0x80u | slot),
            static_cast<Byte>(chunk)};
        for (std::size_t k = 0; k < chunk; ++k) {
            const auto& ev = padded[off + k];
            const std::uint32_t w = ev.packedWord();
            msg.push_back(static_cast<Byte>(ev.keycode & 0xFFu));
            msg.push_back(static_cast<Byte>((ev.keycode >> 8) & 0xFFu));
            for (int b = 0; b < 4; ++b)
                msg.push_back(static_cast<Byte>((w >> (8 * b)) & 0xFFu));
        }
        Packet r{};
        if (!s.txrxCmd(msg, r, err, "cmd 0x20 slot events")) {
            s.close();
            return err;
        }
    }

    // Header: hdr0 = (flags<<24)|(count<<16)|rep, hdr1 = (loop_mode<<24)|gap; rw 1 saves to flash.
    const auto evCount = static_cast<Byte>(events.size());
    const std::uint16_t rep = (header.loopMode == MacroLoopMode::FixedRepeat)
        ? std::max<std::uint16_t>(1, header.repeatCount)
        : 0xFFFFu;
    const std::uint32_t gap = header.gapPayload() & 0xFFFFFFu;
    Packet hr{};
    if (!s.txrxCmd({0x5C, 0, 0x21, 0, 0x01, static_cast<Byte>(0xF0u | slot), evCount, header.flagsByte(), evCount,
                       static_cast<Byte>(header.loopMode), static_cast<Byte>(rep & 0xFFu),
                       static_cast<Byte>(rep >> 8), static_cast<Byte>(gap & 0xFFu),
                       static_cast<Byte>((gap >> 8) & 0xFFu), static_cast<Byte>((gap >> 16) & 0xFFu)},
            hr, err, "cmd 0x21 slot header")) {
        s.close();
        return err;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(45)); // 8 KB flash save

    if (!writeKeyParamEntries(s, {{hid, sel, static_cast<std::uint16_t>(0xF600u | slot)}}, err)) {
        s.close();
        return err;
    }

    // Read back: the key's layer_mask must now reference the slot.
    Packet vr{};
    if (!slotQuery(3, vr)) {
        s.close();
        return err;
    }
    if ((readU16Le(&vr[12]) & (1u << slot)) == 0)
        return std::format("Macro written to slot {}, but the key does not reference it on read-back", slot);
    slotOut = slot;
    return {};
}

std::string writeSocdPair(const SocdPair& pair) {
    if (pair.keyA == 0 || pair.keyB == 0 || pair.keyA == pair.keyB)
        return "Choose two distinct keys for SOCD";
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    Packet r{};
    std::string err;
    const std::vector<Byte> msg = {
        0x5C, 0, 0x2C, 0,
        0x01, pair.keyA, pair.keyB,
        static_cast<Byte>(pair.kcA & 0xFFu), static_cast<Byte>((pair.kcA >> 8) & 0xFFu),
        static_cast<Byte>(pair.kcB & 0xFFu), static_cast<Byte>((pair.kcB >> 8) & 0xFFu),
        pair.flags, pair.mode, pair.delay,
    };
    if (!s.txrxCmd(msg, r, err, "writeSocd")) {
        s.close();
        return err;
    }
    return {};
}

std::string writeRsPair(Byte hidA, Byte hidB) {
    if (hidA == 0 || hidB == 0 || hidA == hidB)
        return "Choose two different keys for Deepest Key";
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    Packet r{};
    std::string err;
    if (!s.txrxCmd({0x5C, 0, 0x2D, 0, 0x01, hidA, hidB, hidB, hidA}, r, err, "writeRs")) {
        s.close();
        return err;
    }
    return {};
}

std::string clearSpecialMode(const std::vector<Byte>& hids) {
    if (hids.empty())
        return {};
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    std::array<std::uint16_t, 256> curMode{};
    std::string err;
    if (!readKeyParamBatch(s, hids, 8, curMode, err)) {
        s.close();
        return err;
    }
    std::vector<ParamEntry> entries;
    entries.reserve(hids.size());
    for (Byte h : hids)
        entries.push_back({h, 8, static_cast<std::uint16_t>(curMode[h] & 0x30u)});
    if (!writeKeyParamEntries(s, entries, err)) {
        s.close();
        return err;
    }
    return {};
}

std::string writePollingRate(int rateIdx) {
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;
    return writeRateUnlocked(s, std::clamp(rateIdx, 0, 6));
}

std::string writeProfileIndex(int profileIdx) {
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;
    return selectSlotUnlocked(s, std::clamp(profileIdx, 0, 3));
}

std::string pollActiveSlot(int& slot) {
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    auto err = ensureOpen(s);
    if (!err.empty())
        return err;
    quietPackets = !logTelemetryPackets();
    readSlotUnlocked(s, slot, err);
    quietPackets = false;
    return err;
}

std::string writePerformanceFlags(bool superResponsive, bool rawAdc) {
    hid::Transaction t;
    if (auto err = t.open(); !err.empty())
        return err;
    std::string err;
    Packet b{};
    if (t.readGlobalBlock(b, err)) {
        b[41] = static_cast<Byte>(superResponsive ? b[41] | 0x10u : b[41] & ~0x10u);
        // Bit 5 is the App V1.1.9 raw ADC toggle; on older firmware leave whatever is there untouched.
        if (parseAppVersion(t.version()) >= appV119)
            b[41] = static_cast<Byte>(rawAdc ? b[41] | 0x20u : b[41] & ~0x20u);
        t.writeGlobalBlock(b, err);
    }
    if (!err.empty())
        t.close();
    return err;
}

std::string setCalibrationMode(bool enable) {
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;
    Packet r{};
    std::string err;
    const Byte sub = enable ? 0x0Cu : 0x0Du;
    if (!s.txrxCmd({0x5C, 0, 0x00, 0, sub, 0xFF, 0xFF}, r, err, enable ? "startCal" : "endCal")) {
        s.close();
        return err;
    }
    return {};
}

std::string readTelemetryFrame(TelemetryFrame& out, bool includeCal) {
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;

    std::array<Byte, 192> d1{}, d2{}, p3{};
    if (!s.readTelemetryPageRetry(2, 1, d1) || !s.readTelemetryPageRetry(2, 2, d2) || !s.readTelemetryPageRetry(3, 1, p3)) {
        s.close();
        return "Telemetry read failed";
    }
    for (std::size_t i = 0; i < keyCount; ++i) {
        const auto& k = keymap[i];
        const std::size_t subIdx = static_cast<std::size_t>((k.row % 3) * 21 + k.col);
        const auto& dBuf = (k.row < 3) ? d1 : d2;
        out.depthUm[i] = readU16Le(&dBuf[6 + subIdx * 2]);
        out.pressState[i] = p3[6 + static_cast<std::size_t>(k.row * 21 + k.col)];
    }
    if (includeCal) {
        out.hasCal = readCalibrationUnlocked(s, out.cal);
    }
    ++out.seq;
    return {};
}

std::string readTriggerReport(TriggerReport& out) {
    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty())
        return err;
    Packet r{};
    std::string err;
    if (!s.txrxCmd({0x5C, 0, 0x1E, 0, 0x01, 0x00}, r, err, "cmd 0x1E trigger report"))
        return err;
    // [5C, len, 9E, chk, status, op, seq u16, now_ms u16, count, count x 8 B entries]
    const std::size_t count = r[10];
    if (r[5] != 0x01 || count > 6 || r[1] < 7 + 8 * count)
        return "cmd 0x1E trigger report: malformed reply";
    out.seq = readU16Le(&r[6]);
    out.nowMs = readU16Le(&r[8]);
    out.entries.clear();
    for (std::size_t i = 0; i < count; ++i) {
        const Byte* e = &r[11 + i * 8];
        TriggerEntry t;
        t.row = static_cast<Byte>(e[0] >> 5);
        t.col = static_cast<Byte>(e[0] & 0x1Fu);
        t.reason = e[1];
        t.rawUm = readU16Le(&e[2]);
        t.vMmS = readU16Le(&e[4]);
        t.tMs = readU16Le(&e[6]);
        out.entries.push_back(t);
    }
    return {};
}

std::string encodeSetupText(const DeviceSnapshot& snap) {
    std::string out = "MG75V1\n";
    out += std::format("GLOBAL rate={} profile={} sr={} raw={} led={} mode={} bri={} spd={} dir={} rgb={},{},{}\n",
        snap.global.pollingRateIdx, snap.global.profileIndex, snap.global.superResponsive ? 1 : 0,
        snap.global.rawAdc ? 1 : 0,
        snap.global.ledOn ? 1 : 0, snap.global.ledMode, snap.global.ledBrightness, snap.global.ledSpeed,
        snap.global.ledDirection ? 1 : 0, (snap.global.ledColor >> 16) & 0xFF, (snap.global.ledColor >> 8) & 0xFF,
        snap.global.ledColor & 0xFF);
    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable)
            continue;
        const auto& k = snap.keys[i];
        const bool isDefault = (k.mode == 0 && k.actUm == 2000 && k.sel5 == 1000 && k.sel6 == 2000 && k.sel7 == 3000 &&
                                k.rtPressUm == 300 && k.rtReleaseUm == 300 && k.topDzUm == 200 && k.botDzUm == 200);
        if (isDefault)
            continue;
        out += std::format("KEY {:02X} {:02X} {} {} {} {} {} {} {} {}\n", keymap[i].hid, k.mode, k.actUm, k.rtPressUm,
            k.rtReleaseUm, k.topDzUm, k.botDzUm, k.sel5, k.sel6, k.sel7);
    }
    for (const auto& sp : snap.socdPairs) {
        out += std::format("SOCD {:02X} {:02X} {} {} {:02X} {:04X} {:04X}\n", sp.keyA, sp.keyB, sp.mode, sp.delay,
            sp.flags, sp.kcA, sp.kcB);
    }
    std::set<std::pair<Byte, Byte>> seenRs;
    for (std::size_t i = 0; i < keyCount; ++i) {
        if (snap.keys[i].keyType() == 9 && snap.keys[i].rsPairHid != 0) {
            const auto sig = std::minmax(keymap[i].hid, snap.keys[i].rsPairHid);
            if (seenRs.insert(sig).second)
                out += std::format("RS {:02X} {:02X}\n", sig.first, sig.second);
        }
    }
    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable)
            continue;
        const auto& k = snap.keys[i];
        const auto h = keymap[i].hid;
        if (k.mapStd != static_cast<std::uint16_t>(h) || k.mapFn != defaultFnKeycode(h))
            out += std::format("MAP {:02X} {:04X} {:04X}\n", h, k.mapStd, k.mapFn);
    }
    return out;
}

std::string applySetupText(const std::string& text) {
    std::istringstream in(text);
    std::string header;
    if (!std::getline(in, header))
        return "Empty setup text";
    while (!header.empty() && (header.back() == '\r' || header.back() == ' '))
        header.pop_back();
    if (header != "MG75V1")
        return "Unsupported setup format (expected MG75V1)";

    bool v1111 = false;
    {
        std::scoped_lock lock(deviceMutex());
        auto& s = sharedSession();
        if (auto err = ensureOpen(s); !err.empty())
            return err;
        v1111 = parseAppVersion(readVersionUnlocked(s)) >= appV1111;
    }

    std::vector<ParamEntry> entries;
    std::vector<SocdPair> socds;
    std::vector<std::pair<Byte, Byte>> rss;

    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        if (kind == "KEY") {
            unsigned hid = 0, mode = 0, act = 0, rtp = 0, rtr = 0, tdz = 0, bdz = 0, s5 = 1000, s6 = 2000, s7 = 3000;
            ls >> std::hex >> hid >> mode >> std::dec >> act >> rtp >> rtr >> tdz >> bdz >> s5 >> s6 >> s7;
            if (!ls.fail() && hid > 0 && hid < 0xFF) {
                const Byte h = static_cast<Byte>(hid);
                entries.push_back({h, 8, static_cast<std::uint16_t>(mode & 0x3Fu)});
                entries.push_back({h, 4, static_cast<std::uint16_t>(act)});
                entries.push_back({h, 20, static_cast<std::uint16_t>(rtp)});
                entries.push_back({h, 21, static_cast<std::uint16_t>(rtr)});
                entries.push_back({h, 22, static_cast<std::uint16_t>(tdz)});
                entries.push_back({h, 23, static_cast<std::uint16_t>(bdz)});
                const unsigned kt = mode & 0x0Fu;
                if (!v1111 && kt != 1 && kt != 2 && sel5HasRtBelowAct(static_cast<std::uint16_t>(s5)))
                    s5 -= sel5RtBelowActFlag; // older firmware has no flag (contract §3, App V1.1.11)
                entries.push_back({h, 5, static_cast<std::uint16_t>(s5)});
                entries.push_back({h, 6, static_cast<std::uint16_t>(s6)});
                entries.push_back({h, 7, static_cast<std::uint16_t>(s7)});
            }
        } else if (kind == "SOCD") {
            unsigned ka = 0, kb = 0, mode = 0, delay = 0, flags = 0, kca = 0, kcb = 0;
            ls >> std::hex >> ka >> kb >> std::dec >> mode >> delay >> std::hex >> flags >> kca >> kcb;
            if (!ls.fail()) {
                SocdPair sp;
                sp.keyA = static_cast<Byte>(ka);
                sp.keyB = static_cast<Byte>(kb);
                sp.mode = static_cast<Byte>(mode);
                sp.delay = static_cast<Byte>(delay);
                sp.flags = static_cast<Byte>(flags);
                sp.kcA = static_cast<std::uint16_t>(kca);
                sp.kcB = static_cast<std::uint16_t>(kcb);
                socds.push_back(sp);
            }
        } else if (kind == "RS") {
            unsigned ka = 0, kb = 0;
            ls >> std::hex >> ka >> kb;
            if (!ls.fail())
                rss.push_back({static_cast<Byte>(ka), static_cast<Byte>(kb)});
        } else if (kind == "MAP") {
            unsigned hid = 0, m0 = 0, m1 = 1;
            ls >> std::hex >> hid >> m0 >> m1;
            if (!ls.fail() && hid > 0 && hid < 0xFF) {
                const Byte h = static_cast<Byte>(hid);
                entries.push_back({h, 0, static_cast<std::uint16_t>(m0)});
                entries.push_back({h, 1, static_cast<std::uint16_t>(m1)});
            }
        }
    }

    {
        std::scoped_lock lock(deviceMutex());
        auto& s = sharedSession();
        if (auto err = ensureOpen(s); !err.empty())
            return err;
        std::string err;
        if (!writeKeyParamEntries(s, entries, err)) {
            s.close();
            return err;
        }
    }
    for (const auto& sp : socds)
        if (auto err = writeSocdPair(sp); !err.empty())
            return err;
    for (const auto& [a, b] : rss)
        if (auto err = writeRsPair(a, b); !err.empty())
            return err;
    return {};
}

void setPacketLogNotifier(void (*fn)(void* ctx), void* ctx) {
    std::scoped_lock lock(logMutex());
    auto& s = logStore();
    s.notifier = fn;
    s.notifierCtx = ctx;
}

void setLogTelemetryPackets(bool enable) {
    logStore().includeTelemetry.store(enable, std::memory_order_relaxed);
}

bool logTelemetryPackets() {
    return logStore().includeTelemetry.load(std::memory_order_relaxed);
}

std::vector<PacketLogEntry> recentPacketLogs() {
    std::scoped_lock lock(logMutex());
    const auto& d = logStore().entries;
    return {d.begin(), d.end()};
}

void clearPacketLogs() {
    void (*cb)(void*) = nullptr;
    void* cbCtx = nullptr;
    {
        std::scoped_lock lock(logMutex());
        auto& s = logStore();
        s.entries.clear();
        cb = s.notifier;
        cbCtx = s.notifierCtx;
    }
    if (cb)
        cb(cbCtx);
}

std::string formatPacketHex(const std::array<std::uint8_t, 64>& raw, std::size_t maxBytes) {
    std::size_t n = raw.size();
    if (raw[0] == 0x5C && raw[1] > 0 && static_cast<std::size_t>(raw[1]) + 4 <= 64)
        n = static_cast<std::size_t>(raw[1]) + 4;
    n = std::min(n, maxBytes);
    std::string out;
    out.reserve(n * 3);
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0)
            out += ' ';
        out += std::format("{:02x}", raw[i]);
    }
    return out;
}

RawCommandResult sendRawVendorCommand(const std::vector<std::uint8_t>& bytes) {
    RawCommandResult res;
    if (bytes.empty()) {
        res.error = "Enter hex bytes (e.g. '5c 00 01 00 00' or '01 00')";
        return res;
    }

    std::vector<Byte> msg;
    if (bytes[0] == 0x5C && bytes.size() >= 4) {
        msg = bytes;
    } else {
        // Convenience shorthand: [cmd, payload...] -> [0x5C, 0, cmd, 0, payload...]
        msg.reserve(bytes.size() + 3);
        msg.push_back(0x5C);
        msg.push_back(0x00);
        msg.push_back(bytes[0]);
        msg.push_back(0x00);
        for (std::size_t i = 1; i < bytes.size(); ++i)
            msg.push_back(bytes[i]);
        if (msg.size() == 4)
            msg.push_back(0x00);
    }

    if (msg.size() > 64) {
        res.error = "Packet exceeds 64 bytes";
        return res;
    }

    // Hardware safety guard: NEVER allow DFU/bootloader/flash opcodes or factory reset!
    const Byte cmd = msg[2];
    if (cmd >= 0x0A && cmd <= 0x0E) {
        res.error = std::format("Blocked unsafe bootloader/flash opcode cmd 0x{:02X}", cmd);
        return res;
    }
    if (cmd == 0x00 && msg.size() >= 5 && msg[4] == 0x11) {
        res.error = "Blocked unsafe factory reset (cmd 0x00 sub 0x11)";
        return res;
    }

    const Packet pkt = HidSession::frame(msg);
    res.tx = pkt;

    std::scoped_lock lock(deviceMutex());
    auto& s = sharedSession();
    if (auto err = ensureOpen(s); !err.empty()) {
        res.error = err;
        return res;
    }
    Packet reply{};
    if (!s.txrx(pkt, reply)) {
        res.error = std::format("cmd 0x{:02X}: no reply from keyboard", cmd);
        return res;
    }
    res.rx = reply;
    res.ok = (reply[4] == 0);
    if (!res.ok)
        res.error = std::format("cmd 0x{:02X}: device status 0x{:02X}", cmd, reply[4]);
    return res;
}

} // namespace mg75
