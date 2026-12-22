<img src="assets/icon.png" width="96" alt="">

# mg75-pro

A native Windows app and custom firmware for the **IROK MG75 PRO** Hall-effect keyboard. Together they
replace the web configurator and add features the stock firmware does not have.

![mg75-pro](docs/screenshot.png)

> [!IMPORTANT]
> **The app needs the custom firmware.** Flash it first. On stock firmware the app may still connect,
> but the main features are missing and that setup is not supported. Both are in the
> [latest release](https://github.com/ThrowTop/mg75-pro/releases/latest).

> [!CAUTION]
> **Flash at your own risk. I am not liable if you brick or damage your keyboard, lose your settings, or
> lose your warranty.** This is unofficial and not affiliated with or supported by IROK. The firmware is for
> the **MG75 PRO only** (USB `1CA5:0807`). Do not flash it to any other model.

## Features

- **Intent Trigger:** fast presses register early, slow presses and resting fingers do not
- **Depth-based SOCD:** the deeper key wins, with an optional short, randomized overlap
- **Super-Responsive mode:** less filtering for quicker presses and Rapid Trigger releases
- **RT below actuation only:** stops Rapid Trigger from firing again near the top of the travel
- **Macros:** 16 slots per profile, written as plain text, with sub-millisecond and random waits
- **Profiles:** the four onboard slots plus unlimited profiles on your PC, with automatic backups
- Per-key actuation, Rapid Trigger and deadzones, key remapping, calibration and RGB
- Live key travel, a press graph, and a Lab tab for checking what the keyboard really does

Nothing runs in the background. There is no service, tray icon or startup entry, and your settings are stored on the
keyboard, so they keep working when the app is closed.

Some games and tournaments restrict SOCD features and macros. Check the rules where you play.

## Install

You need Windows (developed and tested on Windows 11) and the
[Visual C++ x64 runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe).

**1. Download**

- `mg75-pro.exe` and `MG75_PRO_custom_v1.1.12.bin` from the
  [latest release](https://github.com/ThrowTop/mg75-pro/releases/latest)
- IROK's official updater,
  [`fw_upgrade_mg75_pro_v1.1.0.exe`](https://s.joyway.net/packages/irok/firmware/fw_upgrade_mg75_pro_v1.1.0.exe),
  from [IROK's firmware page](https://www.irok.cn/news/75). It is not included here.

**2. Prepare**

- Write down your current settings. **The first flash from stock erases all profiles and calibration.**
- Close mg75-pro and any `hid.irok.cc` browser tab.
- Plug the keyboard straight into the PC, and keep a second keyboard or the on-screen keyboard ready.

**3. Flash**

Put the updater and the `.bin` in the same folder, open a terminal there **as administrator**, and run:

```powershell
.\fw_upgrade_mg75_pro_v1.1.0.exe .\MG75_PRO_custom_v1.1.12.bin
```

The updater should print `crc is: 0xc0 0xbd`. Do not unplug the keyboard until it finishes.

Include the `.bin` path. Without it, the updater installs the stock firmware.

**4. Calibrate**

Open `mg75-pro.exe`, check that it shows `App V1.1.12`, and run the key calibration. Later flashes from this
version keep your settings and calibration.

## Going back to stock

Run the official updater as administrator with no arguments:

```powershell
.\fw_upgrade_mg75_pro_v1.1.0.exe
```

If the keyboard misbehaves afterwards, reset it to defaults in the official configurator and calibrate it again.

## If a flash goes wrong

- **The flash was interrupted:** the bootloader is never overwritten, and it does not start an incomplete image.
  The keyboard should stay in update mode. Plug it back in and run the updater again, with the `.bin` or without.
- **The keyboard still connects but behaves oddly:** go back to stock as above.
- **The firmware starts but hangs before USB works:** this is the bad case. There is no key combination that forces
  update mode, so it would take opening the keyboard and using the debug header. The bootloader dump is a good
  starting point for that, but I have not tested this kind of recovery.

The last case is why the startup and USB code are left alone, and why each build is checked before it is flashed.

## Is it safe?

Nothing is risk-free, but this is not guesswork. I dumped and reverse engineered the bootloader, along with the
stock firmware, the USB protocol and the official updater. How the keyboard checks, stores and starts firmware is
known, so it is pretty much an open book.

Each firmware build is also checked before it is flashed: only known parts of the stock image may change, and the
patched code is run in an ARM CPU emulator ([Unicorn](https://www.unicorn-engine.org/)). You can
[run the check yourself](#build-your-own-firmware).

The keyboard runs on a 240 MHz ARM Cortex-M4F with built-in high-speed USB, identified as a Nationstech N32H48x-class
chip. The custom firmware is the stock image with small patches, not a rewrite. I use it on my own keyboard.

Chip details, memory layout and what each patch does are in the [technical notes](docs/technical.md).

## Build your own firmware

The patches are in [`firmware/src/socd_hook.c`](firmware/src/socd_hook.c), and
[`build_patch.py`](firmware/tools/build_patch.py) applies them to IROK's stock image, which it downloads. You need
Python 3.10 or newer and [LLVM](https://github.com/llvm/llvm-project/releases). With LLVM 22.1.8 the result is
byte for byte the released `.bin`.

```powershell
.\dev.ps1 -Task firmware                              # build and check, never flashes
.\firmware\tools\flash_fw.ps1 -CheckOnly              # check the released .bin
.\firmware\tools\flash_fw.ps1 -Firmware .\firmware\build\MG75_PRO_custom.bin
```

The last command checks the image again, then flashes it with IROK's updater. It needs an administrator terminal and
the updater in `firmware\updater`. Nothing is flashed if a check fails.

**A passed check does not prove that your build is safe.** It catches known ways to brick the keyboard, not every bug.
What it covers is in the [technical notes](docs/technical.md#checks-before-flashing).

## Build the app

The app is C++23. Its UI framework, AppleUIKit, is not public yet, so **you cannot build the app itself** without it.
Use the release build. The command-line tool, `mg75-probe`, builds without the framework. It needs CMake 4.3, Ninja,
LLVM and the Visual Studio C++ build tools:

```powershell
.\dev.ps1 -Task probe        # build it and read the keyboard's settings
```
