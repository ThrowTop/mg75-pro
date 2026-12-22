"""Offline safety check for IROK MG75 PRO firmware images. Never opens USB or flashes anything.

    python firmware/tools/verify_fw.py [image.bin]      (default: firmware/build/MG75_PRO_custom.bin)

Parts of the image run in Unicorn, an ARM CPU emulator. The gates:
  1. Size, header, updater padding (< 0x40000), CRC32 and the CRC-16 the updater should print
  2. The real bootloader accepts the image and jumps to it, and rejects it with one bit flipped.
     Needs a bootloader dump in firmware/bootloader/, which is not in the public repository.
     Skipped without it; gate 1 checks the same header fields and CRC32.
  3. Every byte that differs from stock is in an allowed patch site, none in startup or USB code.
     A new hook needs its site in build_patch.py and in allowed_patch_ranges() below.
  4. No FPU, breakpoint, wait or similar instructions in the custom code
  5. The firmware answers a version request, and update mode can be entered without losing settings
  6. The key scan and report code survives zeroed, garbage and extreme settings, plus the feature
     tests (test_socd_emu.py) where they are present; they are not in the public repository.

Passing does not prove that an image is safe. It catches the mistakes that are known to be dangerous.
"""
import argparse
import hashlib
import os
import struct
import subprocess
import sys
import zlib

from capstone import Cs, CS_ARCH_ARM, CS_MODE_MCLASS, CS_MODE_THUMB
from unicorn import (
    UC_ARCH_ARM,
    UC_HOOK_CODE,
    UC_MODE_MCLASS,
    UC_MODE_THUMB,
    UC_PROT_ALL,
    UC_PROT_EXEC,
    UC_PROT_READ,
    Uc,
)
from unicorn.arm_const import (
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_PRIMASK,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_R4,
    UC_ARM_REG_R5,
    UC_ARM_REG_R6,
    UC_ARM_REG_R7,
    UC_ARM_REG_R8,
    UC_ARM_REG_R9,
    UC_ARM_REG_R10,
    UC_ARM_REG_R11,
    UC_ARM_REG_SP,
)

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(TOOLS_DIR, ".."))
BOOT_BIN = os.path.join(ROOT, "bootloader", "bootloader_dump.bin")
EMU_SUITE = os.path.join(ROOT, "..", "research", "tools", "test_socd_emu.py")

if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)
import build_patch as bp  # noqa: E402
from get_stock import load_stock  # noqa: E402

BOOT_BASE = 0x08000000
BOOT_SIZE = 0x0000A000
APP_BASE = 0x08040000
APP_PART_SIZE = 0x00040000  # 256 KB
MAX_FILE_SIZE = 0x3FDFF     # 261,631 B -> updater pad_512 = 0x3FE00 < 0x40000
SRAM_BASE = 0x20000000
SRAM_SIZE = 0x00020000      # 128 KB
TIM_BASE = 0x40003000
TIM_SIZE = 0x00001000
TIM_CNT = 0x40003448
INIT_SP = 0x200107A8
SENTINEL_LR = 0x0807FFFE

# Stock offsets that must NEVER be modified (anti-brick untouchable zones)
PROTECTED_ZONES = (
    ("App vector table",      0x08041000, 0x08041200),
    ("__scatterload",         0x08058500, 0x08058600),
    ("scatterload table",     0x0805FB30, 0x0805FB50),
    ("hid_loop & switch",     0x080545E0, 0x080547B8),
    ("cmd 0x0A auth branch",  0x08054E48, 0x08054E64),
    ("cmd 0x0A erase+reboot", 0x08056F40, 0x08056F7C),
    # 0x08056F7C..0x08056F7F = Patch #9 (settings-wipe BL -> NOP NOP), exact bytes checked in Gate 3
    ("cmd 0x0A erase+reboot", 0x08056F80, 0x08056FA2),
)

# Strictly forbidden instructions inside custom Thumb-2 hooks (cpsid/msr checked separately for paired PRIMASK)
FORBIDDEN_MNEMONICS = {
    "bkpt", "svc", "udf", "wfi", "wfe", "sev",
}


def allowed_patch_ranges() -> list[tuple[int, int, str]]:
    """Build exact allowlist of modifiable byte ranges within stock 0x08040000..0x0805FD97."""
    ranges = [
        (0x08040000, 0x0804005C, "App header (len/CRC32)"),
        (0x08040100, 0x08041000, "Hook cave (0x08040100..0x08040FFF)"),
        (APP_BASE + bp.VER_STR_OFF, APP_BASE + bp.VER_STR_OFF + 12, "Version string"),
    ]
    site_defs = (
        ("CASE8",        bp.CASE8_SITE,        len(bp.CASE8_ORIG)),
        ("K6RO",         bp.K6RO_SITE,         len(bp.K6RO_ORIG)),
        ("RT_PENALTY",   bp.RT_PENALTY_SITE,   len(bp.RT_PENALTY_ORIG)),
        ("INTENT_4A",    bp.INTENT_SITE,       len(bp.INTENT_ORIG)),
        ("INTENT_NOCLR", bp.INTENT_NOCLR_SITE, len(bp.INTENT_NOCLR_ORIG)),
        ("INTENT_ACT1",  bp.INTENT_ACT1_SITE,  len(bp.INTENT_ACT1_ORIG)),
        ("INTENT_ACT2",  bp.INTENT_ACT2_SITE,  len(bp.INTENT_ACT2_ORIG)),
        ("INTENT_ACT3",  bp.INTENT_ACT3_SITE,  len(bp.INTENT_ACT3_ORIG)),
        ("RT_REPRESS",   bp.RT_REPRESS_SITE,   len(bp.RT_REPRESS_ORIG)),
        ("SR_FILTER",    bp.SR_FILTER_SITE,    len(bp.SR_FILTER_ORIG)),
        ("SR_RT",        bp.SR_RT_SITE,        len(bp.SR_RT_ORIG)),
        ("SR_RGB",       bp.SR_RGB_SITE,       len(bp.SR_RGB_ORIG)),
        ("SR_YIELD",     bp.SR_YIELD_SITE,     len(bp.SR_YIELD_ORIG)),
        ("RAW_ADC",      bp.RAW_ADC_SITE,      len(bp.RAW_ADC_ORIG)),
        ("MACRO_SAVE",   bp.MACRO_SAVE_SITE,   len(bp.MACRO_SAVE_ORIG)),
        ("MACRO_LOAD",   bp.MACRO_LOAD_SITE,   len(bp.MACRO_LOAD_ORIG)),
        ("MACRO_CMD20",  bp.MACRO_CMD20_SITE,  len(bp.MACRO_CMD20_ORIG)),
        ("MACRO_CMD21",  bp.MACRO_CMD21_SITE,  len(bp.MACRO_CMD21_ORIG)),
        ("MACRO_ALLOC",  bp.MACRO_ALLOC_SITE,  len(bp.MACRO_ALLOC_ORIG)),
        ("MACRO_CASE6",  bp.MACRO_CASE6_SITE,  len(bp.MACRO_CASE6_ORIG)),
        ("MACRO_TICK",   bp.MACRO_TICK_SITE,   len(bp.MACRO_TICK_ORIG)),
        ("EMIT",         bp.EMIT_SITE,         len(bp.EMIT_ORIG)),
        ("KEYS_PASS",    bp.KEYS_PASS_SITE,    len(bp.KEYS_PASS_ORIG)),
        ("CMD_DEF",      bp.CMD_DEF_SITE,      len(bp.CMD_DEF_ORIG)),
        ("WIPE",         bp.WIPE_SITE,         len(bp.WIPE_ORIG)),
    )
    for name, addr, length in site_defs:
        ranges.append((addr, addr + length, f"Patch site {name}"))
    return ranges


def jt_frame(cmd: int, payload: bytes) -> bytes:
    """Build a valid 64-byte JingTai V1 HID frame."""
    plen = len(payload)
    last = payload[-1] if plen else cmd
    chk = (53 + 0x5C + plen + cmd + last) & 0xFF
    raw = bytes([0x5C, plen, cmd, chk]) + payload
    return raw + b"\x00" * (64 - len(raw))


def check_jt_reply(rep: bytes, expected_cmd: int) -> None:
    assert rep[0] == 0x5C, f"Bad JT header byte 0x{rep[0]:02X}"
    assert rep[2] == expected_cmd, f"Bad JT reply cmd 0x{rep[2]:02X} (expect 0x{expected_cmd:02X})"
    plen = rep[1]
    assert plen <= 60, f"Bad JT reply len {plen}"
    exp_chk = (53 + rep[0] + plen + rep[2] + rep[plen + 3]) & 0xFF
    assert rep[3] == exp_chk, f"Bad JT checksum got 0x{rep[3]:02X} exp 0x{exp_chk:02X}"


def gate1_header_and_bounds(fw: bytes) -> dict:
    """Gate 1: Exact file size, 512-byte updater padding (< 0x40000), header fields, CRC32 & CRC16."""
    assert len(fw) >= 0x1010, f"Firmware too small: {len(fw)} B"
    assert len(fw) <= MAX_FILE_SIZE, (
        f"Firmware size 0x{len(fw):X} exceeds max safe size 0x{MAX_FILE_SIZE:X} "
        f"(Boot v1.0.0 rejects padded >= 0x40000!)"
    )

    padded = bp.pad_512(fw)
    assert len(padded) < APP_PART_SIZE, f"Updater 512 B padded size 0x{len(padded):X} >= 0x40000!"
    assert len(padded) % 512 == 0

    board_id, magic, c08, plen, btime = struct.unpack_from("<IIIII", fw, 0)
    b15, b16, hash_type = fw[0x15], fw[0x16], fw[0x17]
    hcrc32 = struct.unpack_from("<I", fw, 0x1C)[0]
    calc_crc32 = zlib.crc32(fw[0x5C:]) & 0xFFFFFFFF

    assert board_id == 0x04050807, f"Invalid board_id 0x{board_id:08X}"
    assert magic == 0xA5A55A5A, f"Invalid magic 0x{magic:08X}"
    assert plen == len(fw) - 0x5C, f"Header payload_len 0x{plen:X} != len-0x5C (0x{len(fw)-0x5C:X})"
    assert b15 != 0 and b16 != 0, f"Boot v1.0.0 requires header[0x15..0x16] != 0 (got {b15:#x}, {b16:#x})"
    assert hash_type == 2, f"Expected hash_type=2 (CRC32), got {hash_type}"
    assert hcrc32 == calc_crc32, f"Header CRC32 0x{hcrc32:08X} != calc 0x{calc_crc32:08X}"

    app_sp, app_reset = struct.unpack_from("<II", fw, 0x1000)
    assert (app_sp & 0x0FF80000) == 0 and 0x20001000 <= app_sp <= 0x20020000, f"Invalid App SP 0x{app_sp:08X}"
    assert (app_reset & 1) == 1 and APP_BASE + 0x1000 <= app_reset < APP_BASE + len(fw), (
        f"Invalid App Reset_Handler 0x{app_reset:08X}"
    )

    ver_raw = fw[bp.VER_STR_OFF : bp.VER_STR_OFF + 16]
    ver_str = ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace")
    crc16 = bp.crc16_kermit_swapped(padded)
    sha256 = hashlib.sha256(fw).hexdigest()

    print(
        f"[PASS] Gate 1. Format & Checksums: {ver_str!r}  size=0x{len(fw):X} ({len(fw)} B)  "
        f"padded_512=0x{len(padded):X} (< 0x40000)  CRC32=0x{hcrc32:08X}  "
        f"crc is: 0x{(crc16 >> 8) & 0xFF:02x} 0x{crc16 & 0xFF:02x}"
    )
    return {
        "version": ver_str,
        "size": len(fw),
        "padded_size": len(padded),
        "crc32": hcrc32,
        "crc16": crc16,
        "sha256": sha256,
        "app_sp": app_sp,
        "app_reset": app_reset,
    }


def gate2_real_bootloader_emulation(fw: bytes, info: dict) -> None:
    """Gate 2: Execute the REAL Boot v1.0.0 binary in Unicorn against the candidate App image."""
    if not os.path.isfile(BOOT_BIN):
        print("[SKIP] Gate 2. Real bootloader emulation: no bootloader dump (gate 1 checks the same header and CRC32)")
        return
    with open(BOOT_BIN, "rb") as f:
        boot = f.read()
    assert len(boot) == BOOT_SIZE

    def run_boot_verify(app_blob: bytes) -> tuple[int, list[str]]:
        mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        mu.mem_map(BOOT_BASE, 0x10000, UC_PROT_READ | UC_PROT_EXEC)
        mu.mem_map(APP_BASE, APP_PART_SIZE, UC_PROT_READ | UC_PROT_EXEC)
        mu.mem_map(SRAM_BASE, SRAM_SIZE, UC_PROT_ALL)
        mu.mem_write(BOOT_BASE, boot)
        mu.mem_write(APP_BASE, b"\xFF" * APP_PART_SIZE)
        mu.mem_write(APP_BASE, app_blob)

        logs: list[str] = []

        def _hook_printf(uc, addr, sz, ud):
            if addr == 0x080049F0:
                s_ptr = uc.reg_read(UC_ARM_REG_R0)
                raw = bytes(uc.mem_read(s_ptr, 64)).split(b"\x00", 1)[0]
                logs.append(raw.decode("ascii", errors="replace"))
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

        hk = mu.hook_add(UC_HOOK_CODE, _hook_printf, begin=0x080049F0, end=0x080049F2)
        mu.reg_write(UC_ARM_REG_SP, 0x20003BB8)
        mu.reg_write(UC_ARM_REG_LR, SENTINEL_LR | 1)
        mu.emu_start(0x08003CEC | 1, SENTINEL_LR, timeout=5_000_000, count=5_000_000)
        mu.hook_del(hk)
        return mu.reg_read(UC_ARM_REG_R0), logs

    # 2a: Candidate image must pass REAL Boot v1.0.0 validate_app_header_and_crc()
    ok, logs = run_boot_verify(fw)
    assert ok == 1, f"REAL Boot v1.0.0 REJECTED candidate image! logs={logs}"
    assert any("APP verify SUCCESS!" in m for m in logs), f"Missing SUCCESS banner: {logs}"

    # 2b: Execute REAL Boot v1.0.0 jump_to_app_vector (0x08003D98) up to BLX R0 (0x08003DD4)
    mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    mu.mem_map(BOOT_BASE, 0x10000, UC_PROT_READ | UC_PROT_EXEC)
    mu.mem_map(APP_BASE, APP_PART_SIZE, UC_PROT_READ | UC_PROT_EXEC)
    mu.mem_map(SRAM_BASE, SRAM_SIZE, UC_PROT_ALL)
    mu.mem_write(BOOT_BASE, boot)
    mu.mem_write(APP_BASE, b"\xFF" * APP_PART_SIZE)
    mu.mem_write(APP_BASE, fw)
    mu.reg_write(UC_ARM_REG_SP, 0x20003BB8)
    mu.reg_write(UC_ARM_REG_LR, SENTINEL_LR | 1)
    mu.emu_start(0x08003D98 | 1, 0x08003DD4, timeout=1_000_000, count=10_000)
    jump_target = mu.reg_read(UC_ARM_REG_R0)
    new_sp = mu.reg_read(UC_ARM_REG_SP)
    assert jump_target == info["app_reset"], (
        f"Boot jump target 0x{jump_target:08X} != App Reset_Handler 0x{info['app_reset']:08X}"
    )
    assert new_sp == info["app_sp"], f"Boot set MSP=0x{new_sp:08X} != App SP 0x{info['app_sp']:08X}"

    # 2c: Negative sanity check — flipping 1 bit must fail Boot v1.0.0 verification
    corrupt = bytearray(fw)
    corrupt[-1] ^= 0x01
    bad_ok, bad_logs = run_boot_verify(bytes(corrupt))
    assert bad_ok == 0 and any("APP valify FAIL!" in m for m in bad_logs), (
        f"Negative bootloader sanity check failed: ok={bad_ok} logs={bad_logs}"
    )
    print(
        f"[PASS] Gate 2. Real Boot v1.0.0 Emulation: validate_app_header_and_crc=1 "
        f"('APP verify SUCCESS!'), jump->0x{jump_target:08X} SP=0x{new_sp:08X}, 1-bit corruption cleanly rejected"
    )


def gate3_diff_allowlist(fw: bytes, stock: bytes) -> bool:
    """Gate 3: Byte-diff allowlist vs stock App V1.1.0. Returns True if image is stock-identical."""
    if fw == stock:
        print("[PASS] Gate 3. Byte-Diff Allowlist: EXACT match to stock App V1.1.0 (0 bytes modified)")
        return True

    allowed = allowed_patch_ranges()
    stock_len = len(stock)
    cmp_len = min(len(fw), stock_len)
    unexpected: list[int] = []
    touched_by_zone: dict[str, int] = {}

    for off in range(cmp_len):
        if fw[off] != stock[off]:
            addr = APP_BASE + off
            # Hard check protected zones first
            for zname, zstart, zend in PROTECTED_ZONES:
                if zstart <= addr < zend:
                    raise AssertionError(
                        f"FORBIDDEN modification in protected zone '{zname}' at 0x{addr:08X} "
                        f"(stock=0x{stock[off]:02X}, new=0x{fw[off]:02X})"
                    )
            matched = None
            for start, end, label in allowed:
                if start <= addr < end:
                    matched = label
                    break
            if matched is None:
                unexpected.append(addr)
            else:
                touched_by_zone[matched] = touched_by_zone.get(matched, 0) + 1

    if unexpected:
        sample = ", ".join(f"0x{a:08X}" for a in unexpected[:12])
        raise AssertionError(
            f"Unexpected modified bytes ({len(unexpected)} total) outside allowlist: {sample}"
        )

    woff = bp.WIPE_SITE - APP_BASE
    assert fw[woff:woff + 4] == bp.WIPE_PATCH, (
        f"cmd 0x0A wipe site 0x{bp.WIPE_SITE:08X} holds {fw[woff:woff + 4].hex()}: this custom image "
        f"erases profiles + calibration on the NEXT flash (bootloader entry). Expected Patch #9 NOP NOP"
    )

    extra_bytes = max(0, len(fw) - stock_len)
    print(
        f"[PASS] Gate 3. Byte-Diff Allowlist: {sum(touched_by_zone.values())} modified bytes in "
        f"{len(touched_by_zone)} allowlisted zones + {extra_bytes} B upper expansion; "
        f"0 bytes touched in vectors/startup/USB/cmd-0x0A"
    )
    return False


def gate4_static_code_hygiene(fw: bytes, is_stock: bool) -> None:
    """Gate 4: Capstone scan of custom code regions for forbidden/FPU instructions."""
    if is_stock:
        print("[PASS] Gate 4. Static Thumb-2 Hygiene: skipped (stock image)")
        return

    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_MCLASS)
    regions: list[tuple[str, int, bytes]] = []

    # Hook cave 0x08040100..0x08040FFF (trim trailing 0xFF)
    cave = fw[0x100:0x1000]
    cave_trimmed = cave.rstrip(b"\xFF")
    if cave_trimmed:
        regions.append(("hook_cave", 0x08040100, cave_trimmed))

    # Optional upper flash expansion 0x0805FD98..end
    if len(fw) > 0x1FD98:
        upper = fw[0x1FD98:].rstrip(b"\xFF")
        if upper:
            regions.append(("upper_flash", 0x0805FD98, upper))

    total_insns = 0
    cpsid_count = 0
    msr_primask_count = 0
    for name, base, blob in regions:
        for ins in md.disasm(blob, base):
            total_insns += 1
            mn = ins.mnemonic.lower()
            ops = ins.op_str.lower()
            if mn.startswith("v"):
                raise AssertionError(
                    f"Forbidden FPU instruction in {name} @ 0x{ins.address:08X}: {ins.mnemonic} {ins.op_str}"
                )
            if mn in FORBIDDEN_MNEMONICS:
                raise AssertionError(
                    f"Forbidden instruction in {name} @ 0x{ins.address:08X}: {ins.mnemonic} {ins.op_str}"
                )
            if mn == "cpsid":
                cpsid_count += 1
            elif mn == "msr":
                if not ops.startswith("primask"):
                    raise AssertionError(
                        f"Forbidden non-PRIMASK MSR in {name} @ 0x{ins.address:08X}: {ins.mnemonic} {ins.op_str}"
                    )
                msr_primask_count += 1

    if cpsid_count > 0 and msr_primask_count < cpsid_count:
        raise AssertionError(
            f"Unpaired CPSID in custom hooks: {cpsid_count} cpsid vs {msr_primask_count} msr primask restores"
        )

    print(
        f"[PASS] Gate 4. Static Thumb-2 Hygiene: scanned {total_insns} instructions across "
        f"{len(regions)} custom region(s) -- zero FPU/BKPT/SVC/UDF/WFI "
        f"(paired critical sections: {cpsid_count} cpsid / {msr_primask_count} msr primask)"
    )


def gate5_hid_cmd0a_survival(fw: bytes, info: dict) -> None:
    """Gate 5: Run real hid_loop (0x080545E0) in Unicorn for cmd 0x01 and cmd 0x0A escape hatch."""

    wiped = [False]

    def run_hid_packet(pkt: bytes, auth_state: int = 0) -> tuple[list[bytes], bool, bool]:
        mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        mu.mem_map(APP_BASE, APP_PART_SIZE, UC_PROT_READ | UC_PROT_EXEC)
        mu.mem_map(SRAM_BASE, SRAM_SIZE, UC_PROT_ALL)
        mu.mem_map(TIM_BASE, TIM_SIZE, UC_PROT_ALL)
        mu.mem_write(APP_BASE, b"\xFF" * APP_PART_SIZE)
        mu.mem_write(APP_BASE, fw)

        # Auth state (0x2000DF9C) and future timeout (0x2000DF98)
        mu.mem_write(0x2000DF9C, bytes([auth_state]))
        mu.mem_write(0x2000DF98, struct.pack("<I", 0xFFFFFFFF))
        # Seed 16-byte device UID string at 0x20006A40-ish (no fault even if zero)

        rx_delivered = [False]
        replies: list[bytes] = []
        erased_hdr = [False]
        wiped[0] = False
        reset_called = [False]

        # Stubs for hardware/OS routines called inside hid_loop
        NOOP_RET0 = {0x08048A54, 0x0804D928, 0x0804D964, 0x0804FB50, 0x08048ABC, 0x0804B380, 0x080576D0, 0x080435EC}

        def _hook(uc, addr, sz, ud):
            if addr == 0x0804D97C:
                # hid_rx_peek(ring, dst, max_pkts) -> count of 64-byte pkts
                if not rx_delivered[0]:
                    rx_delivered[0] = True
                    dst = uc.reg_read(UC_ARM_REG_R1)
                    uc.mem_write(dst, pkt)
                    uc.reg_write(UC_ARM_REG_R0, 1)
                else:
                    uc.reg_write(UC_ARM_REG_R0, 0)
                    uc.emu_stop()
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            elif addr == 0x08048A68:
                # usb_hid_send_reply(buf)
                src = uc.reg_read(UC_ARM_REG_R0)
                replies.append(bytes(uc.mem_read(src, 64)))
                uc.reg_write(UC_ARM_REG_R0, 0)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            elif addr == 0x0804B380:
                # settings/calibration wipe (erases 0x0800A000..0x0803C000)
                wiped[0] = True
                uc.reg_write(UC_ARM_REG_R0, 0)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            elif addr == 0x080427D0:
                # flash_erase_app_header(0x08040000)
                erased_hdr[0] = True
                uc.reg_write(UC_ARM_REG_R0, 0)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            elif addr == 0x08046C8C:
                # NVIC_SystemReset()
                reset_called[0] = True
                uc.emu_stop()
            elif addr in NOOP_RET0:
                uc.reg_write(UC_ARM_REG_R0, 0)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

        hk = mu.hook_add(UC_HOOK_CODE, _hook)
        mu.reg_write(UC_ARM_REG_SP, INIT_SP)
        mu.reg_write(UC_ARM_REG_LR, SENTINEL_LR | 1)
        mu.emu_start(0x080545E0 | 1, SENTINEL_LR, timeout=2_000_000, count=200_000)
        mu.hook_del(hk)
        return replies, erased_hdr[0], reset_called[0]

    # 5a: cmd 0x01 getVersion through real hid_loop
    rep1, _, _ = run_hid_packet(jt_frame(0x01, b"\xFF\xFF"))
    assert len(rep1) >= 1, "hid_loop did not send a reply for cmd 0x01!"
    check_jt_reply(rep1[0], 0x81)
    assert rep1[0][4] == 0, f"cmd 0x01 non-zero status: {rep1[0][4]}"
    assert info["version"].encode("ascii") in rep1[0], (
        f"cmd 0x01 reply missing version {info['version']!r}: {rep1[0].hex()}"
    )

    # 5b: cmd 0x0A unauthorized (auth=0) must reject with status 5 and NOT erase/reset
    rep_unauth, erased_u, reset_u = run_hid_packet(jt_frame(0x0A, b"\xFF\xFF"), auth_state=0)
    assert len(rep_unauth) >= 1 and rep_unauth[0][2] == 0x8A and rep_unauth[0][4] == 5, (
        f"Unauth cmd 0x0A did not reply status 5: {rep_unauth}"
    )
    assert not erased_u and not reset_u

    # 5c: cmd 0x0A authorized (auth=0x72) MUST ACK status 0, erase 0x08040000, and call NVIC_SystemReset!
    rep_boot, erased_b, reset_b = run_hid_packet(jt_frame(0x0A, b"\xFF\xFF"), auth_state=0x72)
    assert len(rep_boot) >= 1 and rep_boot[0][2] == 0x8A and rep_boot[0][4] == 0, (
        f"Auth cmd 0x0A did not ACK status 0: {rep_boot}"
    )
    assert erased_b and reset_b, f"cmd 0x0A failed to reach header-erase+reset! erased={erased_b} reset={reset_b}"
    # 5d: custom builds must keep settings + calibration across the bootloader entry (Patch #9)
    if fw[bp.WIPE_SITE - APP_BASE : bp.WIPE_SITE - APP_BASE + 4] != bp.WIPE_ORIG:
        assert not wiped[0], "cmd 0x0A still erases profiles + calibration (0x0800A000..0x0803C000)!"
        wipe_note = ", no settings/calibration wipe"
    else:
        wipe_note = " (stock: also wipes settings + calibration)"

    print(
        f"[PASS] Gate 5. Live hid_loop & cmd 0x0A Escape Hatch: cmd 0x01 -> {info['version']!r}, "
        f"cmd 0x0A(unauth) -> status 5, cmd 0x0A(auth=0x72) -> ACK + erase(0x08040000) + NVIC_SystemReset{wipe_note}"
    )


def gate6_hostile_stress_and_suite(fw: bytes, is_stock: bool, run_suite: bool, target: str) -> None:
    """Gate 6: Hostile SRAM stress across all hooked loops + the feature tests where present."""
    mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    mu.mem_map(APP_BASE, APP_PART_SIZE, UC_PROT_READ | UC_PROT_EXEC)
    mu.mem_map(SRAM_BASE, SRAM_SIZE, UC_PROT_ALL)
    mu.mem_map(TIM_BASE, TIM_SIZE, UC_PROT_ALL)
    mu.mem_write(APP_BASE, b"\xFF" * APP_PART_SIZE)
    mu.mem_write(APP_BASE, fw)

    canaries = {
        UC_ARM_REG_R4: 0x11111111, UC_ARM_REG_R5: 0x22222222,
        UC_ARM_REG_R6: 0x33333333, UC_ARM_REG_R7: 0x44444444,
        UC_ARM_REG_R8: 0x55555555, UC_ARM_REG_R9: 0x66666666,
        UC_ARM_REG_R10: 0x77777777, UC_ARM_REG_R11: 0x88888888,
    }

    def call_checked(entry: int, args: tuple[int, ...] = (), max_insns: int = 500_000) -> None:
        for reg, val in canaries.items():
            mu.reg_write(reg, val)
        for reg, val in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            mu.reg_write(reg, val)
        mu.reg_write(UC_ARM_REG_SP, INIT_SP)
        mu.reg_write(UC_ARM_REG_LR, SENTINEL_LR | 1)
        mu.reg_write(UC_ARM_REG_PRIMASK, 0)
        mu.emu_start(entry | 1, SENTINEL_LR, timeout=2_000_000, count=max_insns)
        assert mu.reg_read(UC_ARM_REG_PC) == SENTINEL_LR, (
            f"Function 0x{entry:08X} did not return within {max_insns} insns (PC=0x{mu.reg_read(UC_ARM_REG_PC):08X})"
        )
        assert mu.reg_read(UC_ARM_REG_SP) == INIT_SP, f"SP corrupted in 0x{entry:08X}!"
        assert mu.reg_read(UC_ARM_REG_PRIMASK) == 0, f"PRIMASK left disabled in 0x{entry:08X}!"
        for reg, val in canaries.items():
            got = mu.reg_read(reg)
            assert got == val, f"Callee-saved reg {reg} clobbered in 0x{entry:08X}: 0x{got:X} != 0x{val:X}"

    HALL_ARGS = (0x20000360, 0x200004A0, 0x1F4, 0x080596E0)

    # Profile A: All-zero SRAM (cold boot before profile load), SR OFF and SR ON
    for sr_flag in (0x01, 0x11):
        mu.mem_write(SRAM_BASE, b"\x00" * SRAM_SIZE)
        mu.mem_write(0x2000E748, bytes([sr_flag]))
        mu.mem_write(TIM_CNT, struct.pack("<I", 1000))
        call_checked(0x08053978, HALL_ARGS)  # Hall filter / RT / Intent / SR across all 81 keys
        call_checked(0x08051344)             # USB 6KRO / NKRO / SOCD across all 81 keys

    # Profile B: Hostile 0xFF flash-profile garbage in key config / calibration / Intent / SOCD tables
    # (keeping switch_type @ 0x200096C8 valid = 0 as enforced by stock boot validator sub_804AFD8)
    mu.mem_write(SRAM_BASE, b"\x00" * SRAM_SIZE)
    mu.mem_write(0x200004A0, b"\xFF" * 0x1000)   # per-key modes/SOCD/keymaps all 0xFF
    mu.mem_write(0x20007D84, b"\xFF" * 0x1944)   # Hall cal/act/RT/Intent all 0xFF (up to switch_type)
    mu.mem_write(0x200096C8, b"\x00" * 0x100)    # valid switch_type = 0
    mu.mem_write(0x2000E748, bytes([0x11]))      # SR ON
    mu.mem_write(0x20000360, b"\x00" * 0x100)    # 0 raw ADC
    call_checked(0x08053978, HALL_ARGS)
    call_checked(0x08051344)

    # Profile C: Boundary max ADC (4095) + submode 4 SOCD + all-active RT keys
    mu.mem_write(0x20000360, struct.pack("<H", 4095) * 126)
    mu.mem_write(0x20007CC2, bytes([1]) * 126)
    call_checked(0x08053978, HALL_ARGS)
    call_checked(0x08051344)

    print("[PASS] Gate 6A. Hostile SRAM Stress (zeroed / 0xFF garbage / boundary 81-key sweeps): 0 hangs, 0 faults, ABI intact")

    if is_stock or not run_suite:
        return
    if not os.path.isfile(EMU_SUITE):
        print("[SKIP] Gate 6B. Feature tests: test_socd_emu.py is not here")
        return
    print("[RUN ] Gate 6B. Feature tests (test_socd_emu.py)...", flush=True)
    if subprocess.run([sys.executable, "-u", EMU_SUITE, target]).returncode != 0:
        raise AssertionError("Feature tests failed")
    print("[PASS] Gate 6B. Feature tests")


def main() -> int:
    ap = argparse.ArgumentParser(description="Pre-flash anti-brick smoke test for MG75 PRO firmware")
    ap.add_argument("firmware", nargs="?", default=bp.PATCHED_BIN, help="Path to the firmware .bin (default: your last build)")
    ap.add_argument("--stock", action="store_true", help="Verify stock App V1.1.0 binary")
    ap.add_argument("--skip-suite", action="store_true", help="Skip the feature tests")
    args = ap.parse_args()

    stock = load_stock()
    target = "stock App V1.1.0" if args.stock else os.path.abspath(args.firmware)
    if args.stock:
        fw = stock
    else:
        if not os.path.isfile(target):
            sys.exit(f"Firmware file not found: {target}")
        with open(target, "rb") as f:
            fw = f.read()

    print("=== MG75 PRO firmware check ===")
    print(f"  Target: {target}")

    info = gate1_header_and_bounds(fw)
    gate2_real_bootloader_emulation(fw, info)
    is_stock = gate3_diff_allowlist(fw, stock)
    gate4_static_code_hygiene(fw, is_stock)
    gate5_hid_cmd0a_survival(fw, info)
    gate6_hostile_stress_and_suite(fw, is_stock, run_suite=not args.skip_suite, target=target)

    crc16 = info["crc16"]
    print("\n=== ALL CHECKS PASSED ===")
    print(f"  Version        : {info['version']}")
    print(f"  File / Padded  : 0x{info['size']:X} ({info['size']} B) / 0x{info['padded_size']:X} (< 0x40000)")
    print(f"  Header CRC32   : 0x{info['crc32']:08X}")
    print(f"  Updater line   : crc is: 0x{(crc16 >> 8) & 0xFF:02x} 0x{crc16 & 0xFF:02x}")
    print(f"  SHA-256        : {info['sha256']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
