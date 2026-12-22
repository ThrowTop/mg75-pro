#pragma once

// Internal to the mg75 library: one exclusive conversation with the keyboard. Holding a
// Transaction keeps telemetry and every other write out until it ends, which a multi-step
// job (switch slot, write, wait, read back) needs.

#include "mg75.h"

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace mg75::hid {

using Byte = std::uint8_t;
using Packet = std::array<Byte, 64>;

struct ParamEntry {
    Byte hid;
    Byte sel;
    std::uint16_t val;
};

class Transaction {
public:
    Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    std::string open();
    void close();
    std::string version(); // "App V1.1.12", or "" on failure

    // `msg` is [0x5C, 0, cmd, 0, payload...]; the length and checksum are filled in.
    bool cmd(const std::vector<Byte>& msg, Packet& reply, std::string& err, const char* label);
    // For commands the firmware never answers. True once the packet is handed to the keyboard.
    bool send(const std::vector<Byte>& msg);
    bool readParams(const std::vector<Byte>& hids, Byte sel, std::array<std::uint16_t, 256>& out, std::string& err);
    bool writeParams(const std::vector<ParamEntry>& entries, std::string& err);
    bool readGlobalBlock(Packet& out, std::string& err);              // cmd 0x18
    bool writeGlobalBlock(const Packet& block, std::string& err);     // bytes 5..46 of `block`
    bool readRate(int& rateIdx, std::string& err);
    std::string writeRate(int rateIdx); // USB re-enumerates; returns once the keyboard answers again

    std::string activeSlot(int& slot);
    // Waits for the firmware's deferred save, switches, and returns once the keyboard reports `slot`.
    std::string selectSlot(int slot);

private:
    std::unique_lock<std::mutex> lock_;
};

// cmd 0x2A: replaces the active slot's per-key colours and saves them. Nothing confirms it.
bool writeKeyColors(Transaction& t, const KeyColors& colors, std::string& err);

} // namespace mg75::hid
