#include "usb_info.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <format>

namespace mg75 {
namespace {

constexpr GUID kGuidDevInterfaceUsbHub = {
    0xf18a0e88, 0xc30c, 0x11d0, {0x88, 0x15, 0x00, 0xa0, 0xc9, 0x06, 0xbe, 0xd8}};

constexpr DWORD kIoctlGetNodeConnInfoEx = 0x00220448u;
constexpr DWORD kIoctlGetNodeConnInfoExV2 = 0x0022045Cu;
constexpr DWORD kIoctlGetDescFromNodeConn = 0x00220410u;

std::string wideToUtf8(const wchar_t* ws) {
    if (!ws || !*ws)
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1)
        return {};
    std::string out(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), n, nullptr, nullptr);
    return out;
}

bool containsCaseInsensitive(const std::wstring& hay, const wchar_t* needle) {
    const std::size_t nlen = std::wcslen(needle);
    if (nlen == 0 || hay.size() < nlen)
        return false;
    for (std::size_t i = 0; i + nlen <= hay.size(); ++i) {
        bool ok = true;
        for (std::size_t j = 0; j < nlen; ++j) {
            if (std::towupper(hay[i + j]) != std::towupper(needle[j])) {
                ok = false;
                break;
            }
        }
        if (ok)
            return true;
    }
    return false;
}

int parsePortNumber(const std::wstring& loc) {
    const auto pos = loc.find(L"Port_#");
    if (pos == std::wstring::npos)
        return 0;
    const wchar_t* p = loc.c_str() + pos + 6;
    int val = 0;
    while (*p >= L'0' && *p <= L'9') {
        val = val * 10 + (*p - L'0');
        ++p;
    }
    return val;
}

bool runIoctl(HANDLE h, DWORD code, const void* inBuf, DWORD inLen, std::vector<std::uint8_t>& outBuf) {
    DWORD got = 0;
    if (!DeviceIoControl(h, code, const_cast<void*>(inBuf), inLen, outBuf.data(),
            static_cast<DWORD>(outBuf.size()), &got, nullptr)) {
        return false;
    }
    outBuf.resize(got);
    return true;
}

std::uint16_t readU16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t readU32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

} // namespace

UsbLinkInfo queryUsbLinkInfo() {
    UsbLinkInfo info;

    // Enumerate present USB devices to find USB\VID_1CA5&PID_0807\*
    ULONG listLen = 0;
    if (CM_Get_Device_ID_List_SizeW(&listLen, L"USB", CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT) !=
            CR_SUCCESS ||
        listLen == 0) {
        info.error = "Could not enumerate present USB devices";
        return info;
    }
    std::vector<wchar_t> idList(listLen, L'\0');
    if (CM_Get_Device_ID_ListW(L"USB", idList.data(), listLen,
            CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS) {
        info.error = "CM_Get_Device_ID_ListW failed";
        return info;
    }

    DEVINST targetDev = 0;
    for (const wchar_t* cur = idList.data(); *cur != L'\0'; cur += std::wcslen(cur) + 1) {
        std::wstring id(cur);
        // Match the composite parent device (not an &MI_xx child interface)
        if (containsCaseInsensitive(id, L"VID_1CA5&PID_0807") && !containsCaseInsensitive(id, L"&MI_")) {
            if (CM_Locate_DevNodeW(&targetDev, const_cast<wchar_t*>(cur), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
                break;
        }
    }
    if (targetDev == 0) {
        info.error = "IROK MG75 PRO (VID 1CA5 PID 0807) USB device not found";
        return info;
    }

    // Read parent hub DEVINST & location info ("Port_#0004.Hub_#0003")
    DEVINST parentDev = 0;
    if (CM_Get_Parent(&parentDev, targetDev, 0) != CR_SUCCESS) {
        info.error = "Could not locate parent USB hub";
        return info;
    }

    wchar_t parentId[MAX_DEVICE_ID_LEN]{};
    if (CM_Get_Device_IDW(parentDev, parentId, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) {
        info.error = "Could not read parent hub ID";
        return info;
    }
    info.hubInstanceId = wideToUtf8(parentId);

    DEVPROPTYPE propType = 0;
    ULONG locBytes = 0;
    CM_Get_DevNode_PropertyW(targetDev, &DEVPKEY_Device_LocationInfo, &propType, nullptr, &locBytes, 0);
    if (locBytes > 0) {
        std::vector<wchar_t> locBuf(locBytes / sizeof(wchar_t) + 1, L'\0');
        if (CM_Get_DevNode_PropertyW(targetDev, &DEVPKEY_Device_LocationInfo, &propType,
                reinterpret_cast<PBYTE>(locBuf.data()), &locBytes, 0) == CR_SUCCESS) {
            info.portNumber = parsePortNumber(locBuf.data());
        }
    }
    if (info.portNumber <= 0) {
        info.error = "Could not determine USB hub port number";
        return info;
    }

    // Resolve hub device interface path
    ULONG ifaceLen = 0;
    GUID hubGuid = kGuidDevInterfaceUsbHub;
    if (CM_Get_Device_Interface_List_SizeW(&ifaceLen, &hubGuid, parentId, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) !=
            CR_SUCCESS ||
        ifaceLen == 0) {
        info.error = "Could not resolve parent USB hub interface path";
        return info;
    }
    std::vector<wchar_t> ifacePath(ifaceLen, L'\0');
    if (CM_Get_Device_Interface_ListW(&hubGuid, parentId, ifacePath.data(), ifaceLen,
            CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
        info.error = "CM_Get_Device_Interface_ListW failed";
        return info;
    }

    HANDLE h = CreateFileW(ifacePath.data(), GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        info.error = std::format("Could not open USB hub handle (Win32 error {})", GetLastError());
        return info;
    }

    const std::uint32_t port = static_cast<std::uint32_t>(info.portNumber);

    // 1. IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX
    {
        std::vector<std::uint8_t> req(4 + 18 + 64, 0);
        std::memcpy(req.data(), &port, 4);
        std::vector<std::uint8_t> resp(req.size(), 0);
        if (runIoctl(h, kIoctlGetNodeConnInfoEx, req.data(), static_cast<DWORD>(req.size()), resp) &&
            resp.size() >= 24) {
            const std::uint8_t* dd = resp.data() + 4;
            info.bcdUsb = readU16(dd + 2);
            info.maxPacketSize0 = dd[7];
            info.vid = readU16(dd + 8);
            info.pid = readU16(dd + 10);
            info.bcdDevice = readU16(dd + 12);
            info.speedCode = resp[23];
            switch (info.speedCode) {
            case 0: info.speedName = "Low-Speed (1.5 Mbps)"; break;
            case 1: info.speedName = "Full-Speed (12 Mbps)"; break;
            case 2: info.speedName = "High-Speed (480 Mbps)"; break;
            case 3: info.speedName = "SuperSpeed (5+ Gbps)"; break;
            default: info.speedName = std::format("Unknown ({})", info.speedCode); break;
            }
        } else {
            info.error = "IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX failed";
        }
    }

    // 2. IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX_V2
    {
        std::array<std::uint32_t, 4> req{port, 16u, 0x07u, 0u};
        std::vector<std::uint8_t> resp(16, 0);
        if (runIoctl(h, kIoctlGetNodeConnInfoExV2, req.data(), sizeof(req), resp) && resp.size() >= 16) {
            info.supportedProtocols = readU32(resp.data() + 8);
            info.v2Flags = readU32(resp.data() + 12);
        }
    }

    // 3. Configuration descriptor (interfaces & endpoints)
    {
        std::vector<std::uint8_t> req(12 + 1024, 0);
        std::memcpy(req.data(), &port, 4);
        req[4] = 0x80; // bmRequestType
        req[5] = 0x06; // GET_DESCRIPTOR
        req[6] = 0x00;
        req[7] = 0x02; // CONFIGURATION
        req[10] = 0x00;
        req[11] = 0x04; // wLength = 1024
        std::vector<std::uint8_t> resp(req.size(), 0);
        if (runIoctl(h, kIoctlGetDescFromNodeConn, req.data(), static_cast<DWORD>(req.size()), resp) &&
            resp.size() >= 16) {
            const std::uint8_t* cfg = resp.data() + 12;
            const std::size_t avail = resp.size() - 12;
            const std::size_t tot = std::min<std::size_t>(avail, readU16(cfg + 2));
            std::uint8_t curIface = 0;
            std::uint8_t curClass = 0;
            for (std::size_t i = 0; i + 2 <= tot;) {
                const std::uint8_t len = cfg[i];
                const std::uint8_t type = cfg[i + 1];
                if (len == 0 || i + len > tot)
                    break;
                if (type == 4 && len >= 6) {
                    curIface = cfg[i + 2];
                    curClass = cfg[i + 5];
                } else if (type == 5 && len >= 7) {
                    UsbEndpointInfo ep;
                    ep.iface = curIface;
                    ep.ifaceClass = curClass;
                    ep.address = cfg[i + 2];
                    ep.attributes = cfg[i + 3];
                    ep.maxPacketSize = readU16(cfg + i + 4);
                    ep.interval = cfg[i + 6];
                    info.endpoints.push_back(ep);
                }
                i += len;
            }
        }
    }

    // 4. Device qualifier descriptor (HS capability check)
    {
        std::vector<std::uint8_t> req(12 + 10, 0);
        std::memcpy(req.data(), &port, 4);
        req[4] = 0x80;
        req[5] = 0x06;
        req[7] = 0x06; // DEVICE_QUALIFIER
        req[10] = 10;
        std::vector<std::uint8_t> resp(req.size(), 0);
        if (runIoctl(h, kIoctlGetDescFromNodeConn, req.data(), static_cast<DWORD>(req.size()), resp) &&
            resp.size() >= 22) {
            info.hasDeviceQualifier = (resp[13] == 0x06);
        }
    }

    CloseHandle(h);
    return info;
}

} // namespace mg75
