"""Offline Thumb-2 firmware patcher for IROK MG75 PRO App V1.1.0 -> App V1.1.12.

Compiles src/socd_hook.c with LLVM (clang + ld.lld + llvm-objcopy) across two flash regions:
  - HOOK_CAVE   (0x08040100..0x08040FFF,   3,840 B): Hooks #1-#5
  - UPPER_FLASH (0x0805FD98..0x0807FDFF, 131,176 B): Hooks #6-#8

Applied patches:
  1. Hook #1 (0x08051DB2): submode 4 Depth-Priority + Fixed/Randomized Micro-Overlap SOCD (incl. RT-release overlap)
  2. Hook #2 (0x0805147A): 6KRO Pass 1 slot-order preservation (fixes duplicate EP 0x81 reports)
  3. Patch #3 (0x080540E2): remove hidden +0.10 mm fast-press bottom-out RT penalty
  4. Hook #4 (0x08053D50, 0x08053DA4, 0x08053FA2..0x08053FBD, 0x0805410E):
       Velocity-Based Intent Trigger ("Keyboard UltraClick") using zero-IIR-lag raw Hall ADC
       + optional velocity-gated shallow RT re-press (flash-persisted via cmd 0x23 sel 5/6/7)
  5. Hook #5 (0x08053B26, 0x0805404A, 0x0804C352, 0x08057136):
       Super-Responsive Mode (cmd 0x18 r[41] bit 4 -> 0x2000E748 & 0x10):
       fast 1/2 EMA Hall filter, RT v67/sub_8043880 bypass, frozen dynamic RGB (with live
       FN-layer & Caps/Win-Lock indicator refresh), 1-in-16 KB yield
  6. Hook #6 (0x080430A8 -> hook_raw_adc_entry in UPPER_FLASH):
       Optional 1-Frame Raw Hall ADC toggle (cmd 0x18 r[41] bit 5 -> 0x2000E748 & 0x20)
       without mutating Analog Watchdog's 0x20009C8D & 2
  7. Hook #7 (0x0804BE36, 0x0804BDE0, 0x080553AE, 0x08055B64, 0x08055AA0, 0x08051C7C, 0x08052A74):
       16-slot persistent macro flash (0x1000 -> 0x2000) + upgraded clean-HID macro engine
       (4-voice concurrent playback, 125 us sub-ms timing, native PRNG min..max waits,
       leading evt[0] delay, >84 event slot-chaining up to 1,344 events, direct slot R/W)
  8. Hook #8 (App V1.1.10): 0x08053188 (sub_8053188 entry -> 0xF600|slot layer macro keycodes),
       0x0805140C (BL sub_8051800 -> per-scan layer-macro voice ticker), 0x080547B8 (unknown-cmd
       default -> cmd 0x1E trigger report); Intent rewrite (ring median, tick-exact velocity,
       time-spaced confirmation, decision zone) and cmd 0x21 rw 3/4 slot readback
  9. App V1.1.11 (no new patch sites): macro voices send the explicit 0x0B release for media/mouse
       codes; SOCD submode 4 depth beats RT once both keys are past actuation; "RT below actuation
       only" per-key flag (sel 5 + 2000) in Hook #4C; cmd 0x1E logs the Intent decision speed
 10. Patch #9 (App V1.1.12, 0x08056F7C): entering the bootloader no longer erases profiles and calibration
 11. Version bump: "App V1.1.0" -> "App V1.1.12\0" (uses the 2 NUL bytes after the stock string)

Recomputes header payload_len + CRC32 + cmd 0x0E/0x0B CRC-16/KERMIT (using the updater's exact
512-byte padding rule, asserting padded_512 < 0x40000), and verifies all patch sites with Capstone.

Writes firmware/build/MG75_PRO_custom.bin. Needs LLVM (clang, ld.lld, llvm-objcopy, llvm-objdump, llvm-nm) on PATH
or in LLVM_BIN; LLVM 22.1.8 reproduces the released image byte for byte.

Never touches USB or flashes anything.
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB, CS_MODE_MCLASS

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from get_stock import load_stock  # noqa: E402

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PATCHED_DIR = os.path.join(ROOT, "build")
PATCHED_BIN = os.path.join(PATCHED_DIR, "MG75_PRO_custom.bin")
HOOK_C = os.path.join(ROOT, "src", "socd_hook.c")

LLVM_BIN = os.environ.get("LLVM_BIN", r"C:\Program Files\LLVM\bin")


def llvm_tool(name: str) -> str:
    return shutil.which(name, path=LLVM_BIN) or shutil.which(name) or name


CLANG = llvm_tool("clang")
LLD = llvm_tool("ld.lld")
OBJCOPY = llvm_tool("llvm-objcopy")
OBJDUMP = llvm_tool("llvm-objdump")
NM = llvm_tool("llvm-nm")

IMAGE_BASE = 0x08040000
HOOK_ADDR = 0x08040100   # 3,840 B free 0xFF gap before vector table @ 0x08041000
HOOK_MAX_LEN = 0x08041000 - HOOK_ADDR
UPPER_ADDR = 0x0805FD98  # Verified 100% GO upper flash expansion (0x0805FD98..0x0807FDFF, 131,176 B)
UPPER_MAX_LEN = 0x0807FE00 - UPPER_ADDR  # max .bin = 0x3FDFF -> updater pad_512 = 0x3FE00 < 0x40000

# Patch site #1: sub_8051800 case 8 (SOCD)
CASE8_SITE = 0x08051DB2
CASE8_ORIG = bytes.fromhex("139c41f21666")  # LDR R4,[SP,#0x4C]; MOVW R6,#0x1616

# Patch site #2: sub_8051344 6KRO Pass 1 (eliminate duplicate re-ordered EP 0x81 reports)
K6RO_SITE = 0x0805147A
K6RO_ORIG = bytes.fromhex("67b34ff00009")   # CBZ R7, loc_80514D6; MOV.W R9, #0

# Patch site #3: sub_8053978 hidden +100 um fast-press bottom-out RT penalty & 0.16mm lock
RT_PENALTY_SITE = 0x080540E2
RT_PENALTY_ORIG = bytes.fromhex("16ea0300")  # ANDS.W R0, R6, R3
RT_PENALTY_PATCH = bytes.fromhex("5ff00000") # MOVS.W R0, #0

# Patch site #4A: sub_8053978 Intent Trigger entry @ 0x08053D50 (4 bytes: CMP R4,#0x65; BLO loc_8053D88)
INTENT_SITE = 0x08053D50
INTENT_ORIG = bytes.fromhex("652c19d3")

# Patch site #4A2: sub_8053978 <101um path @ 0x08053DA4 (4 bytes: STR.W R0,[R9,#0xB78] -> NOP; NOP)
# Prevents stock <101um path from wiping reclaimed Intent velocity history SRAM (0x200097C4)
INTENT_NOCLR_SITE = 0x08053DA4
INTENT_NOCLR_ORIG = bytes.fromhex("c9f8780b")
INTENT_NOCLR_PATCH = bytes.fromhex("00bf00bf")

# Patch site #4B: sub_8053978 non-RT actuation override @ 0x08053FA2..0x08053FBD
# Checks (meta[col] & 0x10) instead of (v84[col] == 1 && depth > max_um - 100)
INTENT_ACT1_SITE  = 0x08053FA2  # SUB.W IP, R6, #0x64; CMP R3, #1 -> TST.W R3, #0x10; NOP
INTENT_ACT1_ORIG  = bytes.fromhex("a6f1640c012b")
INTENT_ACT1_PATCH = bytes.fromhex("13f0100f00bf")
INTENT_ACT2_SITE  = 0x08053FAE  # IT EQ -> IT NE (drives MOVNE R3, R6)
INTENT_ACT2_ORIG  = bytes.fromhex("08bf")
INTENT_ACT2_PATCH = bytes.fromhex("18bf")
INTENT_ACT3_SITE  = 0x08053FB8  # CMP IP, LR; IT GE; MOVGE R3, R7 -> NOP; NOP; NOP
INTENT_ACT3_ORIG  = bytes.fromhex("f445a8bf3b46")
INTENT_ACT3_PATCH = bytes.fromhex("00bf00bf00bf")

# Patch site #4C: sub_8053978 RT re-press @ 0x0805410E (6 dead bytes after Patch #3: CMP R0,#0; IT NE; ADDNE R2,#0x64)
RT_REPRESS_SITE = 0x0805410E
RT_REPRESS_ORIG = bytes.fromhex("002818bf6432")

# Patch site #5A: sub_8053978 fast Hall filter @ 0x08053B26 (6 bytes: LDR R0,[SP,#0x24]; ADD.W R0,R0,R8,LSL#1)
SR_FILTER_SITE = 0x08053B26
SR_FILTER_ORIG = bytes.fromhex("099800eb4800")

# Patch site #5B: sub_8053978 RT v67/sub_8043880 bypass @ 0x0805404A (6 bytes: LDR.W R1,[R9]; LSLS R0,R5,#4)
SR_RT_SITE = 0x0805404A
SR_RT_ORIG = bytes.fromhex("d9f800102801")

# Patch site #5C: sub_804BF10 dynamic RGB freeze @ 0x0804C352 (4 bytes: BL sub_8047734)
SR_RGB_SITE = 0x0804C352
SR_RGB_ORIG = bytes.fromhex("fbf7eff9")

# Patch site #5D: KB thread SysTick yield throttle @ 0x08057136 (8 bytes: MOVW R9,#0x150; MOVT R9,#0x2000)
SR_YIELD_SITE = 0x08057136
SR_YIELD_ORIG = bytes.fromhex("40f25019c2f20009")

# Patch site #6: sub_804309C 1-Frame Raw Hall ADC toggle @ 0x080430A8 (8 bytes: LDRB R0,[R12,#1]; LSLS R0,#0x1E; BMI loc_8043144)
RAW_ADC_SITE = 0x080430A8
RAW_ADC_ORIG = bytes.fromhex("9cf80100800749d4")

# Patch site #7A: sub_804BE10 macro flash save loop ceiling 0x1000 -> 0x2000 (16 slots = 8 KB) @ 0x0804BE36
MACRO_SAVE_SITE = 0x0804BE36
MACRO_SAVE_ORIG = bytes.fromhex("b6f5805f")   # CMP.W R6, #0x1000
MACRO_SAVE_PATCH = bytes.fromhex("b6f5005f")  # CMP.W R6, #0x2000

# Patch site #7B: sub_804BDE0 macro flash load 8 KB + per-slot erased 0xFF zero-init @ 0x0804BDE0 (6 bytes: PUSH {R4,LR}; MOVW R1,#0x140)
MACRO_LOAD_SITE = 0x0804BDE0
MACRO_LOAD_ORIG = bytes.fromhex("10b540f24011")

# Patch site #7C: cmd 0x20 direct slot R/W (pkt[6] = 0x80|slot) @ 0x080553AE (6 bytes: UXTB R7,R0; MOV R0,R5; MOVS R1,#3)
MACRO_CMD20_SITE = 0x080553AE
MACRO_CMD20_ORIG = bytes.fromhex("c7b228460321")

# Patch site #7D: cmd 0x21 direct slot header/bind (hid = 0xF0|slot) @ 0x08055B64 (8 bytes: MOV R0, #word_8058B58)
MACRO_CMD21_SITE = 0x08055B64
MACRO_CMD21_ORIG = bytes.fromhex("48f65830c0f60500")

# Patch site #7E: cmd 0x23 sel 8 slot allocator CHAIN_NEXT protection @ 0x08055AA0 (8 bytes: UXTH.W R0,R12; MOVW R1,#0xFFFF)
MACRO_ALLOC_SITE = 0x08055AA0
MACRO_ALLOC_ORIG = bytes.fromhex("1ffa8cf04ff6ff71")

# Patch site #7F: sub_8051800 case 6 macro press entry @ 0x08051C7C (8 bytes: LDR R3,[SP,#0x48]; CMP R3,#1; BNE.W loc_8051EB2)
MACRO_CASE6_SITE = 0x08051C7C
MACRO_CASE6_ORIG = bytes.fromhex("129b012b40f01781")

# Patch site #7G: sub_8051800 macro playback tick @ 0x08052A74 (4 bytes: LDRB.W R1,[R9])
MACRO_TICK_SITE = 0x08052A74
MACRO_TICK_ORIG = bytes.fromhex("99f80010")

# Patch site #8A: sub_8053188 entry (PUSH {R4-R7,LR}; SUB SP,#4) -> 0xF600|slot layer macro intercept
EMIT_SITE = 0x08053188
EMIT_ORIG = bytes.fromhex("f0b581b0")

# Patch site #8B: sub_8051344 BL sub_8051800 -> BL hook_keys_pass_c (runs layer-macro voices every scan)
KEYS_PASS_SITE = 0x0805140C
KEYS_PASS_ORIG = bytes.fromhex("00f0f8f9")

# Patch site #8D: hid_loop default case BL sub_8049284 -> BL hook_cmd_default_c (cmd 0x1E trigger report)
CMD_DEF_SITE = 0x080547B8
CMD_DEF_ORIG = bytes.fromhex("f4f764fd")

# Patch site #9: cmd 0x0A BL_CMD_REBOOT settings wipe @ 0x08056F7C (4 bytes: BL sub_804B380 -> NOP; NOP)
#   Stock erases 0x0800A000..0x0803C000 (4 profiles + calibration page) before it erases the App
#   header and resets into the bootloader, so every flash through the updater wiped settings and
#   calibration. The header erase (sub_80427D0) and NVIC_SystemReset that follow are untouched.
WIPE_SITE = 0x08056F7C
WIPE_ORIG = bytes.fromhex("f4f700fa")
WIPE_PATCH = bytes.fromhex("00bf00bf")

VER_STR_OFF = 0x16FF4  # "App V1.1.0\0\0" -> "App V1.1.12\0" (cmd 0x01 getVersion copies a 16 B field)
VER_STRING = b"App V1.1.12\x00"


def crc16_kermit_swapped(data: bytes) -> int:
    """CRC-16/KERMIT (poly 0x1021 reflected = 0x8408, init 0x0000), byte-swapped as in cmd 0x0E/0x0B."""
    crc = 0x0000
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0x8408
            else:
                crc >>= 1
    return ((crc & 0xFF) << 8) | ((crc >> 8) & 0xFF)


def pad_512(data: bytes) -> bytes:
    """Exact updater padding rule from fw_upgrade_mg75_pro_v1.1.0.exe (sub_1400094F0):
    padded_len = (floor(len / 512) + 1) * 512 (always appends 1..512 bytes of 0xFF).
    """
    target = ((len(data) // 512) + 1) * 512
    return data + b"\xFF" * (target - len(data))


def encode_thumb2_bw(src_addr: int, dst_addr: int) -> bytes:
    """Encode 32-bit Thumb-2 unconditional branch B.W from src_addr to dst_addr."""
    diff = dst_addr - (src_addr + 4)
    if diff % 2 != 0 or not (-(1 << 24) <= diff < (1 << 24)):
        raise ValueError(f"B.W out of range: {hex(src_addr)} -> {hex(dst_addr)} (diff={diff})")
    imm25 = diff & 0x1FFFFFF
    S = (imm25 >> 24) & 1
    I1 = (imm25 >> 23) & 1
    I2 = (imm25 >> 22) & 1
    imm10 = (imm25 >> 12) & 0x3FF
    imm11 = (imm25 >> 1) & 0x7FF
    J1 = (~(I1 ^ S)) & 1
    J2 = (~(I2 ^ S)) & 1
    hw1 = 0xF000 | (S << 10) | imm10
    hw2 = 0x9000 | (J1 << 13) | (J2 << 11) | imm11
    return struct.pack("<HH", hw1, hw2)


def encode_thumb2_bl(src_addr: int, dst_addr: int) -> bytes:
    """Encode 32-bit Thumb-2 branch-with-link BL from src_addr to dst_addr."""
    diff = dst_addr - (src_addr + 4)
    if diff % 2 != 0 or not (-(1 << 24) <= diff < (1 << 24)):
        raise ValueError(f"BL out of range: {hex(src_addr)} -> {hex(dst_addr)} (diff={diff})")
    imm25 = diff & 0x1FFFFFF
    S = (imm25 >> 24) & 1
    I1 = (imm25 >> 23) & 1
    I2 = (imm25 >> 22) & 1
    imm10 = (imm25 >> 12) & 0x3FF
    imm11 = (imm25 >> 1) & 0x7FF
    J1 = (~(I1 ^ S)) & 1
    J2 = (~(I2 ^ S)) & 1
    hw1 = 0xF000 | (S << 10) | imm10
    hw2 = 0xD000 | (J1 << 13) | (J2 << 11) | imm11
    return struct.pack("<HH", hw1, hw2)


def verify_header(blob: bytes, label: str) -> tuple[int, int, int]:
    board_id, magic, c08, plen, btime, c14, c18, hcrc32 = struct.unpack_from("<IIIIIIII", blob, 0)
    calc_crc32 = zlib.crc32(blob[0x5C:]) & 0xFFFFFFFF
    padded = pad_512(blob)
    crc16 = crc16_kermit_swapped(padded)
    print(f"=== {label} ===")
    print(f"  file_size  = {len(blob)} (0x{len(blob):X})  padded_512 = 0x{len(padded):X}")
    print(f"  board_id   = 0x{board_id:08X}  magic = 0x{magic:08X}  payload_len = 0x{plen:X} (expect 0x{len(blob)-0x5C:X})")
    print(f"  CRC32      = 0x{hcrc32:08X} (calc 0x{calc_crc32:08X})  CRC16(cmd 0x0E/0x0B) = 0x{crc16:04X}")
    print(f"  SHA-256    = {hashlib.sha256(blob).hexdigest()}")
    assert len(blob) <= 0x3FDFF and len(padded) < 0x40000, f"Image exceeds Boot v1.0.0 strict < 0x40000 limit (padded=0x{len(padded):X})"
    assert board_id == 0x04050807, "board_id mismatch"
    assert magic == 0xA5A55A5A, "magic mismatch"
    assert plen == len(blob) - 0x5C, "payload_len mismatch"
    assert hcrc32 == calc_crc32, "CRC32 mismatch"
    return len(padded), crc16, calc_crc32


def compile_hook() -> tuple[bytes, bytes, dict[str, int]]:
    ld_script = f"""
MEMORY {{
    HOOK  (rx) : ORIGIN = 0x{HOOK_ADDR:08X}, LENGTH = 0x{HOOK_MAX_LEN:08X}
    UPPER (rx) : ORIGIN = 0x{UPPER_ADDR:08X}, LENGTH = 0x{UPPER_MAX_LEN:08X}
}}
SECTIONS {{
    .text.upper 0x{UPPER_ADDR:08X} : {{
        KEEP(*(.text.upper_raw_adc))
        KEEP(*(.text.upper_intent))
        KEEP(*(.text.upper_macro))
        *(.text.upper*)
        *(.rodata.upper*)
        . = ALIGN(4);
    }} > UPPER
    .text.cave 0x{HOOK_ADDR:08X} : {{
        KEEP(*(.text.hook_entry))
        KEEP(*(.text.hook_6kro))
        KEEP(*(.text.hook_intent))
        KEEP(*(.text.hook_rt_repress))
        KEEP(*(.text.hook_sr))
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    }} > HOOK
    .data : {{ *(.data*) }} > HOOK
    .bss  : {{ *(.bss*) *(COMMON) }} > HOOK
    /DISCARD/ : {{ *(.ARM.attributes) *(.comment) *(.note*) *(.ARM.exidx*) }}
}}
ASSERT(SIZEOF(.data) == 0, "Hook must have no .data")
ASSERT(SIZEOF(.bss)  == 0, "Hook must have no .bss")
"""
    with tempfile.TemporaryDirectory(prefix="mg75_patch_") as td:
        obj = os.path.join(td, "socd_hook.o")
        elf = os.path.join(td, "socd_hook.elf")
        raw_cave = os.path.join(td, "hook_cave.bin")
        raw_upper = os.path.join(td, "hook_upper.bin")
        lds = os.path.join(td, "hook.ld")
        with open(lds, "w") as f:
            f.write(ld_script)

        subprocess.run([
            CLANG,
            "--target=thumbv7em-none-eabi",
            "-mcpu=cortex-m4",
            "-mthumb",
            "-mfloat-abi=soft",
            "-Os",
            "-Wall", "-Wextra", "-Werror",
            "-ffreestanding", "-fno-builtin", "-fno-jump-tables",
            "-ffunction-sections", "-fdata-sections",
            "-c", HOOK_C, "-o", obj,
        ], check=True)

        subprocess.run([
            LLD,
            "-T", lds,
            "--gc-sections",
            "--defsym=stock_case8_resume=0x08051DB9",
            "--defsym=stock_label4=0x08051885",
            "--defsym=stock_6kro_pass2=0x080514D7",
            "--defsym=stock_intent_lt101=0x08053D89",
            "--defsym=stock_intent_maxdep=0x08053DBF",
            "--defsym=stock_rt_repress_resume=0x08054115",
            "--defsym=stock_sr_filter_off=0x08053B2D",
            "--defsym=stock_sr_filter_done=0x08053C2F",
            "--defsym=stock_sr_rt_off=0x08054051",
            "--defsym=stock_sr_rt_done=0x080540A3",
            "--defsym=stock_kb_do_yield=0x0805713F",
            "--defsym=stock_kb_skip_yield=0x08057171",
            "--defsym=stock_adc_1frame=0x08043145",
            "--defsym=stock_adc_4frame=0x080430B1",
            "--defsym=stock_cmd20_resume=0x080553B5",
            "--defsym=stock_cmd21_resume=0x08055B6D",
            "--defsym=stock_hid_send_reply=0x080565C7",
            "--defsym=stock_macro_alloc_res=0x08055AA9",
            "--defsym=stock_macro_c6_not_press=0x08051EB3",
            "--defsym=stock_macro_c6_done=0x08052925",
            "--defsym=stock_macro_tick_skip=0x08052C55",
            "--defsym=stock_emit_resume=0x0805318D",
            "-e", "hook_case8_entry",
            obj, "-o", elf,
        ], check=True)

        nm_out = subprocess.run([NM, "--defined-only", elf], capture_output=True, text=True, check=True)
        syms: dict[str, int] = {}
        for line in nm_out.stdout.splitlines():
            parts = line.split()
            if len(parts) >= 3:
                syms[parts[2]] = int(parts[0], 16) & ~1

        dis = subprocess.run([OBJDUMP, "-d", "--mcpu=cortex-m4", elf], capture_output=True, text=True, check=True)
        print("\n=== Compiled hook disassembly (llvm-objdump) ===")
        print(dis.stdout)

        subprocess.run([OBJCOPY, "--only-section=.text.cave", "-O", "binary", elf, raw_cave], check=True)
        subprocess.run([OBJCOPY, "--only-section=.text.upper", "-O", "binary", elf, raw_upper], check=True)
        with open(raw_cave, "rb") as f:
            cave_bytes = f.read()
        with open(raw_upper, "rb") as f:
            upper_bytes = f.read()

    # Check for any accidental FPU instructions in BOTH regions via Capstone
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_MCLASS)
    for region_name, base_addr, blob in (("HOOK_CAVE", HOOK_ADDR, cave_bytes), ("UPPER_FLASH", UPPER_ADDR, upper_bytes)):
        for ins in md.disasm(blob, base_addr):
            if ins.mnemonic.startswith("v"):
                raise RuntimeError(f"Unexpected FPU instruction in {region_name} at {hex(ins.address)}: {ins.mnemonic} {ins.op_str}")
    return cave_bytes, upper_bytes, syms


def check_orig(stock: bytes, addr: int, expected: bytes, name: str) -> int:
    off = addr - IMAGE_BASE
    got = stock[off : off + len(expected)]
    assert got == expected, f"Unexpected bytes at {name} ({hex(addr)}): got {got.hex()}, expected {expected.hex()}"
    return off


def main() -> int:
    stock = load_stock()

    assert len(stock) == 0x1FD98, f"Unexpected stock size {hex(len(stock))}"
    padded_sz, stock_crc16, _ = verify_header(stock, "Stock App V1.1.0")
    assert padded_sz == 0x1FE00 and stock_crc16 == 0x1E63, "Stock CRC16/size check failed!"

    # Verify original bytes at all patch sites
    case8_off       = check_orig(stock, CASE8_SITE,        CASE8_ORIG,        "CASE8")
    k6ro_off        = check_orig(stock, K6RO_SITE,         K6RO_ORIG,         "K6RO")
    rt_off          = check_orig(stock, RT_PENALTY_SITE,   RT_PENALTY_ORIG,   "RT_PENALTY")
    wipe_off        = check_orig(stock, WIPE_SITE,         WIPE_ORIG,         "WIPE")
    intent_off      = check_orig(stock, INTENT_SITE,       INTENT_ORIG,       "INTENT_4A")
    intent_noclr_off = check_orig(stock, INTENT_NOCLR_SITE, INTENT_NOCLR_ORIG, "INTENT_NOCLR")
    act1_off        = check_orig(stock, INTENT_ACT1_SITE,  INTENT_ACT1_ORIG,  "INTENT_ACT1")
    act2_off        = check_orig(stock, INTENT_ACT2_SITE,  INTENT_ACT2_ORIG,  "INTENT_ACT2")
    act3_off        = check_orig(stock, INTENT_ACT3_SITE,  INTENT_ACT3_ORIG,  "INTENT_ACT3")
    rt_repress_off  = check_orig(stock, RT_REPRESS_SITE,   RT_REPRESS_ORIG,   "RT_REPRESS")
    sr_filter_off   = check_orig(stock, SR_FILTER_SITE,    SR_FILTER_ORIG,    "SR_FILTER")
    sr_rt_off       = check_orig(stock, SR_RT_SITE,        SR_RT_ORIG,        "SR_RT")
    sr_rgb_off      = check_orig(stock, SR_RGB_SITE,       SR_RGB_ORIG,       "SR_RGB")
    sr_yield_off    = check_orig(stock, SR_YIELD_SITE,     SR_YIELD_ORIG,     "SR_YIELD")
    raw_adc_off     = check_orig(stock, RAW_ADC_SITE,      RAW_ADC_ORIG,      "RAW_ADC")
    msave_off       = check_orig(stock, MACRO_SAVE_SITE,   MACRO_SAVE_ORIG,   "MACRO_SAVE")
    mload_off       = check_orig(stock, MACRO_LOAD_SITE,   MACRO_LOAD_ORIG,   "MACRO_LOAD")
    mcmd20_off      = check_orig(stock, MACRO_CMD20_SITE,  MACRO_CMD20_ORIG,  "MACRO_CMD20")
    mcmd21_off      = check_orig(stock, MACRO_CMD21_SITE,  MACRO_CMD21_ORIG,  "MACRO_CMD21")
    malloc_off      = check_orig(stock, MACRO_ALLOC_SITE,  MACRO_ALLOC_ORIG,  "MACRO_ALLOC")
    mcase6_off      = check_orig(stock, MACRO_CASE6_SITE,  MACRO_CASE6_ORIG,  "MACRO_CASE6")
    mtick_off       = check_orig(stock, MACRO_TICK_SITE,   MACRO_TICK_ORIG,   "MACRO_TICK")
    emit_off        = check_orig(stock, EMIT_SITE,         EMIT_ORIG,         "EMIT")
    kpass_off       = check_orig(stock, KEYS_PASS_SITE,    KEYS_PASS_ORIG,    "KEYS_PASS")
    cmddef_off      = check_orig(stock, CMD_DEF_SITE,      CMD_DEF_ORIG,      "CMD_DEF")

    cave_bytes, upper_bytes, syms = compile_hook()
    case8_dst      = syms["hook_case8_entry"]
    k6ro_dst       = syms["hook_6kro_pass1_entry"]
    intent_dst     = syms["hook_intent_entry"]
    rt_repress_dst = syms["hook_rt_repress_entry"]
    sr_filter_dst  = syms["hook_sr_filter_entry"]
    sr_rt_dst      = syms["hook_sr_rt_entry"]
    sr_rgb_dst     = syms["hook_sr_rgb_tick"]
    sr_yield_dst   = syms["hook_sr_yield_entry"]
    raw_adc_dst    = syms["hook_raw_adc_entry"]
    mload_dst      = syms["hook_macro_load_c"]
    mcmd20_dst     = syms["hook_cmd20_entry"]
    mcmd21_dst     = syms["hook_cmd21_entry"]
    malloc_dst     = syms["hook_macro_alloc_entry"]
    mcase6_dst     = syms["hook_macro_case6_entry"]
    mtick_dst      = syms["hook_macro_tick_entry"]
    emit_dst       = syms["hook_emit_entry"]
    kpass_dst      = syms["hook_keys_pass_c"]
    cmddef_dst     = syms["hook_cmd_default_c"]
    assert case8_dst == HOOK_ADDR, f"Expected hook_case8_entry at {hex(HOOK_ADDR)}, got {hex(case8_dst)}"
    assert raw_adc_dst == UPPER_ADDR, f"Expected hook_raw_adc_entry at {hex(UPPER_ADDR)}, got {hex(raw_adc_dst)}"
    print(
        f"HOOK_CAVE size:   {len(cave_bytes)} bytes "
        f"(0x{HOOK_ADDR:08X}..0x{HOOK_ADDR+len(cave_bytes):08X}, "
        f"{HOOK_MAX_LEN - len(cave_bytes)} bytes free before 0x08041000)"
    )
    print(
        f"UPPER_FLASH size: {len(upper_bytes)} bytes "
        f"(0x{UPPER_ADDR:08X}..0x{UPPER_ADDR+len(upper_bytes):08X}, "
        f"{UPPER_MAX_LEN - len(upper_bytes)} bytes free before 0x0807FE00)"
    )
    for name, val in (
        ("hook_case8_entry",       case8_dst),
        ("hook_6kro_pass1_entry",  k6ro_dst),
        ("hook_intent_entry",      intent_dst),
        ("hook_rt_repress_entry",  rt_repress_dst),
        ("hook_sr_filter_entry",   sr_filter_dst),
        ("hook_sr_rt_entry",       sr_rt_dst),
        ("hook_sr_rgb_tick",       sr_rgb_dst),
        ("hook_sr_yield_entry",    sr_yield_dst),
        ("hook_raw_adc_entry",     raw_adc_dst),
        ("hook_macro_load_c",      mload_dst),
        ("hook_cmd20_entry",       mcmd20_dst),
        ("hook_cmd21_entry",       mcmd21_dst),
        ("hook_macro_alloc_entry", malloc_dst),
        ("hook_macro_case6_entry", mcase6_dst),
        ("hook_macro_tick_entry",  mtick_dst),
        ("hook_emit_entry",        emit_dst),
        ("hook_keys_pass_c",       kpass_dst),
        ("hook_cmd_default_c",     cmddef_dst),
        ("intent_eval_c",          syms["intent_eval_c"]),
    ):
        print(f"  {name:<24s} = 0x{val:08X}")
    assert len(cave_bytes) <= HOOK_MAX_LEN, "Hook exceeds 0x08040100..0x08040FFF cave!"
    assert len(upper_bytes) <= UPPER_MAX_LEN, "Upper hooks exceed 0x0805FD98..0x0807FDFF!"

    hook_off = HOOK_ADDR - IMAGE_BASE
    assert all(b == 0xFF for b in stock[hook_off : hook_off + len(cave_bytes)]), "Target cave is not 0xFF!"
    assert stock[VER_STR_OFF : VER_STR_OFF + 10] == b"App V1.1.0", "Unexpected version string!"

    # Build expanded patched image (stock 0x1FD98 + UPPER_FLASH @ 0x0805FD98)
    patched = bytearray(stock)
    patched[case8_off : case8_off + 6]               = encode_thumb2_bw(CASE8_SITE, case8_dst) + b"\x00\xbf"
    patched[k6ro_off : k6ro_off + 6]                 = encode_thumb2_bw(K6RO_SITE, k6ro_dst) + b"\x00\xbf"
    patched[rt_off : rt_off + 4]                     = RT_PENALTY_PATCH
    patched[wipe_off : wipe_off + 4]                 = WIPE_PATCH
    patched[intent_off : intent_off + 4]             = encode_thumb2_bw(INTENT_SITE, intent_dst)
    patched[intent_noclr_off : intent_noclr_off + 4] = INTENT_NOCLR_PATCH
    patched[act1_off : act1_off + 6]                 = INTENT_ACT1_PATCH
    patched[act2_off : act2_off + 2]                 = INTENT_ACT2_PATCH
    patched[act3_off : act3_off + 6]                 = INTENT_ACT3_PATCH
    patched[rt_repress_off : rt_repress_off + 6]     = encode_thumb2_bw(RT_REPRESS_SITE, rt_repress_dst) + b"\x00\xbf"
    patched[sr_filter_off : sr_filter_off + 6]       = encode_thumb2_bw(SR_FILTER_SITE, sr_filter_dst) + b"\x00\xbf"
    patched[sr_rt_off : sr_rt_off + 6]               = encode_thumb2_bw(SR_RT_SITE, sr_rt_dst) + b"\x00\xbf"
    patched[sr_rgb_off : sr_rgb_off + 4]             = encode_thumb2_bl(SR_RGB_SITE, sr_rgb_dst)
    patched[sr_yield_off : sr_yield_off + 8]         = encode_thumb2_bw(SR_YIELD_SITE, sr_yield_dst) + b"\x00\xbf\x00\xbf"
    patched[raw_adc_off : raw_adc_off + 8]           = encode_thumb2_bw(RAW_ADC_SITE, raw_adc_dst) + b"\x00\xbf\x00\xbf"
    patched[msave_off : msave_off + 4]               = MACRO_SAVE_PATCH
    patched[mload_off : mload_off + 6]               = encode_thumb2_bw(MACRO_LOAD_SITE, mload_dst) + b"\x00\xbf"
    patched[mcmd20_off : mcmd20_off + 6]             = encode_thumb2_bw(MACRO_CMD20_SITE, mcmd20_dst) + b"\x00\xbf"
    patched[mcmd21_off : mcmd21_off + 8]             = encode_thumb2_bw(MACRO_CMD21_SITE, mcmd21_dst) + b"\x00\xbf\x00\xbf"
    patched[malloc_off : malloc_off + 8]             = encode_thumb2_bw(MACRO_ALLOC_SITE, malloc_dst) + b"\x00\xbf\x00\xbf"
    patched[mcase6_off : mcase6_off + 8]             = encode_thumb2_bw(MACRO_CASE6_SITE, mcase6_dst) + b"\x00\xbf\x00\xbf"
    patched[mtick_off : mtick_off + 4]               = encode_thumb2_bw(MACRO_TICK_SITE, mtick_dst)
    patched[emit_off : emit_off + 4]                 = encode_thumb2_bw(EMIT_SITE, emit_dst)
    patched[kpass_off : kpass_off + 4]               = encode_thumb2_bl(KEYS_PASS_SITE, kpass_dst)
    patched[cmddef_off : cmddef_off + 4]             = encode_thumb2_bl(CMD_DEF_SITE, cmddef_dst)
    patched[hook_off : hook_off + len(cave_bytes)]   = cave_bytes
    assert stock[VER_STR_OFF + 10 : VER_STR_OFF + 12] == b"\0\0", "No room for 2-digit version!"
    patched[VER_STR_OFF : VER_STR_OFF + len(VER_STRING)] = VER_STRING
    patched.extend(upper_bytes)
    assert len(patched) == (UPPER_ADDR - IMAGE_BASE) + len(upper_bytes)

    # Update header payload_len (+0x0C) and CRC32 (+0x1C)
    new_plen = len(patched) - 0x5C
    new_crc32 = zlib.crc32(patched[0x5C:]) & 0xFFFFFFFF
    struct.pack_into("<I", patched, 0x0C, new_plen)
    struct.pack_into("<I", patched, 0x1C, new_crc32)

    os.makedirs(PATCHED_DIR, exist_ok=True)
    with open(PATCHED_BIN, "wb") as f:
        f.write(patched)

    _, patched_crc16, _ = verify_header(bytes(patched), f"Patched {VER_STRING.rstrip(bytes(1)).decode()} -> {os.path.basename(PATCHED_BIN)}")
    print(f"  Bootloader verify line -> crc is: 0x{(patched_crc16 >> 8) & 0xFF:02x} 0x{patched_crc16 & 0xFF:02x}")

    # Verify all patch sites with Capstone
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_MCLASS)
    for label, addr, off, span in (
        ("Patch #1: sub_8051800 case 8",        CASE8_SITE,        case8_off,        12),
        ("Patch #2: sub_8051344 6KRO Pass 1",   K6RO_SITE,         k6ro_off,         12),
        ("Patch #3: sub_8053978 RT penalty",    RT_PENALTY_SITE,   rt_off,           10),
        ("Patch #4A: sub_8053978 Intent hook",  INTENT_SITE,       intent_off,       12),
        ("Patch #4A2: sub_8053978 no-clear",    INTENT_NOCLR_SITE, intent_noclr_off, 8),
        ("Patch #4B: sub_8053978 Intent act",   INTENT_ACT1_SITE,  act1_off,         30),
        ("Patch #4C: sub_8053978 RT re-press",  RT_REPRESS_SITE,   rt_repress_off,   12),
        ("Patch #5A: sub_8053978 SR filter",    SR_FILTER_SITE,    sr_filter_off,    12),
        ("Patch #5B: sub_8053978 SR RT gate",   SR_RT_SITE,        sr_rt_off,        12),
        ("Patch #5C: sub_804BF10 SR RGB tick",  SR_RGB_SITE,       sr_rgb_off,       10),
        ("Patch #5D: KB loop SR SysTick yld",   SR_YIELD_SITE,     sr_yield_off,     14),
        ("Patch #6:  sub_804309C 1-frame ADC",  RAW_ADC_SITE,      raw_adc_off,      12),
        ("Patch #7A: sub_804BE10 8KB save",     MACRO_SAVE_SITE,   msave_off,        8),
        ("Patch #7B: sub_804BDE0 8KB load",     MACRO_LOAD_SITE,   mload_off,        10),
        ("Patch #7C: cmd 0x20 direct slot",     MACRO_CMD20_SITE,  mcmd20_off,       10),
        ("Patch #7D: cmd 0x21 direct slot",     MACRO_CMD21_SITE,  mcmd21_off,       12),
        ("Patch #7E: cmd 0x23 chain alloc",     MACRO_ALLOC_SITE,  malloc_off,       12),
        ("Patch #7F: sub_8051800 macro press",  MACRO_CASE6_SITE,  mcase6_off,       12),
        ("Patch #7G: sub_8051800 macro tick",   MACRO_TICK_SITE,   mtick_off,        10),
        ("Patch #8A: sub_8053188 emit entry",   EMIT_SITE,         emit_off,         10),
        ("Patch #8B: sub_8051344 keys pass BL", KEYS_PASS_SITE,    kpass_off,        8),
        ("Patch #8D: hid_loop default BL",      CMD_DEF_SITE,      cmddef_off,       8),
        ("Patch #9:  cmd 0x0A no settings wipe", WIPE_SITE,        wipe_off,         8),
    ):
        print(f"\n=== {label} (Capstone @ 0x{addr:08X}) ===")
        insns = list(md.disasm(bytes(patched[off : off + span]), addr))
        for ins in insns:
            print(f"  0x{ins.address:08X}: {ins.bytes.hex():<10s} {ins.mnemonic} {ins.op_str}")
        if addr == RT_PENALTY_SITE:
            assert insns[0].mnemonic == "movs.w" and insns[0].op_str == "r0, #0"
        elif addr == INTENT_ACT1_SITE:
            assert insns[0].mnemonic == "tst.w" and insns[0].op_str == "r3, #0x10", f"Bad 4B: {insns[0].mnemonic} {insns[0].op_str}"
            assert insns[4].mnemonic == "it" and insns[4].op_str == "ne", f"Bad 4B IT: {insns[4].mnemonic} {insns[4].op_str}"
        elif addr == SR_RGB_SITE:
            assert insns[0].mnemonic == "bl" and insns[0].op_str == f"#0x{sr_rgb_dst:x}", f"Bad 5C BL: {insns[0].mnemonic} {insns[0].op_str}"
        elif addr == KEYS_PASS_SITE:
            assert insns[0].mnemonic == "bl" and insns[0].op_str == f"#0x{kpass_dst:x}", f"Bad 8B BL: {insns[0].op_str}"
        elif addr == WIPE_SITE:
            assert [i.mnemonic for i in insns[:3]] == ["nop", "nop", "adr"], f"Bad #9: {[i.mnemonic for i in insns]}"
        elif addr == CMD_DEF_SITE:
            assert insns[0].mnemonic == "bl" and insns[0].op_str == f"#0x{cmddef_dst:x}", f"Bad 8D BL: {insns[0].op_str}"
        elif addr == MACRO_SAVE_SITE:
            assert insns[0].mnemonic == "cmp.w" and insns[0].op_str == "r6, #0x2000", f"Bad 7A: {insns[0].mnemonic} {insns[0].op_str}"

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
