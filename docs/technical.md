# Technical notes

How the MG75 PRO works inside, and what the custom firmware changes. To install it, see the
[README](../README.md).

These notes come from disassembly, a bootloader dump, USB captures and tests on one keyboard. Where something was
only read from code and not tried on hardware, it says so.

## Hardware

| Part | Detail |
| --- | --- |
| MCU | ARM Cortex-M4F r0p1 at 240 MHz, 512 KB flash in 8 KB pages |
| Identification | Nationstech N32H48x class, from `DBGMCU_IDCODE 0xA5184811` and the peripheral layout. The marking on the chip is sanded off, so the exact part number is not confirmed |
| USB | 2.0 High-Speed with the PHY on the chip, up to 8000 Hz (125 µs) |
| Sensing | Two 12-bit ADCs with DMA, 8 multiplexer phases, 88 channels for 81 keys |
| Resolution | About 1,200 ADC counts over 3.5 mm. Resting noise is about 11 µm with the stock 4-frame average |
| Firmware base | RT-Thread |
| Debug header | `JP1`: TX, DIO, CLK, BOOT, GND, VDD |

Flash read protection (RDP level 1) is on. **Do not unlock it over SWD:** that erases the whole chip, including the
bootloader and data unique to your keyboard.

## Flash layout

| Address | Use |
| --- | --- |
| `0x08000000`–`0x08009FFF` | Bootloader, `Boot v1.0.0` (40 KB) |
| `0x0800A000`–`0x08039FFF` | Four onboard profiles, 48 KB each |
| `0x0803C000` | Calibration |
| `0x08040000`–`0x0804005B` | Firmware header: board ID, length, CRC32 |
| `0x08040100`–`0x08040FFF` | Unused in stock, holds custom code |
| `0x08041000`–`0x0805FD97` | Stock firmware |
| `0x0805FD98`–`0x0807FDFF` | Unused in stock (about 128 KB), holds the rest of the custom code |

## Bootloader

The bootloader was dumped from a running keyboard and audited in IDA.

**How it updates**

1. It keeps the first 256 bytes, which contain the header, in RAM.
2. It erases and writes the rest page by page, inside the firmware area only.
3. It checks a CRC-16 over the image and writes the header last, only if that matches.

At power-on it checks the board ID and a CRC32 before it starts the firmware. If either is wrong, it stays in update
mode and shows up as `JC_GK6980G IAP`. An interrupted flash therefore leaves no valid header, and the keyboard waits
for a new image. This comes from the disassembly and emulation. I have not pulled the cable mid-flash to try it.

**Limits**

- There is no signature check, only checksums. That is what makes custom firmware possible.
- It never reads a key or pin at startup, so no key combination forces update mode.
- An image with a valid CRC that hangs before USB starts cannot be replaced over USB.
- Recovering from that over SWD would mean erasing the chip and writing back a bootloader and firmware. The dump
  contains data tied to one keyboard's chip ID, so it may not work as is on another. This is untested.

## Custom firmware

`MG75_PRO_custom_v1.1.12.bin` is IROK's `App V1.1.0` with patches.

| | |
| --- | --- |
| Reports as | `App V1.1.12` |
| Size | 136,920 bytes |
| SHA-256 | `2ccb2aec8b8d8767fb4e4a543fb1ffd73dd7ea7dee4d01088ea4cfeac8d9873f` |
| Updater CRC-16 | `0xC0BD`, printed as `crc is: 0xc0 0xbd` |
| Header CRC32 | `0x1EA2D552` |

**Added, and controlled from the app**

- **Intent Trigger:** measures press speed from raw sensor data. A press fires early only if it is fast enough within
  a short zone below the chosen depth, confirmed by two checks spaced in time. Slower presses use the normal
  actuation point.
- **Depth-priority SOCD:** the deeper key wins, with hysteresis. Overlap is set in 0.125 ms steps, up to 31.875 ms,
  and can be random within a range.
- **Super-Responsive mode:** replaces the stock two-stage 1/8 filter with a single 1/2 filter, skips an extra
  averaging step in Rapid Trigger, and freezes moving RGB effects.
- **1-frame raw ADC:** skips the 4-frame average. Saves about 0.14–0.27 ms and raises resting noise to about 22 µm.
- **RT below actuation only:** blocks plain Rapid Trigger re-presses above the actuation point, per key.
- **Macro engine:** all 16 slots are saved (stock saves 8). Four macros can run at once, with 0.125 ms timing, random
  waits, and macros on any layer.
- **Trigger report:** the keyboard can say why a key fired, at what depth and speed. The Lab tab shows this.

**Changed for everyone**

- Held keys keep their place in the USB report, which removes duplicate reports.
- The hidden 0.10 mm Rapid Trigger penalty after fast bottom-outs is gone.
- Entering update mode no longer erases profiles and calibration. Stock does that on every flash, which is why the
  first flash from stock still loses them.

## Checks before flashing

[`verify_fw.py`](../firmware/tools/verify_fw.py) never touches the keyboard. It runs parts of the image in Unicorn, an
ARM CPU emulator, and stops at the first problem.

| Gate | Checks |
| --- | --- |
| 1 | Size, header, CRC32, and the CRC-16 the updater should print |
| 2 | The real bootloader accepts and starts the image, and rejects it with one bit flipped |
| 3 | Every changed byte is in an allowed patch site. None are in the startup or USB code |
| 4 | The custom code has no floating-point, breakpoint or wait instructions |
| 5 | The firmware answers a version request, and update mode can be entered without erasing settings |
| 6 | The key scan and report code survives empty, garbage and extreme settings without hanging |

Gate 2 needs a bootloader dump. Mine is not published, because it is IROK's code and holds data from my keyboard. The
gate is skipped without it, and gate 1 checks the same header fields and CRC32.

If you add a patch site, add it to `build_patch.py` and to the allowed list in `verify_fw.py`. Never patch the startup
code, the USB code or command `0x0A`, which enters update mode. If those break, you cannot flash again over USB.

The released V1.1.12 image passes all six gates, plus 51 emulator tests of the features themselves.

## USB protocol

Settings use 64-byte HID reports on vendor usage page `0xFFA0` (interface 2):

```text
5C  len  cmd  chk  payload...

len = unpadded length - 4
chk = (53 + byte0 + byte1 + byte2 + last unpadded byte) & 0xFF
```

A reply carries `cmd | 0x80` in byte 2 and `0` in byte 4 on success.

| Command | Use |
| --- | --- |
| `0x00` | Calibration, polling rate, active profile. **Sub-command `0x11` is a factory reset** |
| `0x01` | Firmware version |
| `0x12` | Live travel, key state and calibration |
| `0x18` | Lighting, Super-Responsive and raw ADC switches |
| `0x1E` | Trigger report (custom firmware) |
| `0x20`, `0x21` | Macros |
| `0x23` | Per-key settings and layers |
| `0x2C`, `0x2D` | SOCD |
| `0x08`–`0x0E` | Firmware update. The app never sends these, and its console blocks `0x0A`–`0x0E` |

The code for this is in [`src/mg75.cpp`](../src/mg75.cpp) and [`src/mg75.h`](../src/mg75.h).
