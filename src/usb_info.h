#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mg75 {

struct UsbEndpointInfo {
    std::uint8_t iface = 0;
    std::uint8_t ifaceClass = 0;
    std::uint8_t address = 0;
    std::uint8_t attributes = 0;
    std::uint16_t maxPacketSize = 0;
    std::uint8_t interval = 0;

    bool operator==(const UsbEndpointInfo&) const = default;
};

struct UsbLinkInfo {
    std::string error;
    std::string hubInstanceId;
    int portNumber = 0;
    std::uint16_t bcdUsb = 0;
    std::uint8_t maxPacketSize0 = 0;
    std::uint16_t vid = 0;
    std::uint16_t pid = 0;
    std::uint16_t bcdDevice = 0;
    int speedCode = -1; // 0=Low, 1=Full, 2=High, 3=Super
    std::string speedName;
    std::uint32_t supportedProtocols = 0;
    std::uint32_t v2Flags = 0;
    bool hasDeviceQualifier = false;
    std::vector<UsbEndpointInfo> endpoints;

    bool operator==(const UsbLinkInfo&) const = default;
};

// Strictly READ-ONLY: queries the parent USB hub via IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX
// (+ V2 + configuration/qualifier descriptors) for VID 0x1CA5 / PID 0x0807 without touching HID.
UsbLinkInfo queryUsbLinkInfo();

} // namespace mg75
