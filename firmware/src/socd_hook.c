/*
 * Custom firmware hooks for IROK MG75 PRO (App V1.1.11; per-hook history below)
 *
 * App V1.1.11 changes (no new patch sites):
 *   - Macro voices send the explicit release (state 0x0B) for media 0x1xxx / mouse 0x7xxx codes
 *     at their UP event, at iteration end, and when a voice stops / is evicted / is cancelled by
 *     EXCLUSIVE (macro_release_sticky / macro_release_held). Profile load clears the lists.
 *   - SOCD submode 4: when both keys are at/below their own act_um, RT state is ignored and
 *     the deepest key wins (existing hysteresis / bottom-out rules).
 *   - "RT below actuation only" per-key flag = sel 5 + 2000 (Hook #4C, SEL5_RTBELOW_BASE).
 *   - cmd 0x1E: Intent / rt_fast entries report the speed of the confirming check (TDEC_BASE).
 *
 * Dual-region linker layout:
 *   - HOOK_CAVE   (0x08040100..0x08040FFF, 3,840 B): Hooks #1-#5 (SOCD, 6KRO, Intent, Super-Responsive)
 *   - UPPER_FLASH (0x0805FD98..0x0807FDFF, 131,176 B): Hooks #6-#7 (1-Frame Raw ADC, Upgraded Macro Engine)
 *
 * Hook #1 (sub_8051800 case 8 @ 0x08051DB2 -> hook_case8_entry):
 *   Depth-Priority + Fixed or Randomized Micro-Overlap SOCD (submode == 4),
 *   including randomized micro-overlap on RT winner-release swaps.
 *   Host configuration via stock cmd 0x2C (KeyType 8, zero protocol changes):
 *     - payload[8]   (+0xB54 low byte)  = 4  -> enable Depth-Priority + Micro-Overlap
 *                                       0..3 -> untouched stock SOCD modes
 *     - payload[9]   (+0xC50 u16)       = ov_min in 125 us ticks (0..255 => 0..31.875 ms)
 *     - payload[7]   (+0xB54 high byte = flags):
 *         bit 0     : 1 = custom keycodes (+0x95C / +0xA58), 0 = layer-0 keymap (0x20000698)
 *         bit 1     : 0 = Last-to-Bottom wins when both bottomed (locked, no depth jitter)
 *                     1 = Both-at-Bottom emits both keys (neutral cancel)
 *         bits 7..2 : depth hysteresis in 10 um steps (0 => default 10 = 100 um = 0.10 mm)
 *     - payload[3..4] (+0x95C u16, when flags bit 0 == 0):
 *         low byte  : ov_max in 125 us ticks (0..255). If <= ov_min, fixed overlap = ov_min.
 *                     If > ov_min, freshly randomized in [ov_min, ov_max] on every winner flip.
 *         high byte : rand_dist (0 = symmetric triangular/bell human-like, 1 = flat uniform)
 *
 * Hook #2 (sub_8051344 Pass 1 @ 0x0805147A -> hook_6kro_pass1_entry):
 *   Preserves prev_6kro[0..5] slot ordering for still-held keys instead of rebuilding in
 *   matrix-scan order, eliminating the ~0.23-0.37 ms redundant re-ordered EP 0x81 report.
 *
 * Patch #3 (sub_8053978 @ 0x080540E2):
 *   MOVS.W R0, #0 removes hidden +0.10 mm / 0.16 mm fast-press bottom-out RT penalty.
 *
 * Hook #4 (sub_8053978 @ 0x08053D50 -> hook_intent_entry, 0x08053FA2 inline, 0x0805410E -> hook_rt_repress_entry):
 *   Velocity-Based Intent Trigger ("Keyboard UltraClick") using zero-IIR-lag raw Hall ADC
 *   (0x20000360) and a 2-bucket sliding-window velocity tracker in reclaimed SRAM
 *   (0x200097C4 + 0x200099BC, zero other xrefs).
 *   Flash-persisted per-key config via stock cmd 0x23 selectors 5, 6, 7 (all strictly inside
 *   [5..3500] so stock sub_804AFD8 boot validation preserves them across power cycles!):
 *     - sel 7 (+0x5EA): d_min_um in [50..2000] (0.05..2.00 mm); stock default 3000 = OFF
 *     - sel 6 (+0x4EE): 2000 + v_thresh_mm_s in [2005..3500] (5..1500 mm/s); stock 2000 = OFF
 *     - sel 5 (+0x3F2): rt_fast_press_um in [20..999] (optional fast RT re-press); stock 1000 = OFF
 *
 * Hook #5 (App V1.1.7/V1.1.8 Super-Responsive Mode, gated on cmd 0x18 r[41] bit 4 -> 0x2000E748 & 0x10):
 *   - Site 5A (0x08053B26 -> hook_sr_filter_entry): bypasses stock <0.50 mm 1/8 directional choke
 *     and replaces dual cascaded 1/8 IIR (~14 scans lag) with a zero-bias 1-stage 1/2 EMA (~1 scan
 *     lag) while keeping the 4-frame DMA average (~11 um p2p noise, no extra deadzone needed).
 *   - Site 5B (0x0805404A -> hook_sr_rt_entry): bypasses RT v67 1/256 +/-70 um deadband and the
 *     buggy global-index 30-sample moving average sub_8043880 (v68 = 16*v13, keeping stock +/-20 um
 *     hysteresis guard), saving ~1.0-2.5 ms on RT releases & re-presses.
 *   - Site 5C (0x0804C352 -> BL hook_sr_rgb_tick): freezes dynamic RGB animation ticks while
 *     immediately rendering once on any color/brightness/mode/LED config change OR live FN-layer
 *     (0x20004A00) / Caps+Win-Lock (0x20001614) indicator change (16 ms idle check, zero SPI churn).
 *   - Site 5D (0x08057136 -> hook_sr_yield_entry): throttles KB thread's per-loop 16.67 us
 *     SysTick yield to 1-in-16 passes (cutting ~20-25 us/scan overhead while keeping RGB/cal alive).
 *
 * Hook #6 (App V1.1.9 Optional 1-Frame Raw Hall ADC Toggle @ 0x080430A8 -> hook_raw_adc_entry):
 *   Gated on cmd 0x18 r[41] bit 5 (0x2000E748 & 0x20; default OFF = 4-frame DMA average).
 *   When ON (or Analog Watchdog 0x20009C8D & 2 is active), routes sub_804309C to stock's 1-frame
 *   raw DMA copy without mutating 0x20009C8D, keeping Analog Watchdog & 4-frame ring buffer intact.
 *
 * Hook #7 (App V1.1.9 Upgraded Macro Engine — clean HID only, zero mouse-delta injection):
 *   - 7A/7B (sub_804BE10 @ 0x0804BE36 & sub_804BDE0 @ 0x0804BDE0): persist all 16 macro slots
 *     (0x2000 B = 8 KB) into each profile's existing 8 KB macro flash page (0x20000140), cleanly
 *     zero-initializing any erased 0xFFFFFFFF half-block/slots on upgrade from V1.1.0..V1.1.8.
 *   - 7C (cmd 0x20 @ 0x080553AE): direct slot read/write when pkt[6] == (0x80 | slot) (0..15);
 *     stock pkt[6] == 0/1 staging behavior 100% preserved.
 *   - 7D (cmd 0x21 @ 0x08055B64): direct slot header read (rw=0), header write + flash save (rw=1),
 *     and explicit key-to-slot bind (rw=2) when hid == (0xF0 | slot) (0..15); stock hid < 0xF0 untouched.
 *   - 7E (cmd 0x23 sel 8 @ 0x08055AA0): auto-allocator protects slots referenced by CHAIN_NEXT links.
 *   - 7F/7G (sub_8051800 @ 0x08051C7C & 0x08052A74): 4-voice concurrent macro playback inside
 *     reclaimed 128 B 0x20009AC8 (up to 14 held keys/voice), per-event 125 us sub-ms timing (evt bit 28),
 *     native PRNG randomized wait ranges min..max (evt bit 29, bit 30 triangular/uniform), leading evt[0]
 *     delay support, multi-slot chaining (>84 up to 1,344 events via hdr0[31:24] bit 0 + bits 7..4 next_slot),
 *     125 us loop-gap flag (hdr0[31:24] bit 1), optional EXCLUSIVE flag (hdr0[31:24] bit 2), and OOB step-83 fix.
 */
#include <stdint.h>

/* Firmware SRAM & ROM addresses (App V1.1.0 @ 0x08040000) */
#define RNG_SEED_ADDR     0x20000004u  /* Stock LCG state (sub_80413E8) */
#define RAW_ADC_BASE      0x20000360u  /* Live raw Hall ADC per key (stride 0x2A u16) */
#define CFG_BASE          0x200004A0u  /* Per-key config base (stride 0x2A u16) */
#define LAYER0_BASE       0x20000698u  /* Layer-0 keymap (CFG_BASE + 0x1F8, stride 0x2A u16) */
#define POLL_FLAGS_ADDR   0x20001616u  /* u16 bitmask; |= 8 forces 8 kHz scan next tick */
#define PRESS_STATE_BASE  0x20007CC2u  /* Actuation state (0x20007C44 + 0x7E, stride 0x15 u8) */
#define DEPTH_1UM_BASE    0x200092BEu  /* Live 1 um calibrated travel (0x20007D84 + 0x153A, stride 0x2A u16) */
#define ACT_UM_BASE       0x2000807Au  /* Per-key actuation point (0x20007D84 + 0x2F6, stride 0x2A u16) */
#define SWTYPE_BASE       0x200096C8u  /* Per-key switch type index (0x20007D84 + 0x1944, stride 0x2A u16) */
#define INTENT_HIST_BASE  0x200097C4u  /* Reclaimed 504 B (6x21 u32): [31:24]=t_bkt, [23:12]=d_cur, [11:0]=d_prev */
#define TRAVEL_LUT_ROM    0x080596E0u  /* word_80596E0: 1024-entry u16 travel LUT per switch type */

/* Super-Responsive Mode (App V1.1.7) state in unused matrix slots (5,19) & (5,20) of INTENT_HIST_BASE */
#define GLOBAL_BITMAP_ADDR 0x2000E748u /* cmd 0x18 r[41]: bit0=LED, bit1=dir, bit4=Super-Responsive */
#define RGB_CFG_BASE_ADDR  0x2000E724u /* cmd 0x18 RGB color/mode/speed/brightness block (10 x u32) */
#define LED_FLAGS_ADDR     0x20001614u /* u8 : Caps Lock / Win-Lock indicator flags (sub_80506E4) */
#define ACTIVE_FN_ADDR     0x20004A00u /* u16: active FN layer (0 / 0xF001 / 0xF002 / 0xF003) */
#define SR_RGB_SIG_ADDR    0x200099B4u /* u32: last rendered RGB config hash (slot 5,19 = 0xFFFF unused) */
#define SR_RGB_FROZEN_ADDR 0x200099B8u /* u8 : 1 = static RGB rendered & frozen (slot 5,20 = 0xFFFF unused) */
#define SR_YIELD_CNT_ADDR  0x200099B9u /* u8 : KB loop yield divider counter (slot 5,20 = 0xFFFF unused) */

/* 6KRO / NKRO report buffers used in sub_8051344 */
#define CUR_KEYS_ADDR     0x20009BCCu  /* Active keycodes list (0..0x68 bytes) */
#define PREV_6KRO_ADDR    0x20009C94u  /* Previous 6KRO 6-byte keycode array */
#define PREV_NKRO_ADDR    0x20009C9Au  /* Previous NKRO 19-byte bitmap */
#define NEW_6KRO_ADDR     0x20009B66u  /* Current 6KRO 6-byte keycode array */
#define NEW_NKRO_ADDR     0x20009B6Du  /* Current NKRO 19-byte bitmap */

/* Unused-by-submode-4 stock SOCD runtime SRAM (zero refs outside sub_8051800) */
#define PREV_BOT_BM       0x2000DFB8u  /* 6 x u32 bitmask: latched bottom-out state per key */
#define OV_ACTIVE_BM      0x2000E1E0u  /* 6 x u32 bitmask: active micro-overlap tail per key */
#define WINNER_BASE       0x2000E210u  /* 6 x 21 u16: pair winner (indexed by coordA: 0=none,1=A,2=B) */
#define OV_START_BASE     0x2000E30Cu  /* 6 x 21 u32: overlap start tick (125 us from sub_8042BCC) */
#define OV_DUR_BASE       0x2000E504u  /* 6 x 21 u32: overlap target duration (125 us ticks) */

#define BOT_ENTER_UM      100u         /* Enter bottom zone within 0.10 mm of max travel */
#define BOT_EXIT_UM       200u         /* Exit bottom zone only when > 0.20 mm above bottom */

/* Intent Trigger per-key meta byte bits (stored in reclaimed 0x200099BC, bit 0 always 0) */
#define META_INIT_BIT     0x08u
#define META_ACT_BIT      0x10u        /* Forces actuation / RT entry at 0x08053FA2 */
#define META_FAST_RT_BIT  0x20u        /* Tightens RT re-press threshold at 0x0805410E */
#define META_LATCH_BIT    0x40u        /* Fixed-mode (non-RT) hold latch until < d_min - 50 um */

/* App V1.1.11 "RT below actuation only" per-key flag, folded into sel 5 (+0x3F2) so it persists
 * with the profile and stays inside the stock boot validator range [5..3500]:
 *   sel5   20..999  : rt_fast = sel5,        flag OFF   (V1.1.6+ meaning, unchanged)
 *   sel5 1000..1999 : rt_fast OFF,           flag OFF   (1000 = stock default)
 *   sel5 2020..2999 : rt_fast = sel5 - 2000, flag ON
 *   sel5 3000       : rt_fast OFF,           flag ON    (2000..2019 / 3001..3500 also = ON, rt_fast OFF) */
#define SEL5_RTBELOW_BASE 2000u

/* Firmware functions (Thumb bit set) */
typedef uint32_t (*fn_get_tick_8khz_t)(void);
typedef void (*fn_emit_key_t)(uint32_t row, uint32_t col, uint32_t layer_active,
                              uint32_t keycode, uint32_t state, uint8_t *mod_ptr);
typedef uint32_t (*fn_nkro_test_t)(uint32_t prev_nkro_addr, uint32_t keycode);
typedef void (*fn_nkro_set_t)(uint32_t new_nkro_addr, uint32_t keycode);
typedef uint32_t (*fn_rgb_tick_t)(void);
typedef void (*fn_default_reply_t)(uint8_t *pkt, uint32_t cmd);
typedef uint8_t (*fn_calc_chk_t)(uint8_t *pkt);

#define FN_GET_TICK_8KHZ  ((fn_get_tick_8khz_t)0x08042BCDu)
#define FN_EMIT_KEY       ((fn_emit_key_t)0x08053189u)
#define FN_NKRO_TEST      ((fn_nkro_test_t)0x080537F9u)
#define FN_NKRO_SET       ((fn_nkro_set_t)0x080537D9u)
#define FN_RGB_TICK       ((fn_rgb_tick_t)0x08047735u)
#define FN_CALC_CHK       ((fn_calc_chk_t)0x08049671u)
typedef void (*fn_macro_save_t)(uint32_t sram_addr);
typedef uint32_t (*fn_find_coord_t)(uint32_t keymap_rom, uint32_t unused, uint32_t kc16);
#define FN_MACRO_SAVE     ((fn_macro_save_t)0x0804BE11u)
#define FN_FIND_COORD     ((fn_find_coord_t)0x08053685u)

/* Macro engine SRAM & ROM constants (App V1.1.9) */
#define MACRO_FLASH_PTR   0x20000140u  /* u32: active profile's 8 KB macro flash page */
#define MACRO_SRAM_BASE   0x2000A834u  /* 16 x 512 B = 0x2000 B macro slots in SRAM */
#define MACRO_RUN_BM      0x2000A5A4u  /* 6 x u32 bitmask: macro running step phase */
#define MACRO_TGL_BM      0x2000A5BCu  /* 6 x u32 bitmask: macro Mode-1 toggle-stop request */
#define MACRO_VOICES_BASE 0x20009AC8u  /* Reclaimed 128 B = 4 x 32 B concurrent macro voices */
#define MACRO_CFG_FLAGS   0x20009AC0u  /* u32: |= 0x20000 triggers deferred config flash save */
#define HID_TO_KC_ROM     0x08058B58u  /* word_8058B58: HID usage -> internal 16-bit keycode */
#define LAYER0_ROM        0x0805F720u  /* aAbcdefl: stock layer-0 matrix keycode table */

#define MACRO_MAX_VOICES  4u
#define MACRO_MAX_HELD    14u
#define MACRO_SLOTS       16u
#define MACRO_EVENTS_SLOT 84u

/* App V1.1.10 layer macro keycodes: 0xF600 | slot in any layer map (cmd 0x23 sel 0..3) */
#define LMACRO_KC_BASE    0xF600u
#define LMACRO_OWNER_BIT  0x80u        /* voice owner = (row*21+col+1) | 0x80 for layer-macro voices */
#define FN_SUB_8051800    0x08051801u  /* stock per-key report pass (Thumb) */
#define FN_SUB_8049284    0x08049285u  /* stock unknown-cmd reply (Thumb) */

/* Macro hdr0[31:24] (cmd 0x21 p[3]) flag bits */
#define MHDR_CHAIN_NEXT   0x01u        /* Continue into next_slot = (flags >> 4) & 0xF after step 83 */
#define MHDR_GAP_125US    0x02u        /* loop_interval (hdr1[23:0]) in 125 us ticks instead of ms */
#define MHDR_EXCLUSIVE    0x04u        /* Starting this macro stops all other running macro voices */

/* Macro evt[31:24] per-event flag bits (low nibble: 1=DOWN, 8=UP) */
#define MEVT_SUBMS_BIT    0x10u        /* Delay payload in 125 us ticks instead of 1 ms */
#define MEVT_RAND_BIT     0x20u        /* Delay payload = (span_12 << 12) | min_12 */
#define MEVT_UNIFORM_BIT  0x40u        /* With MEVT_RAND_BIT: 0=triangular/bell, 1=flat uniform */

static inline uint32_t irq_save_disable(void) {
    uint32_t primask;
    __asm__ volatile ("mrs %0, primask\n\tcpsid i" : "=r"(primask) :: "memory");
    return primask;
}

static inline void irq_restore(uint32_t primask) {
    __asm__ volatile ("msr primask, %0" :: "r"(primask) : "memory");
}

static inline uint16_t read_u16(uint32_t addr) {
    return *(volatile uint16_t *)addr;
}

static inline uint8_t read_u8(uint32_t addr) {
    return *(volatile uint8_t *)addr;
}

static inline uint32_t read_u32(uint32_t addr) {
    return *(volatile uint32_t *)addr;
}

static inline void write_u8(uint32_t addr, uint8_t v) {
    *(volatile uint8_t *)addr = v;
}

static inline void write_u16(uint32_t addr, uint16_t v) {
    *(volatile uint16_t *)addr = v;
}

static inline void write_u32(uint32_t addr, uint32_t v) {
    *(volatile uint32_t *)addr = v;
}

static inline uint32_t bm_get(uint32_t base, uint32_t r, uint32_t c) {
    return (read_u32(base + (r << 2)) >> c) & 1u;
}

__attribute__((noinline))
static void bm_set(uint32_t base, uint32_t r, uint32_t c, uint32_t v) {
    uint32_t addr = base + (r << 2);
    uint32_t cur = read_u32(addr);
    if (v)
        cur |= (1u << c);
    else
        cur &= ~(1u << c);
    write_u32(addr, cur);
}

/* Schmitt-trigger bottom-out detector: enter at max-100 um, stay latched until < max-200 um */
__attribute__((noinline))
static uint32_t eval_bottomed(uint32_t r, uint32_t c, uint32_t depth_um, uint32_t was_bot) {
    uint32_t off = r * 0x2Au + (c << 1);
    uint32_t sw = read_u16(SWTYPE_BASE + off) & 7u;
    uint32_t max_um = read_u16(TRAVEL_LUT_ROM + (sw << 11) + 0x7FEu);
    uint32_t margin = was_bot ? BOT_EXIT_UM : BOT_ENTER_UM;
    return (max_um > margin) && (depth_um >= (max_um - margin));
}

/* Advance 32-bit LCG (same constants as stock sub_80413E8) and return full-period upper 16 bits */
static inline uint32_t lcg_step_u16(uint32_t *state_ptr) {
    uint32_t s = (*state_ptr) * 0x41C64E6Du + 0x3039u;
    *state_ptr = s;
    return (s >> 16) & 0xFFFFu;
}

/*
 * Pick micro-overlap duration in 125 us ticks:
 *   - ov_max <= ov_min : fixed ov_min (100% compatible with V1.1.3)
 *   - ov_max >  ov_min : entropy-mixed PRNG in [ov_min, ov_max] inclusive
 *       rand_dist == 0 : symmetric triangular (human-like bell peaking at midpoint)
 *       rand_dist == 1 : flat uniform
 * Must be called inside PRIMASK-disabled critical section (updates RNG_SEED_ADDR).
 */
__attribute__((noinline))
static uint32_t pick_overlap_ticks(uint32_t ov_min, uint32_t ov_max,
                                   uint32_t rand_dist, uint32_t entropy) {
    if (ov_max <= ov_min) {
        return ov_min;
    }
    uint32_t span = ov_max - ov_min;
    uint32_t mod = span + 1u;
    uint32_t s = read_u32(RNG_SEED_ADDR) ^ entropy;
    (void)lcg_step_u16(&s); /* mix entropy into upper bits */

    uint32_t offset;
    if (rand_dist == 1u) {
        offset = lcg_step_u16(&s) % mod;
    } else {
        uint32_t u1 = lcg_step_u16(&s) % mod;
        uint32_t u2 = lcg_step_u16(&s) % mod;
        uint32_t rbit = lcg_step_u16(&s) & 1u;
        offset = (u1 + u2 + rbit) >> 1;
    }
    write_u32(RNG_SEED_ADDR, s);
    return ov_min + offset;
}

typedef struct {
    uint32_t ov_min;
    uint32_t ov_max;
    uint32_t rand_dist;
    uint32_t offA16;
    uint32_t offB16;
    uint32_t depthA;
    uint32_t depthB;
} socd_ov_ctx_t;

__attribute__((noinline))
static uint32_t start_overlap_tail(uint32_t rL, uint32_t cL, uint32_t offL32,
                                   uint32_t now, const socd_ov_ctx_t *ctx) {
    uint32_t entropy = now
        ^ ((uint32_t)read_u16(RAW_ADC_BASE + ctx->offA16) << 7)
        ^ ((uint32_t)read_u16(RAW_ADC_BASE + ctx->offB16) << 19)
        ^ (ctx->depthA << 3)
        ^ (ctx->depthB << 15);
    uint32_t ov_ticks = pick_overlap_ticks(ctx->ov_min, ctx->ov_max, ctx->rand_dist, entropy);
    if (ov_ticks != 0u) {
        bm_set(OV_ACTIVE_BM, rL, cL, 1u);
        write_u32(OV_START_BASE + offL32, now);
        write_u32(OV_DUR_BASE   + offL32, ov_ticks);
        return 1u;
    }
    bm_set(OV_ACTIVE_BM, rL, cL, 0u);
    return 0u;
}

/*
 * Factored single-key-physically-down handler (used symmetrically for A-only and B-only).
 * Returns 1 if the released opposite key (L) must still be emitted via micro-overlap tail.
 */
__attribute__((noinline))
static uint32_t handle_single_down(uint32_t winner_addr, uint32_t new_w, uint32_t prev_sole_w,
                                   uint32_t rW, uint32_t cW, uint32_t botW,
                                   uint32_t rL, uint32_t cL, uint32_t offL32,
                                   uint32_t from_both_cancel, const socd_ov_ctx_t *ctx) {
    uint32_t old_w = read_u16(winner_addr);
    uint32_t had_ovW = bm_get(OV_ACTIVE_BM, rW, cW);
    bm_set(OV_ACTIVE_BM, rW, cW, 0u);
    bm_set(PREV_BOT_BM,  rW, cW, botW);
    bm_set(PREV_BOT_BM,  rL, cL, 0u);
    write_u16(winner_addr, (uint16_t)new_w);

    uint32_t now = 0u;
    uint32_t have_now = 0u;
    if (old_w == prev_sole_w) {
        if (!had_ovW && !from_both_cancel && ctx->ov_max != 0u) {
            now = FN_GET_TICK_8KHZ();
            have_now = 1u;
            (void)start_overlap_tail(rL, cL, offL32, now, ctx);
        } else {
            bm_set(OV_ACTIVE_BM, rL, cL, 0u);
        }
    }
    if (bm_get(OV_ACTIVE_BM, rL, cL)) {
        if (!have_now) {
            now = FN_GET_TICK_8KHZ();
        }
        uint32_t elapsed = now - read_u32(OV_START_BASE + offL32);
        if (elapsed >= read_u32(OV_DUR_BASE + offL32)) {
            bm_set(OV_ACTIVE_BM, rL, cL, 0u);
        } else {
            write_u16(POLL_FLAGS_ADDR, (uint16_t)(read_u16(POLL_FLAGS_ADDR) | 8u));
            return 1u;
        }
    }
    return 0u;
}

__attribute__((noinline))
void socd_depth_overlap_c(uint32_t entry_ptr, uint32_t layer_active, uint8_t *mod_ptr) {
    uint16_t pair = read_u16(entry_ptr + 0x860u);
    uint16_t cfg  = read_u16(entry_ptr + 0xB54u);
    uint32_t ov_min = read_u16(entry_ptr + 0xC50u);
    uint32_t ov_max = ov_min;
    uint32_t rand_dist = 0u;

    uint32_t coordA = (uint32_t)(pair >> 8);
    uint32_t coordB = (uint32_t)(pair & 0xFFu);
    uint32_t rA = coordA >> 5;
    uint32_t cA = coordA & 0x1Fu;
    uint32_t rB = coordB >> 5;
    uint32_t cB = coordB & 0x1Fu;

    /* Bounds guard against corrupted config */
    if (rA >= 6u || cA >= 21u || rB >= 6u || cB >= 21u) {
        return;
    }

    uint32_t flags = (uint32_t)(cfg >> 8) & 0xFFu;
    uint32_t bottom_both = (flags >> 1) & 1u;
    uint32_t hyst_units = (flags >> 2) & 0x3Fu;
    if (hyst_units == 0u) {
        hyst_units = 10u; /* default 10 * 10 um = 100 um (0.10 mm) */
    }
    uint32_t hyst_um = hyst_units * 10u;

    uint32_t offA16 = rA * 0x2Au + (cA << 1);
    uint32_t offB16 = rB * 0x2Au + (cB << 1);
    uint32_t offA32 = rA * 0x54u + (cA << 2);
    uint32_t offB32 = rB * 0x54u + (cB << 2);

    uint16_t kcA, kcB;
    if ((flags & 1u) != 0u) {
        kcA = read_u16(entry_ptr + 0x95Cu);
        kcB = read_u16(entry_ptr + 0xA58u);
    } else {
        uint16_t ov_cfg = read_u16(entry_ptr + 0x95Cu);
        uint32_t max_cfg = (uint32_t)(ov_cfg & 0xFFu);
        if (max_cfg > ov_min) {
            ov_max = max_cfg;
        }
        rand_dist = (uint32_t)(ov_cfg >> 8) & 0xFFu;
        kcA = read_u16(LAYER0_BASE + offA16);
        kcB = read_u16(LAYER0_BASE + offB16);
    }

    uint32_t emitA = 0u;
    uint32_t emitB = 0u;

    /* Critical section: atomic against ADC/DMA watchdog ISR sub_805422C */
    uint32_t primask = irq_save_disable();

    uint8_t stA = read_u8(PRESS_STATE_BASE + rA * 0x15u + cA);
    uint8_t stB = read_u8(PRESS_STATE_BASE + rB * 0x15u + cB);
    uint32_t physA = (stA != 0u && stA != 0x0Bu);
    uint32_t physB = (stB != 0u && stB != 0x0Bu);

    uint32_t depthA = read_u16(DEPTH_1UM_BASE + offA16);
    uint32_t depthB = read_u16(DEPTH_1UM_BASE + offB16);

    /* App V1.1.11: once BOTH keys are at/below their own actuation point, depth beats RT.
     * An RT release (lift by rt_r while still deep) no longer hands the win to the shallower
     * key: both count as down and the depth-priority / bottom-out rules below decide.
     * act_um < 100 (never valid on hardware; unset in old tests) disables the override. */
    uint32_t actA = read_u16(ACT_UM_BASE + offA16);
    uint32_t actB = read_u16(ACT_UM_BASE + offB16);
    if (actA >= 100u && actB >= 100u && depthA >= actA && depthB >= actB) {
        physA = 1u;
        physB = 1u;
    }

    uint32_t prev_botA = bm_get(PREV_BOT_BM, rA, cA);
    uint32_t prev_botB = bm_get(PREV_BOT_BM, rB, cB);
    uint32_t botA = physA ? eval_bottomed(rA, cA, depthA, prev_botA) : 0u;
    uint32_t botB = physB ? eval_bottomed(rB, cB, depthB, prev_botB) : 0u;

    uint32_t winner_addr = WINNER_BASE + offA16;
    uint32_t from_both_cancel = bottom_both && prev_botA && prev_botB;
    socd_ov_ctx_t ctx = { ov_min, ov_max, rand_dist, offA16, offB16, depthA, depthB };

    if (!physA && !physB) {
        /* Both physically released: clear all runtime state cleanly (no ghost holds) */
        write_u16(winner_addr, 0u);
        bm_set(OV_ACTIVE_BM, rA, cA, 0u);
        bm_set(OV_ACTIVE_BM, rB, cB, 0u);
        bm_set(PREV_BOT_BM,  rA, cA, 0u);
        bm_set(PREV_BOT_BM,  rB, cB, 0u);
    } else if (physA && !physB) {
        emitA = 1u;
        emitB = handle_single_down(winner_addr, 1u, 2u, rA, cA, botA, rB, cB, offB32, from_both_cancel, &ctx);
    } else if (!physA && physB) {
        emitB = 1u;
        emitA = handle_single_down(winner_addr, 2u, 1u, rB, cB, botB, rA, cA, offA32, from_both_cancel, &ctx);
    } else {
        /* Both physically down: keep 8 kHz polling active */
        write_u16(POLL_FLAGS_ADDR, (uint16_t)(read_u16(POLL_FLAGS_ADDR) | 8u));

        uint32_t now = FN_GET_TICK_8KHZ();
        uint32_t old_w = read_u16(winner_addr);
        uint32_t new_w = old_w;
        uint32_t riseA = botA && !prev_botA;
        uint32_t riseB = botB && !prev_botB;

        bm_set(PREV_BOT_BM, rA, cA, botA);
        bm_set(PREV_BOT_BM, rB, cB, botB);

        if (botA && botB) {
            if (riseB && !riseA) {
                new_w = 2u;
            } else if (riseA && !riseB) {
                new_w = 1u;
            } else if (old_w == 0u) {
                new_w = (depthB > depthA) ? 2u : 1u;
            }
            if (bottom_both) {
                /* Both-at-Bottom = emit both keys (neutral cancel) */
                write_u16(winner_addr, (uint16_t)new_w);
                bm_set(OV_ACTIVE_BM, rA, cA, 0u);
                bm_set(OV_ACTIVE_BM, rB, cB, 0u);
                emitA = 1u;
                emitB = 1u;
                goto done_crit;
            }
            /* Last-to-Bottom wins: keep new_w locked against Hall bottom variance */
        } else if (botA && !botB) {
            new_w = 1u;
        } else if (!botA && botB) {
            new_w = 2u;
        } else {
            /* Neither key is at bottom: pure depth-priority with hysteresis */
            if (old_w == 0u) {
                new_w = (depthB > depthA) ? 2u : 1u;
            } else if (old_w == 1u) {
                if (depthB > depthA + hyst_um) {
                    new_w = 2u;
                }
            } else {
                if (depthA > depthB + hyst_um) {
                    new_w = 1u;
                }
            }
        }

        /* Handle winner flip (skip overlap when exiting dual-bottom neutral cancel) */
        if (old_w != 0u && new_w != old_w) {
            uint32_t rW = (new_w == 2u) ? rB : rA;
            uint32_t cW = (new_w == 2u) ? cB : cA;
            uint32_t rL = (new_w == 2u) ? rA : rB;
            uint32_t cL = (new_w == 2u) ? cA : cB;
            uint32_t offL32 = (new_w == 2u) ? offA32 : offB32;
            bm_set(OV_ACTIVE_BM, rW, cW, 0u);
            if (!from_both_cancel && ov_max != 0u) {
                (void)start_overlap_tail(rL, cL, offL32, now, &ctx);
            } else {
                bm_set(OV_ACTIVE_BM, rL, cL, 0u);
            }
        }

        write_u16(winner_addr, (uint16_t)new_w);

        /* Evaluate winner + loser overlap expiry */
        uint32_t rL = (new_w == 1u) ? rB : rA;
        uint32_t cL = (new_w == 1u) ? cB : cA;
        uint32_t offL32 = (new_w == 1u) ? offB32 : offA32;
        uint32_t emitL = 0u;
        if (bm_get(OV_ACTIVE_BM, rL, cL)) {
            uint32_t elapsed = now - read_u32(OV_START_BASE + offL32);
            if (elapsed >= read_u32(OV_DUR_BASE + offL32)) {
                bm_set(OV_ACTIVE_BM, rL, cL, 0u);
            } else {
                emitL = 1u;
            }
        }
        if (new_w == 1u) {
            emitA = 1u;
            emitB = emitL;
        } else {
            emitB = 1u;
            emitA = emitL;
        }
    }

done_crit:
    irq_restore(primask);

    if (emitA && kcA != 0u) {
        FN_EMIT_KEY(rA, cA, layer_active, kcA, 1u, mod_ptr);
    }
    if (emitB && kcB != 0u) {
        FN_EMIT_KEY(rB, cB, layer_active, kcB, 1u, mod_ptr);
    }
}

/*
 * Naked Thumb-2 trampoline linked at 0x08040100 (exact target of B.W at 0x08051DB2).
 */
__attribute__((section(".text.hook_entry"), naked, used))
void hook_case8_entry(void) {
    __asm__ volatile (
        "ldr     r4, [sp, #0x4C]      \n\t"
        "ldrh.w  r2, [r4, #0xB54]     \n\t"
        "uxtb    r0, r2               \n\t"
        "cmp     r0, #4               \n\t"
        "beq     1f                   \n\t"
        "movw    r6, #0x1616          \n\t"
        "b.w     stock_case8_resume   \n\t"
        "1:                           \n\t"
        "mov     r0, r4               \n\t"
        "ldr     r1, [sp, #0x40]      \n\t"
        "ldr     r2, [sp, #0x44]      \n\t"
        "bl      socd_depth_overlap_c \n\t"
        "movw    r4, #0x04A0          \n\t"
        "movt    r4, #0x2000          \n\t"
        "ldr     r9, [sp, #0x3C]      \n\t"
        "b.w     stock_label4         \n\t"
    );
}

/*
 * Hook #2 C body: 6KRO Pass 1 preserving prev_6kro[0..5] slot ordering.
 */
__attribute__((noinline))
uint32_t k6ro_pass1_c(uint32_t count) {
    volatile uint8_t *cur_keys  = (volatile uint8_t *)CUR_KEYS_ADDR;
    volatile uint8_t *prev_6kro = (volatile uint8_t *)PREV_6KRO_ADDR;
    volatile uint8_t *new_6kro  = (volatile uint8_t *)NEW_6KRO_ADDR;
    uint32_t v8 = 0u;

    for (uint32_t j = 0u; j < 6u; ++j) {
        uint8_t pk = prev_6kro[j];
        if (pk == 0u) {
            continue;
        }
        for (uint32_t i = 0u; i < count; ++i) {
            if (cur_keys[i] == pk) {
                new_6kro[v8++] = pk;
                cur_keys[i] = 0u;
                break;
            }
        }
    }

    for (uint32_t i = 0u; i < count; ++i) {
        uint8_t k = cur_keys[i];
        if (k != 0u && FN_NKRO_TEST(PREV_NKRO_ADDR, k) != 0u) {
            FN_NKRO_SET(NEW_NKRO_ADDR, k);
            cur_keys[i] = 0u;
        }
    }
    return v8;
}

/*
 * Naked Thumb-2 trampoline for Hook #2 (invoked via B.W at 0x0805147A).
 */
__attribute__((section(".text.hook_6kro"), naked, used))
void hook_6kro_pass1_entry(void) {
    __asm__ volatile (
        "cbz     r7, 1f               \n\t"
        "mov     r0, r7               \n\t"
        "bl      k6ro_pass1_c         \n\t"
        "mov     r4, r0               \n\t"
        "1:                           \n\t"
        "ldr     r2, [sp, #0x0C]      \n\t"
        "b.w     stock_6kro_pass2     \n\t"
    );
}

/* ============================================================================
 * Hook #4 C body (App V1.1.10 rewrite): Velocity-Based Intent Trigger + trigger log.
 * Linked in UPPER_FLASH; the cave trampoline hook_intent_entry BLs here.
 *
 * V1.1.9 bug (slow 17-104 mm/s presses fired at 0.50-1.19 mm, IDA-audited 2026-12-15):
 *   1. sub_8054318 runs sub_8053978 on every KB pass (~25-50 us) but 0x20000360 only
 *      changes once per DMA frame (raw, bit 5) or once per 4 frames (avg), so the
 *      "2 consecutive scans" confirmation compared the SAME sample twice.
 *   2. Velocity used the single 0x20000360 sample (1-frame raw noise with bit 5 ON).
 *   3. The 0.5 ms bucket timebase assumed dt_half x 0.5 ms while the true elapsed time was
 *      up to 0.5 ms longer, so speed was overestimated by up to 2x (0.5 ms burst check).
 *   4. Any qualifying sample anywhere between d_min and the actuation point fired.
 * V1.1.10 fixes:
 *   - Position = median-of-4 (mean of the middle two) of the 4 DMA ring frames
 *     (0x20003FBC / 0x2000414C, filled by sub_8050F10 in BOTH raw-ADC modes), so one bad
 *     frame is ignored and bit 5 no longer adds noise to Intent. Falls back to 0x20000360
 *     while the Analog Watchdog fast path is active or the ring is not filled yet.
 *   - Velocity over a reference sample 1.0-2.0 ms old (long window) or 0.5-1.0 ms old
 *     (short window), timed in exact 125 us ticks, rounded toward the SLOWER speed
 *     (denominator dt + 1 tick), with a 24 um minimum rise.
 *   - Confirmation needs two qualifying evaluations >= 2 ticks (>= 0.125 ms, typically
 *     0.25 ms) apart instead of two scans.
 *   - Early trigger only inside the decision zone [d_min, d_min + 200 um + v_thresh um];
 *     a slow press that passes the zone falls back to the stock actuation point.
 *
 * Per-key state (reclaimed SRAM):
 *   hist u32 @ 0x200097C4 + row*0x54 + col*4:
 *     [7:0] t_new tick, [11:8] gap ticks (old->new ref, 0 = no old ref),
 *     [20:12] d_new / 8 um, [29:21] d_old / 8 um, [30] confirm pending, [31] RT armed while up
 *   meta u8 @ 0x200099BC + row*0x15 + col:
 *     bit 0 always 0 (stock compares == 1), [2:1] tick & 3 of first qualifying evaluation,
 *     bit 3 init, bit 4 act, bit 5 fast RT, bit 6 fixed-mode latch
 *
 * Trigger log (cmd 0x1E): ring of 9 x 8 B entries in unused matrix slots (0..2, 15..20) of the
 * hist array, header in (5, 15..18). Logged on the scan after a press edge of an Intent key.
 * ============================================================================ */

#define INTENT_W_TICKS       8u    /* long-window reference rolls every 1.0 ms */
#define INTENT_SHORT_MIN     4u    /* short window needs >= 0.5 ms */
#define INTENT_MIN_RISE_UM   24u   /* ~2-3 ADC counts: below this a rise is treated as noise */
#define INTENT_CONFIRM_TICKS 2u    /* second qualifying evaluation >= 2 ticks after the first */
#define INTENT_ZONE_BASE_UM  200u  /* zone = d_min .. d_min + 200 um + v_thresh um */

#define TLOG_HDR_ADDR     0x200099A4u /* (5,15): [0] widx, [1] count, [2..3] seq u16 */
/* App V1.1.11: decision speed of the last confirmed Intent / rt_fast check, logged on the next
 * scan instead of re-measuring. 3 x u32 in unused hist slots (5,16..18): [7:0] coord + 1
 * (0 = empty), [31:16] v_mm_s of the confirming check. */
#define TDEC_BASE         0x200099A8u
#define TDEC_ENTRIES      3u
#define TLOG_ENTRIES      9u
#define TLOG_REASON_NORMAL 1u
#define TLOG_REASON_INTENT 2u
#define TLOG_REASON_RT     3u
#define TLOG_REASON_RTFAST 4u

#define DMA_RING_ADC1     0x20003FBCu /* 4 x 0x50 B frames (8 mux x 5 ch) */
#define DMA_RING_ADC2     0x2000414Cu /* 4 x 0x60 B frames (8 mux x 6 ch) */
#define ADC_FLAGS_ADDR    0x20009C8Du /* bit 1 = Analog Watchdog fast path (ring not updated) */

/* coord (row*21+col) -> (mux << 4) | channel, from unk_805E6E2 (0xFF = no key) */
__attribute__((section(".rodata.upper_intent"), used))
static const uint8_t KEY_MUX[126] = {
    0x76, 0x66, 0x56, 0x46, 0x36, 0x16, 0x06, 0x04, 0x14, 0x24, 0x34, 0x44, 0x54, 0x64, 0x74, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x77, 0x67, 0x57, 0x47, 0x37, 0x26, 0x17, 0x07, 0x03, 0x13, 0x23, 0x33, 0x43, 0x63, 0x73, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x78, 0x68, 0x48, 0x38, 0x27, 0x28, 0x18, 0x08, 0x02, 0x12, 0x22, 0x32, 0x53, 0x62, 0x72, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x79, 0x58, 0x49, 0x39, 0x29, 0x19, 0x09, 0x01, 0x11, 0x21, 0x31, 0x42, 0xFF, 0x52, 0x71, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x69, 0xFF, 0x59, 0x4A, 0x3A, 0x2A, 0x1A, 0x0A, 0x00, 0x10, 0x30, 0x41, 0xFF, 0x51, 0x61, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x7A, 0x6A, 0x5A, 0xFF, 0xFF, 0xFF, 0x05, 0xFF, 0xFF, 0xFF, 0x20, 0x40, 0x50, 0x60, 0x70, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};

static inline uint32_t tlog_entry_addr(uint32_t i) {
    uint32_t r = i / 3u;
    return 0x20009800u + r * 0x54u + (i - r * 3u) * 8u; /* (r, 15 + 2*(i%3)) */
}

/* Median-of-4 ring position (mean of the middle two). Returns fallback if unavailable. */
__attribute__((section(".text.upper_intent"), noinline))
static uint32_t intent_ring_adc(uint32_t row, uint32_t col, uint32_t fallback) {
    uint32_t nj = KEY_MUX[row * 21u + col];
    if (nj == 0xFFu || (read_u8(ADC_FLAGS_ADDR) & 2u) != 0u) {
        return fallback;
    }
    uint32_t n = nj >> 4;
    uint32_t j = nj & 0x0Fu;
    uint32_t base, stride;
    if (j < 5u) {
        base = DMA_RING_ADC1 + n * 0x0Au + (j << 1);
        stride = 0x50u;
    } else {
        base = DMA_RING_ADC2 + n * 0x0Cu + ((j - 5u) << 1);
        stride = 0x60u;
    }
    uint32_t sum = 0u, mn = 0xFFFFu, mx = 0u;
    for (uint32_t f = 0u; f < 4u; ++f) {
        uint32_t v = read_u16(base + f * stride);
        sum += v;
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (mn == 0u) {
        return fallback; /* ring not filled yet (cold boot) */
    }
    return (sum - mn - mx + 1u) >> 1;
}

/* Rise in um/tick -> mm/s, rounded toward the slower speed (dt + 1 ticks). */
static inline uint32_t intent_speed(uint32_t rise_um, uint32_t dt_ticks) {
    return (rise_um << 3) / (dt_ticks + 1u);
}

static inline uint32_t intent_qualifies(uint32_t rise_um, uint32_t dt_ticks, uint32_t v_thresh) {
    return rise_um >= INTENT_MIN_RISE_UM && (rise_um << 3) >= v_thresh * (dt_ticks + 1u);
}

static inline uint32_t q8(uint32_t um) {
    uint32_t q = (um + 4u) >> 3;
    return (q > 0x1FFu) ? 0x1FFu : q;
}

__attribute__((section(".text.upper_intent"), noinline))
static void tlog_push(uint32_t row, uint32_t col, uint32_t reason, uint32_t raw_um,
                      uint32_t v_mm_s, uint32_t now_ticks) {
    uint32_t widx = read_u8(TLOG_HDR_ADDR);
    if (widx >= TLOG_ENTRIES) {
        widx = 0u;
    }
    uint32_t cnt = read_u8(TLOG_HDR_ADDR + 1u);
    uint32_t e = tlog_entry_addr(widx);
    write_u8(e + 0u, (uint8_t)((row << 5) | col));
    write_u8(e + 1u, (uint8_t)reason);
    write_u16(e + 2u, (uint16_t)raw_um);
    write_u16(e + 4u, (uint16_t)((v_mm_s > 0xFFFFu) ? 0xFFFFu : v_mm_s));
    write_u16(e + 6u, (uint16_t)(now_ticks >> 3)); /* ms clock */
    write_u8(TLOG_HDR_ADDR, (uint8_t)((widx + 1u) % TLOG_ENTRIES));
    write_u8(TLOG_HDR_ADDR + 1u, (uint8_t)((cnt >= TLOG_ENTRIES) ? TLOG_ENTRIES : (cnt + 1u)));
    write_u16(TLOG_HDR_ADDR + 2u, (uint16_t)(read_u16(TLOG_HDR_ADDR + 2u) + 1u));
}

/* V1.1.11: remember the speed of the check that confirmed an Intent / rt_fast trigger. */
__attribute__((section(".text.upper_intent"), noinline))
static void tdec_put(uint32_t coord, uint32_t v_mm_s) {
    uint32_t tag = coord + 1u;
    uint32_t slot = 0u;
    uint32_t i;
    for (i = 0u; i < TDEC_ENTRIES; ++i) {
        uint32_t t = read_u32(TDEC_BASE + (i << 2)) & 0xFFu;
        if (t == tag || t == 0u) {
            slot = i;
            break;
        }
    }
    if (i == TDEC_ENTRIES) {
        /* all busy with other keys: overwrite round-robin by coord */
        slot = coord % TDEC_ENTRIES;
    }
    uint32_t v = (v_mm_s > 0xFFFFu) ? 0xFFFFu : v_mm_s;
    write_u32(TDEC_BASE + (slot << 2), (v << 16) | tag);
}

/* Returns the stored decision speed for coord (and frees the entry), or `fallback` if none. */
__attribute__((section(".text.upper_intent"), noinline))
static uint32_t tdec_take(uint32_t coord, uint32_t fallback) {
    uint32_t tag = coord + 1u;
    for (uint32_t i = 0u; i < TDEC_ENTRIES; ++i) {
        uint32_t a = TDEC_BASE + (i << 2);
        uint32_t w = read_u32(a);
        if ((w & 0xFFu) == tag) {
            write_u32(a, 0u);
            return w >> 16;
        }
    }
    return fallback;
}

/*
 * Returns packed (new_v13 << 16) | new_v40. Called ONLY for keys whose sel7 (+0x5EA) <= 2000.
 */
__attribute__((section(".text.upper_intent"), noinline, used))
uint32_t intent_eval_c(uint32_t sp_base, uint32_t r10_key, uint32_t col, uint32_t v13_v40) {
    uint32_t v40 = v13_v40 & 0xFFFFu;
    uint32_t v13 = v13_v40 >> 16;

    uint32_t key_mode_row  = read_u32(sp_base + 0x30u); /* v88: 0x20000A88 + row*0x15 */
    uint32_t raw_state_row = read_u32(sp_base + 0x34u); /* v89: 0x20007C44 + row*0x15 */
    uint32_t v84_row       = read_u32(sp_base + 0x20u); /* v84: 0x200099BC + row*0x15 */
    uint32_t raw_adc_row   = read_u32(sp_base + 0x28u); /* v86: 0x20000360 + row*0x2A */
    uint32_t row           = read_u32(sp_base + 0x40u); /* v91: 0..5 */

    uint8_t key_mode = read_u8(key_mode_row + col);
    uint32_t kt = key_mode & 0x0Fu;
    uint32_t d_min_um = read_u16(r10_key + 0x5EAu);     /* sel 7: 50..2000 um */
    uint32_t sel6     = read_u16(r10_key + 0x4EEu);     /* sel 6: 2000 + v_thresh (2005..3500) */
    uint32_t sel5     = read_u16(r10_key + 0x3F2u);     /* sel 5: rt_fast_press_um (20..999, 1000=OFF) */
    if (sel5 >= SEL5_RTBELOW_BASE) {
        sel5 -= SEL5_RTBELOW_BASE;                      /* V1.1.11: + 2000 = "RT below actuation only" */
    }

    if (row >= 6u || col >= 21u || kt == 1u || kt == 2u || d_min_um < 50u || d_min_um > 2000u ||
        sel6 < 2005u || sel6 > 3500u) {
        if (row < 6u && col < 21u) {
            write_u8(v84_row + col, 0u);
        }
        return v13_v40;
    }

    uint32_t v_thresh = sel6 - 2000u; /* 5..1500 mm/s (= um/ms) */

    /* Median-of-4 DMA ring position (zero IIR lag, independent of cmd 0x18 bit 5) */
    uint32_t raw_adc = intent_ring_adc(row, col, read_u16(raw_adc_row + (col << 1)));
    uint32_t rest_cal = read_u16(r10_key + 0x9DAu);
    uint32_t min_cal  = read_u16(r10_key + 0x8DEu);
    uint32_t top = (rest_cal + 4u) & 0xFFFFu;
    uint32_t v34 = top;
    if (min_cal + 500u >= top) {
        top = (rest_cal - 6u) & 0xFFFFu;
    }

    uint32_t raw_um = 0u;
    if (raw_adc < top) {
        uint32_t diff = top - raw_adc;
        uint32_t bot = min_cal;
        if (min_cal + 500u >= v34) {
            uint32_t v38 = (v34 > 500u) ? v34 : 500u;
            bot = (v38 - 500u) & 0xFFFFu;
        }
        uint32_t idx;
        if (raw_adc <= bot) {
            idx = 0x3FFu;
        } else {
            uint32_t span = top - bot;
            idx = (span != 0u) ? ((diff << 10) / span) : 0u;
            if (idx > 0x3FFu) {
                idx = 0x3FFu;
            }
        }
        uint32_t sw = read_u16(r10_key + 0x1944u) & 7u;
        raw_um = read_u16(TRAVEL_LUT_ROM + (sw << 11) + (idx << 1));
    }

    uint32_t primask = irq_save_disable();
    uint32_t now = FN_GET_TICK_8KHZ();
    irq_restore(primask);

    uint32_t hist_addr = INTENT_HIST_BASE + row * 0x54u + (col << 2);
    uint32_t st = read_u32(hist_addr);
    uint32_t t_new   = st & 0xFFu;
    uint32_t gap     = (st >> 8) & 0x0Fu;
    uint32_t d_new   = ((st >> 12) & 0x1FFu) << 3;
    uint32_t d_old   = ((st >> 21) & 0x1FFu) << 3;
    uint32_t pending = (st >> 30) & 1u;
    uint32_t rt_prev = st >> 31;

    uint8_t meta = read_u8(v84_row + col);
    uint32_t q_tick    = (meta >> 1) & 3u;
    uint32_t latch_bit = (meta >> 6) & 1u;
    uint32_t inited    = (meta & META_INIT_BIT) != 0u;
    uint32_t age       = (now - t_new) & 0xFFu;

    if (!inited || age > 15u) {
        d_new = d_old = q8(raw_um) << 3;
        gap = 0u;
        t_new = now & 0xFFu;
        pending = 0u;
        age = 0u;
    } else if (age >= INTENT_W_TICKS) {
        d_old = d_new;
        gap = age;
        d_new = q8(raw_um) << 3;
        t_new = now & 0xFFu;
        age = 0u;
    }

    /* Velocity: long window (old ref, 1.0-2.0 ms) or short window (new ref, >= 0.5 ms) */
    uint32_t fast_v = 0u;
    uint32_t v_est = 0u;
    if (gap != 0u && raw_um > d_old) {
        uint32_t dt = gap + age;
        uint32_t rise = raw_um - d_old;
        fast_v = intent_qualifies(rise, dt, v_thresh);
        v_est = intent_speed(rise, dt);
    }
    if (age >= INTENT_SHORT_MIN && raw_um > d_new) {
        uint32_t rise = raw_um - d_new;
        if (!fast_v) {
            fast_v = intent_qualifies(rise, age, v_thresh);
        }
        uint32_t vs = intent_speed(rise, age);
        if (vs > v_est) {
            v_est = vs;
        }
    }

    uint8_t raw_state = read_u8(raw_state_row + col);
    uint32_t is_pressed = (raw_state & 1u) != 0u;
    uint32_t rt_active  = (key_mode & 0x40u) != 0u;

    /* Trigger log: the previous scan raised this key (state bit 0 = last scan, bit 3 = scan before) */
    if (inited && (raw_state & 0x09u) == 0x01u) {
        uint32_t reason = TLOG_REASON_NORMAL;
        if ((meta & META_ACT_BIT) != 0u) {
            reason = TLOG_REASON_INTENT;
        } else if ((meta & META_FAST_RT_BIT) != 0u) {
            reason = TLOG_REASON_RTFAST;
        } else if (rt_prev) {
            reason = TLOG_REASON_RT;
        }
        uint32_t v_log = v_est;
        if (reason == TLOG_REASON_INTENT || reason == TLOG_REASON_RTFAST) {
            /* V1.1.11: report the speed the decision used, not a re-measure one scan later
             * (the 1 ms window may have rolled in between, see contract "Trigger report") */
            v_log = tdec_take((row << 5) | col, v_est);
        }
        tlog_push(row, col, reason, raw_um, v_log, now);
    }
    if (!is_pressed) {
        rt_prev = rt_active;
    }

    uint32_t act_bit     = 0u;
    uint32_t fast_rt_bit = 0u;
    uint32_t snap_iir    = 0u;
    uint32_t qualify     = 0u;
    uint32_t armed_path  = 0u;

    if (!rt_active) {
        if (latch_bit) {
            /* Fixed-mode (non-RT) Intent latch: hold cleanly until < d_min - 50 um */
            uint32_t rel_um = (d_min_um > 50u) ? (d_min_um - 50u) : 0u;
            if (raw_um >= rel_um) {
                act_bit  = 1u;
                snap_iir = 1u;
            } else {
                latch_bit = 0u;
            }
        } else if (!is_pressed) {
            uint32_t zone_hi = d_min_um + INTENT_ZONE_BASE_UM + v_thresh;
            armed_path = 1u;
            qualify = fast_v && raw_um >= d_min_um && raw_um <= zone_hi;
        }
    } else {
        /* Active Rapid Trigger: optional velocity-gated shallow RT re-press (sel 5) */
        latch_bit = 0u;
        if (!is_pressed && sel5 >= 20u && sel5 < 1000u) {
            uint32_t trough_um = read_u16(r10_key + 0xCD0u);
            armed_path = 2u;
            qualify = fast_v && raw_um > trough_um + sel5;
        }
    }

    uint32_t confirmed = 0u;
    if (qualify) {
        if (!pending) {
            pending = 1u;
            q_tick = now & 3u;
        } else if (((now - q_tick) & 3u) >= INTENT_CONFIRM_TICKS) {
            confirmed = 1u;
            pending = 0u;
        }
    } else {
        pending = 0u;
    }

    if (confirmed) {
        snap_iir = 1u;
        tdec_put((row << 5) | col, v_est);
        if (armed_path == 1u) {
            act_bit = 1u;
            if ((key_mode & 0x30u) != 0x20u) {
                latch_bit = 1u; /* Fixed mode: latch hold below stock act_point */
            }
        } else {
            fast_rt_bit = 1u;
            /* Snap RT secondary 1/256 IIR state ([r9]) to raw_adc << 12 */
            uint32_t r9_addr = read_u32(sp_base + 0x04u) + (col << 2);
            write_u32(r9_addr, raw_adc << 12);
        }
    }

    if (snap_iir) {
        /* Snap stock dual 1/8 IIR states to raw_adc so RT never drops on next scan */
        uint16_t adc8 = (uint16_t)(raw_adc << 3);
        write_u16(r10_key, adc8);
        write_u16(r10_key + 0xFCu, adc8);
        v13 = raw_adc;
        v40 = (raw_um < 0x65u) ? 0x65u : raw_um;
        /* Clear stock v93[row] top-rest bit so 0x08053F64 cannot cancel RT on trigger scan */
        uint32_t v93_addr = sp_base + 0x5Cu + (row << 2);
        write_u32(v93_addr, read_u32(v93_addr) & ~(1u << col));
    }

    write_u32(hist_addr, (t_new & 0xFFu) | ((gap & 0x0Fu) << 8) | (((d_new >> 3) & 0x1FFu) << 12) |
                         (((d_old >> 3) & 0x1FFu) << 21) | (pending << 30) | (rt_prev << 31));

    uint8_t new_meta = (uint8_t)(
        (latch_bit   ? META_LATCH_BIT   : 0u) |
        (fast_rt_bit ? META_FAST_RT_BIT : 0u) |
        (act_bit     ? META_ACT_BIT     : 0u) |
        META_INIT_BIT |
        ((q_tick & 3u) << 1)
    );
    write_u8(v84_row + col, new_meta);

    return (v13 << 16) | (v40 & 0xFFFFu);
}

/*
 * Naked Thumb-2 trampoline for Hook #4A (invoked via B.W at 0x08053D50 in sub_8053978).
 *
 * Fast bypass (sel7 > 2000, stock default 3000) takes 3 cycles on all non-Intent keys.
 * External symbols:
 *   stock_intent_lt101    = 0x08053D89 (Thumb)
 *   stock_intent_maxdep   = 0x08053DBF (Thumb)
 */
__attribute__((section(".text.hook_intent"), naked, used))
void hook_intent_entry(void) {
    __asm__ volatile (
        "ldrh.w  r0, [r10, #0x5EA]    \n\t"
        "cmp     r0, #2000            \n\t"
        "bhi     1f                   \n\t"
        "mov     r0, sp               \n\t"
        "mov     r1, r10              \n\t"
        "mov     r2, r8               \n\t"
        "orr.w   r3, r4, r5, lsl #16  \n\t"
        "bl      intent_eval_c        \n\t"
        "uxth    r4, r0               \n\t"
        "lsrs    r5, r0, #16          \n\t"
        "ldrd    r12, lr, [sp, #0x10] \n\t"
        "ldr     r6, [sp, #0x28]      \n\t"
        "1:                           \n\t"
        "cmp     r4, #0x65            \n\t"
        "blo     2f                   \n\t"
        "movw    r1, #0x153A          \n\t"
        "strh.w  r4, [r10, r1]        \n\t"
        "b.w     stock_intent_maxdep  \n\t"
        "2:                           \n\t"
        "b.w     stock_intent_lt101   \n\t"
    );
}

/*
 * Naked Thumb-2 trampoline for Hook #4C (invoked via B.W at 0x0805410E in sub_8053978).
 *
 * Replaces 6 dead bytes after Patch #3. If META_FAST_RT_BIT is set for this key,
 * tightens R2 (rt_press_um) to sel5 (+0x3F2) and refreshes [SP+0x08] (v68) with raw_adc*16.
 * Clobbers only dead R0, R1. Preserves R3-R12, LR.
 * External symbol:
 *   stock_rt_repress_resume = 0x08054115 (Thumb)
 */
__attribute__((section(".text.hook_rt_repress"), naked, used))
void hook_rt_repress_entry(void) {
    /* App V1.1.11 "RT below actuation only" (sel 5 >= 2000, see SEL5_RTBELOW_BASE):
     *   - META_FAST_RT set (velocity-gated rt_fast re-press confirmed): allowed at any depth,
     *     R2 = min(R2, rt_fast) with rt_fast = sel5 (flag off) or sel5 - 2000 (flag on).
     *   - otherwise, flag on and filtered depth R12 < act_um (+0x2F6): no plain RT re-press.
     *     R2 = 0x7FFF makes trough + R2 unreachable (stays < 0x10000 even after the stock
     *     ADDCC R2, top_dz, so the UXTAH at 0x0805411E cannot wrap it to a small value).
     * R12 (filtered depth um) is live here and preserved; only dead R0/R1 are clobbered. */
    __asm__ volatile (
        "ldrh.w  r1, [r10, #0x3F2]       \n\t"
        "ldr     r0, [sp, #0x20]         \n\t"
        "ldrb.w  r0, [r0, r8]            \n\t"
        "tst.w   r0, #0x20               \n\t"
        "beq     2f                      \n\t"
        "cmp.w   r1, #2000               \n\t"
        "it      hs                      \n\t"
        "subwhs  r1, r1, #2000           \n\t"
        "cmp     r1, r2                  \n\t"
        "it      lo                      \n\t"
        "movlo   r2, r1                  \n\t"
        "ldr     r0, [sp, #0x28]         \n\t"
        "ldrh.w  r0, [r0, r8, lsl #1]    \n\t"
        "lsls    r0, r0, #4              \n\t"
        "str     r0, [sp, #0x08]         \n\t"
        "b       1f                      \n\t"
        "2:                              \n\t"
        "cmp.w   r1, #2000               \n\t"
        "blo     1f                      \n\t"
        "ldrh.w  r0, [r10, #0x2F6]       \n\t"
        "cmp     r12, r0                 \n\t"
        "it      lo                      \n\t"
        "movwlo  r2, #0x7FFF             \n\t"
        "1:                              \n\t"
        "b.w     stock_rt_repress_resume \n\t"
    );
}

/*
 * Hook #5A (App V1.1.7 Super-Responsive Mode): Fast Hall ADC filter in sub_8053978.
 *
 * Invoked via B.W at 0x08053B26 (replaces LDR R0,[SP,#0x24]; ADD.W R0,R0,R8,LSL#1).
 * When (MEMORY[0x2000E748] & 0x10) == 0: 100% stock path (resumes at 0x08053B2D).
 * When Super-Responsive ON: skips <51-count 1/8 directional choke & dual cascaded 1/8 IIR
 * (~14 scans lag) in favor of a zero-bias 1-stage 1/2 EMA in 8x fixed-point (~1 scan lag),
 * keeping [R10] and [R0,#0xFC] synchronized and [R0,#0x1F8] zeroed for glitch-free toggling.
 * Sets CPSR flags via CMP.W R3,#0x200 before resuming at 0x08053C2F (required by 0x08053C3E).
 */
__attribute__((section(".text.hook_sr"), naked, used))
void hook_sr_filter_entry(void) {
    __asm__ volatile (
        "ldr     r0, [sp, #0x24]        \n\t"
        "add.w   r0, r0, r8, lsl #1     \n\t"
        "movw    r1, #0xE748            \n\t"
        "movt    r1, #0x2000            \n\t"
        "ldrb    r1, [r1]               \n\t"
        "tst     r1, #0x10              \n\t"
        "beq     1f                     \n\t"
        "ldrh.w  r1, [r0, #0xFC]        \n\t"
        "uxth    r3, r5                 \n\t"
        "lsls    r2, r3, #3             \n\t"
        "cmp     r2, r1                 \n\t"
        "it      hi                     \n\t"
        "addhi   r1, #1                 \n\t"
        "add     r1, r2                 \n\t"
        "lsrs    r1, r1, #1             \n\t"
        "strh.w  r1, [r10]              \n\t"
        "strh.w  r1, [r0, #0xFC]        \n\t"
        "movs    r2, #0                 \n\t"
        "strh.w  r2, [r0, #0x1F8]       \n\t"
        "cmp.w   r3, #0x200             \n\t"
        "b.w     stock_sr_filter_done   \n\t"
        "1:                             \n\t"
        "b.w     stock_sr_filter_off    \n\t"
    );
}

/*
 * Hook #5B (App V1.1.7 Super-Responsive Mode): Bypass RT v67 1/256 deadband & sub_8043880.
 *
 * Invoked via B.W at 0x0805404A (replaces LDR.W R1,[R9]; LSLS R0,R5,#4).
 * When Super-Responsive OFF: executes exact stock instructions and resumes at 0x08054051.
 * When Super-Responsive ON: sets v68 (R0) = (u16)(16*v13), syncs [R9] = v68 << 8, sets
 * hoisted [SP,#0x0C] = R10 + 0x1434 (bot_dz pointer), and resumes at 0x080540A3.
 */
__attribute__((section(".text.hook_sr"), naked, used))
void hook_sr_rt_entry(void) {
    __asm__ volatile (
        "lsls    r0, r5, #4             \n\t"
        "movw    r1, #0xE748            \n\t"
        "movt    r1, #0x2000            \n\t"
        "ldrb    r1, [r1]               \n\t"
        "tst     r1, #0x10              \n\t"
        "beq     1f                     \n\t"
        "uxth    r0, r0                 \n\t"
        "lsls    r2, r0, #8             \n\t"
        "str.w   r2, [r9]               \n\t"
        "movw    r2, #0x1434            \n\t"
        "add     r2, r10                \n\t"
        "str     r2, [sp, #0x0C]        \n\t"
        "b.w     stock_sr_rt_done       \n\t"
        "1:                             \n\t"
        "ldr.w   r1, [r9]               \n\t"
        "b.w     stock_sr_rt_off        \n\t"
    );
}

/*
 * Hook #5C (App V1.1.7 Super-Responsive Mode): Freeze dynamic RGB animations in sub_804BF10.
 *
 * Replaces BL sub_8047734 at 0x0804C352. When Super-Responsive is ON, hashes the cmd 0x18
 * RGB config block (0x2000E724..0x2000E74B): renders once whenever color/brightness/mode/LED
 * changes, then skips periodic animation ticks (returning 100 ms) so LEDs stay static with
 * zero SPI/DMA traffic and minimal 5 V rail ripple / Hall thermal drift.
 */
__attribute__((section(".text.hook_sr"), noinline, used))
uint32_t hook_sr_rgb_tick(void) {
    if ((read_u8(GLOBAL_BITMAP_ADDR) & 0x10u) == 0u) {
        write_u8(SR_RGB_FROZEN_ADDR, 0u);
        return FN_RGB_TICK();
    }
    uint32_t sig = 0x5A5AA5A5u;
    for (uint32_t i = 0u; i < 10u; ++i) {
        uint32_t w = read_u32(RGB_CFG_BASE_ADDR + (i << 2));
        sig = ((sig << 5) | (sig >> 27)) ^ w;
    }
    /* Fold live FN layer (0x20004A00) + Caps/Win-Lock LED flags (0x20001614) so indicator overlays stay live */
    uint32_t ind = ((uint32_t)read_u16(ACTIVE_FN_ADDR) << 8) | (uint32_t)read_u8(LED_FLAGS_ADDR);
    sig = ((sig << 5) | (sig >> 27)) ^ ind;
    if (read_u8(SR_RGB_FROZEN_ADDR) != 0u && read_u32(SR_RGB_SIG_ADDR) == sig) {
        return 16u;
    }
    write_u32(SR_RGB_SIG_ADDR, sig);
    write_u8(SR_RGB_FROZEN_ADDR, 1u);
    return FN_RGB_TICK();
}

/*
 * Hook #5D (App V1.1.7 Super-Responsive Mode): Throttle KB thread's 16.67 us SysTick yield.
 *
 * Invoked via B.W at 0x08057136 (replaces MOVW R9,#0x150; MOVT R9,#0x2000).
 * Always preserves R9 = 0x20000150. When Super-Responsive ON, yields to main/RGB only on
 * every 16th KB scan pass (~1 ms) instead of every single pass (~20-25 us saved per pass).
 */
__attribute__((section(".text.hook_sr"), naked, used))
void hook_sr_yield_entry(void) {
    __asm__ volatile (
        "movw    r9, #0x0150            \n\t"
        "movt    r9, #0x2000            \n\t"
        "movw    r0, #0xE748            \n\t"
        "movt    r0, #0x2000            \n\t"
        "ldrb    r0, [r0]               \n\t"
        "tst     r0, #0x10              \n\t"
        "beq     1f                     \n\t"
        "movw    r1, #0x99B9            \n\t"
        "movt    r1, #0x2000            \n\t"
        "ldrb    r0, [r1]               \n\t"
        "adds    r0, #1                 \n\t"
        "strb    r0, [r1]               \n\t"
        "tst     r0, #0x0F              \n\t"
        "beq     1f                     \n\t"
        "b.w     stock_kb_skip_yield    \n\t"
        "1:                             \n\t"
        "b.w     stock_kb_do_yield      \n\t"
    );
}

/*
 * Hook #6 (App V1.1.9): Optional 1-Frame Raw Hall ADC Toggle in sub_804309C.
 *
 * Linked in UPPER_FLASH (0x0805FD98+). Invoked via B.W at 0x080430A8 (replaces
 * LDRB.W R0,[R12,#1]; LSLS R0,R0,#0x1E; BMI loc_8043144).
 * Routes to stock's 1-frame raw DMA copy (0x08043144) if either Analog Watchdog
 * (0x20009C8D & 2) OR cmd 0x18 r[41] bit 5 (0x2000E748 & 0x20) is set, without
 * mutating 0x20009C8D so Analog Watchdog & background 4-frame DMA buffering stay intact.
 */
__attribute__((section(".text.upper_raw_adc"), naked, used))
void hook_raw_adc_entry(void) {
    __asm__ volatile (
        "ldrb.w  r0, [r12, #1]          \n\t"
        "tst     r0, #2                 \n\t"
        "bne.w   stock_adc_1frame       \n\t"
        "movw    r1, #0xE748            \n\t"
        "movt    r1, #0x2000            \n\t"
        "ldrb    r1, [r1]               \n\t"
        "tst     r1, #0x20              \n\t"
        "bne.w   stock_adc_1frame       \n\t"
        "b.w     stock_adc_4frame       \n\t"
    );
}

/* ============================================================================
 * Hook #7 (App V1.1.9): 16-Slot Persistent & Upgraded Macro Engine (UPPER_FLASH)
 * Clean HID only — NEVER injects mouse movement deltas.
 * ============================================================================ */

typedef struct {
    uint8_t  owner;                   /* 0 = free; else (row * 21 + col + 1) in [1..126] */
    uint8_t  cur_slot;                /* active macro slot 0..15 */
    uint8_t  cur_step;                /* step index 0..83 within cur_slot */
    uint8_t  held_cnt;                /* number of held keys in held[0..13] */
    uint16_t held[MACRO_MAX_HELD];    /* currently held 16-bit internal keycodes */
} macro_voice_t;                      /* exact 32 B; 4 x 32 B = 128 B @ 0x20009AC8 */

_Static_assert(sizeof(macro_voice_t) == 32u, "macro_voice_t must be 32 bytes");

__attribute__((section(".text.upper_macro"), noinline))
static uint16_t macro_read_kc(uint32_t slot, uint32_t step) {
    uint32_t base = MACRO_SRAM_BASE + ((slot & 0x0Fu) << 9);
    uint32_t w = read_u32(base + ((step >> 1) << 2));
    return (uint16_t)((step & 1u) ? (w & 0xFFFFu) : (w >> 16));
}

__attribute__((section(".text.upper_macro"), noinline))
static void macro_write_kc(uint32_t slot, uint32_t step, uint16_t kc) {
    uint32_t addr = MACRO_SRAM_BASE + ((slot & 0x0Fu) << 9) + ((step >> 1) << 2);
    uint32_t w = read_u32(addr);
    if (step & 1u) {
        w = (w & 0xFFFF0000u) | (uint32_t)kc;
    } else {
        w = (w & 0x0000FFFFu) | ((uint32_t)kc << 16);
    }
    write_u32(addr, w);
}

__attribute__((section(".text.upper_macro"), noinline))
static uint32_t macro_read_evt(uint32_t slot, uint32_t step) {
    uint32_t base = MACRO_SRAM_BASE + ((slot & 0x0Fu) << 9);
    return read_u32(base + 0xA8u + (step << 2));
}

__attribute__((section(".text.upper_macro"), noinline))
static void macro_write_evt(uint32_t slot, uint32_t step, uint32_t evt) {
    uint32_t base = MACRO_SRAM_BASE + ((slot & 0x0Fu) << 9);
    write_u32(base + 0xA8u + (step << 2), evt);
}

__attribute__((section(".text.upper_macro"), noinline))
static uint32_t macro_atomic_tick(void) {
    uint32_t pm = irq_save_disable();
    uint32_t t = FN_GET_TICK_8KHZ();
    irq_restore(pm);
    return t;
}

__attribute__((section(".text.upper_macro"), noinline))
static uint32_t macro_decode_delay_ticks(uint32_t evt, uint32_t now_ticks, uint32_t row, uint32_t col) {
    uint32_t flags   = (evt >> 24) & 0xF0u;
    uint32_t payload = evt & 0x00FFFFFFu;
    uint32_t units;
    if ((flags & MEVT_RAND_BIT) != 0u) {
        uint32_t d_min  = payload & 0x0FFFu;
        uint32_t d_span = (payload >> 12) & 0x0FFFu;
        uint32_t dist   = ((flags & MEVT_UNIFORM_BIT) != 0u) ? 1u : 0u;
        uint32_t off16  = row * 0x2Au + (col << 1);
        uint32_t entropy = now_ticks ^ ((uint32_t)read_u16(RAW_ADC_BASE + off16) << 7) ^ (row << 19) ^ (col << 13);
        uint32_t pm = irq_save_disable();
        units = pick_overlap_ticks(d_min, d_min + d_span, dist, entropy);
        irq_restore(pm);
    } else {
        units = payload;
    }
    return ((flags & MEVT_SUBMS_BIT) != 0u) ? units : (units << 3);
}

__attribute__((section(".text.upper_macro"), noinline))
static void macro_clear_key_active(uint32_t owner) {
    if (owner == 0u || owner > 126u) {
        return;
    }
    uint32_t idx = owner - 1u;
    uint32_t r = idx / 21u;
    uint32_t c = idx - r * 21u;
    bm_set(MACRO_RUN_BM, r, c, 0u);
    bm_set(MACRO_TGL_BM, r, c, 0u);
    uint32_t mode_addr = CFG_BASE + 0x5E8u + idx;
    write_u8(mode_addr, (uint8_t)(read_u8(mode_addr) & 0x7Fu));
}

/*
 * App V1.1.11 sticky-key release. Keyboard keycodes are rebuilt into the report every scan, so a
 * voice releases them just by no longer emitting them. Media (0x1xxx -> 0x20009C34/0x20009C36)
 * and mouse (0x7xxx -> 0x20009C68) codes sit in sticky lists that sub_8053188 only clears on an
 * explicit release (state 0x0B), and only while the key's 0x2000A5D4 "tap" bit is clear
 * (with it set, 0x0B re-adds the code). So: clear that bit, emit 0x0B, restore the bit.
 * Media/mouse paths of sub_8053188 never touch layer_active or mod_ptr.
 */
#define STICKY_TAP_BM     0x2000A5D4u  /* 6 x u32 per-key bitmask read by sub_8053188 on 0x0B */

static inline uint32_t macro_kc_sticky(uint32_t kc) {
    uint32_t page = (kc >> 12) & 0x0Fu;
    return page == 1u || page == 7u;
}

__attribute__((section(".text.upper_macro"), noinline))
static void macro_release_sticky(uint32_t owner, uint32_t kc) {
    uint32_t idx = (owner & 0x7Fu) - 1u;
    if (idx >= 126u || !macro_kc_sticky(kc)) {
        return;
    }
    uint32_t r = idx / 21u;
    uint32_t c = idx - r * 21u;
    uint32_t bm_addr = STICKY_TAP_BM + (r << 2);
    uint32_t saved = read_u32(bm_addr);
    write_u32(bm_addr, saved & ~(1u << c));
    uint8_t mod_dummy = 0u;
    FN_EMIT_KEY(r, c, 0u, kc, 0x0Bu, &mod_dummy);
    write_u32(bm_addr, (read_u32(bm_addr) & ~(1u << c)) | (saved & (1u << c)));

    /* The 0x0B path empties the whole list (all 8 mouse entries / the media entry), so put back
     * the same-page codes other voices still hold, so their buttons don't drop for a report. */
    volatile macro_voice_t *voices = (volatile macro_voice_t *)MACRO_VOICES_BASE;
    uint32_t page = (kc >> 12) & 0x0Fu;
    for (uint32_t vi = 0u; vi < MACRO_MAX_VOICES; ++vi) {
        uint32_t o = voices[vi].owner;
        uint32_t oidx = (o & 0x7Fu) - 1u;
        if (o == 0u || oidx >= 126u) {
            continue;
        }
        uint32_t n = voices[vi].held_cnt;
        if (n > MACRO_MAX_HELD) {
            n = MACRO_MAX_HELD;
        }
        uint32_t orow = oidx / 21u;
        for (uint32_t i = 0u; i < n; ++i) {
            uint32_t hk = voices[vi].held[i];
            if (hk != kc && ((hk >> 12) & 0x0Fu) == page) {
                FN_EMIT_KEY(orow, oidx - orow * 21u, 0u, hk, 1u, &mod_dummy);
            }
        }
    }
}

/* Drop every key a voice holds, sending the explicit release for sticky media/mouse codes. */
__attribute__((section(".text.upper_macro"), noinline))
static void macro_release_held(volatile macro_voice_t *v) {
    uint32_t owner = v->owner;
    uint32_t cnt = v->held_cnt;
    if (cnt > MACRO_MAX_HELD) {
        cnt = MACRO_MAX_HELD;
    }
    v->held_cnt = 0u; /* empty first so the re-assert pass skips this voice */
    for (uint32_t i = 0u; i < cnt; ++i) {
        uint16_t kc = v->held[i];
        v->held[i] = 0u;
        if (owner != 0u) {
            macro_release_sticky(owner, kc);
        }
    }
}

__attribute__((section(".text.upper_macro"), noinline))
static void macro_stop_voice(volatile macro_voice_t *v) {
    macro_release_held(v);
    uint32_t owner = v->owner;
    v->owner    = 0u;
    v->cur_slot = 0u;
    v->cur_step = 0u;
    v->held_cnt = 0u;
    if (owner != 0u) {
        macro_clear_key_active(owner);
    }
}

__attribute__((section(".text.upper_macro"), noinline))
static volatile macro_voice_t *macro_find_voice(uint32_t owner) {
    volatile macro_voice_t *voices = (volatile macro_voice_t *)MACRO_VOICES_BASE;
    for (uint32_t i = 0u; i < MACRO_MAX_VOICES; ++i) {
        if (voices[i].owner == owner) {
            return &voices[i];
        }
    }
    return (volatile macro_voice_t *)0;
}

__attribute__((section(".text.upper_macro"), noinline))
static uint32_t macro_count_slot_events(uint32_t slot) {
    uint32_t n = 0u;
    for (; n < MACRO_EVENTS_SLOT; ++n) {
        uint16_t kc = macro_read_kc(slot, n);
        if (kc == 0u || kc == 0xFFFFu) {
            break;
        }
    }
    return n;
}

/*
 * Hook #7B (sub_804BDE0 @ 0x0804BDE0 -> B.W hook_macro_load_c):
 * Loads full 8 KB (16 x 512 B) macro table from active profile's flash page (0x20000140),
 * zero-initializing any erased 0xFFFFFFFF 512 B slots (safe V1.1.8 -> V1.1.9 upgrade!)
 * and clearing the 4-voice concurrent macro pool cleanly.
 */
__attribute__((section(".text.upper_macro"), noinline, used))
uint32_t hook_macro_load_c(uint32_t *dst) {
    uint32_t flash_base = read_u32(MACRO_FLASH_PTR);
    const volatile uint32_t *src = (const volatile uint32_t *)flash_base;
    volatile uint32_t *out = (volatile uint32_t *)dst;

    for (uint32_t i = 0u; i < 0x800u; ++i) { /* 0x800 * 4 = 0x2000 B (16 slots) */
        out[i] = src[i];
    }
    for (uint32_t s = 0u; s < MACRO_SLOTS; ++s) {
        uint32_t base = s << 7; /* 128 words = 512 B */
        if (out[base] == 0xFFFFFFFFu && out[base + 126u] == 0xFFFFFFFFu) {
            for (uint32_t j = 0u; j < 128u; ++j) {
                out[base + j] = 0u;
            }
        }
    }
    /* V1.1.11: a voice cut off by a profile load must not leave a media/mouse code stuck.
     * This can run outside the KB pass, so clear the sticky lists directly instead of calling
     * sub_8053188 (real keys still holding such a code re-add it on the next scan). */
    volatile macro_voice_t *pv = (volatile macro_voice_t *)MACRO_VOICES_BASE;
    uint32_t sticky = 0u;
    for (uint32_t i = 0u; i < MACRO_MAX_VOICES; ++i) {
        uint32_t n = pv[i].held_cnt;
        if (pv[i].owner == 0u || n > MACRO_MAX_HELD) {
            continue;
        }
        for (uint32_t k = 0u; k < n; ++k) {
            sticky |= macro_kc_sticky(pv[i].held[k]);
        }
    }
    if (sticky) {
        for (uint32_t a = 0x20009C68u; a < 0x20009C78u; a += 4u) {
            write_u32(a, 0u); /* 8 x u16 mouse list */
        }
        write_u32(0x20009C34u, 0u); /* media lists 0x20009C34 / 0x20009C36 */
    }

    /* Clear concurrent voice pool & legacy counter on profile load */
    write_u8(0x20009AC5u, 0u);
    volatile uint32_t *vp = (volatile uint32_t *)MACRO_VOICES_BASE;
    for (uint32_t i = 0u; i < 32u; ++i) {
        vp[i] = 0u;
    }
    return 0u;
}

/*
 * Hook #7C (cmd 0x20 @ 0x080553AE): Direct slot read/write when pkt[6] == (0x80 | slot).
 * Stock pkt[6] == 0 or 1 falls straight through to untouched staging buffer path.
 */
__attribute__((section(".text.upper_macro"), noinline, used))
void hook_cmd20_direct_c(uint8_t *pkt, uint32_t rw, uint32_t idx_hi_lo) {
    uint32_t idx_hi = (idx_hi_lo >> 8) & 0xFFu;
    uint32_t idx    = idx_hi_lo & 0xFFu;
    uint32_t count  = pkt[7];
    uint32_t slot   = idx_hi & 0x0Fu;

    pkt[0] = 0x5Cu;
    pkt[2] = 0xA0u;
    if (idx_hi > 0x8Fu || count > 9u || (idx + count) > MACRO_EVENTS_SLOT) {
        pkt[1] = 4u;
        pkt[4] = 1u; /* status = error */
        pkt[5] = (uint8_t)idx;
        pkt[6] = (uint8_t)idx_hi;
        pkt[7] = 0u;
        pkt[3] = FN_CALC_CHK(pkt);
        return;
    }

    if (rw != 0u) {
        for (uint32_t j = 0u; j < count; ++j) {
            uint32_t off = 8u + j * 6u;
            uint16_t kc  = (uint16_t)((uint32_t)pkt[off] | ((uint32_t)pkt[off + 1u] << 8));
            uint32_t evt = (uint32_t)pkt[off + 2u]
                         | ((uint32_t)pkt[off + 3u] << 8)
                         | ((uint32_t)pkt[off + 4u] << 16)
                         | ((uint32_t)pkt[off + 5u] << 24);
            macro_write_kc(slot, idx + j, kc);
            macro_write_evt(slot, idx + j, evt);
        }
    }

    pkt[1] = (uint8_t)(4u + count * 6u);
    pkt[4] = 0u; /* status = OK */
    pkt[5] = (uint8_t)idx;
    pkt[6] = (uint8_t)idx_hi;
    pkt[7] = (uint8_t)count;
    for (uint32_t j = 0u; j < count; ++j) {
        uint32_t off = 8u + j * 6u;
        uint16_t kc  = macro_read_kc(slot, idx + j);
        uint32_t evt = macro_read_evt(slot, idx + j);
        pkt[off + 0u] = (uint8_t)(kc & 0xFFu);
        pkt[off + 1u] = (uint8_t)(kc >> 8);
        pkt[off + 2u] = (uint8_t)(evt & 0xFFu);
        pkt[off + 3u] = (uint8_t)((evt >> 8) & 0xFFu);
        pkt[off + 4u] = (uint8_t)((evt >> 16) & 0xFFu);
        pkt[off + 5u] = (uint8_t)((evt >> 24) & 0xFFu);
    }
    pkt[3] = FN_CALC_CHK(pkt);
}

__attribute__((section(".text.upper_macro"), naked, used))
void hook_cmd20_entry(void) {
    __asm__ volatile (
        "tst.w   r0, #0x8000            \n\t"
        "bne     1f                     \n\t"
        "uxtb    r7, r0                 \n\t"
        "mov     r0, r5                 \n\t"
        "movs    r1, #3                 \n\t"
        "b.w     stock_cmd20_resume     \n\t"
        "1:                             \n\t"
        "mov     r2, r0                 \n\t"
        "mov     r1, r6                 \n\t"
        "mov     r0, r5                 \n\t"
        "bl      hook_cmd20_direct_c    \n\t"
        "b.w     stock_hid_send_reply   \n\t"
    );
}

/*
 * Hook #7D (cmd 0x21 @ 0x08055B64): Direct slot header ops when hid == (0xF0 | slot):
 *   - rw == 0: read slot header (hdr0/hdr1 + counted events in slot)
 *   - rw == 1: write slot header (hdr0/hdr1) + immediately save all 8 KB macros to flash
 *   - rw == 2: bind physical key p[2] (HID usage 0x04..0xE7) to explicit slot (0..15)
 *              with action_count p[4], setting KeyType 6 and flagging deferred config save
 */
static void cmd21_slot_query(uint8_t *pkt, uint32_t rw);
static uint32_t macro_used_mask(uint32_t used_mask);

__attribute__((section(".text.upper_macro"), noinline, used))
void hook_cmd21_direct_c(uint8_t *pkt, uint32_t rw, uint32_t hid) {
    if (hid == 0xF0u && (rw == 3u || rw == 4u)) {
        cmd21_slot_query(pkt, rw);
        return;
    }
    uint32_t slot = hid & 0x0Fu;
    uint32_t slot_base = MACRO_SRAM_BASE + (slot << 9);
    uint32_t status = 0u;

    uint32_t p23 = (uint32_t)pkt[6] | ((uint32_t)pkt[7] << 8);
    uint32_t act_cnt = (uint32_t)pkt[8];
    uint32_t lmode = (uint32_t)pkt[9];
    uint32_t rep_cnt = (uint32_t)pkt[10] | ((uint32_t)pkt[11] << 8);
    uint32_t lgap = (uint32_t)pkt[12]
                  | ((uint32_t)pkt[13] << 8)
                  | ((uint32_t)pkt[14] << 16);

    if (rw == 1u) {
        write_u32(slot_base + 0x1F8u, (p23 << 16) | (rep_cnt & 0xFFFFu));
        write_u32(slot_base + 0x1FCu, (lmode << 24) | (lgap & 0x00FFFFFFu));
        FN_MACRO_SAVE(MACRO_SRAM_BASE);
    } else if (rw == 2u) {
        uint32_t target_hid = (uint32_t)pkt[6];
        if (target_hid == 0u || target_hid > 0xE7u) {
            status = 1u;
        } else {
            uint32_t kc16 = read_u16(HID_TO_KC_ROM + (target_hid << 1));
            uint32_t coord = FN_FIND_COORD(LAYER0_ROM, 0u, kc16);
            uint32_t r = coord >> 5;
            uint32_t c = coord & 0x1Fu;
            if (coord == 0xFFu || r >= 6u || c >= 21u) {
                status = 1u;
            } else {
                uint32_t entry_ptr = CFG_BASE + r * 0x2Au + (c << 1);
                uint32_t mode_addr = CFG_BASE + 0x5E8u + r * 0x15u + c;
                uint8_t cur_mode = read_u8(mode_addr);
                write_u16(entry_ptr + 0x860u, (uint16_t)(slot << 7));
                write_u16(entry_ptr + 0xA58u, (uint16_t)act_cnt);
                write_u8(mode_addr, (uint8_t)((cur_mode & 0x70u) | 6u));
                write_u32(MACRO_CFG_FLAGS, read_u32(MACRO_CFG_FLAGS) | 0x20000u);
            }
        }
    }

    uint32_t hdr0 = read_u32(slot_base + 0x1F8u);
    uint32_t hdr1 = read_u32(slot_base + 0x1FCu);
    uint32_t out_p23 = hdr0 >> 16;
    uint32_t out_rep = hdr0 & 0xFFFFu;
    uint32_t out_mode = hdr1 >> 24;
    uint32_t out_gap = hdr1 & 0x00FFFFFFu;
    uint32_t out_cnt = (rw == 0u) ? macro_count_slot_events(slot) : act_cnt;

    pkt[0] = 0x5Cu;
    pkt[1] = 12u; /* exact stock sub_8049388 payload len: status + hid + u16 + u8 + u8 + u16 + u32 */
    pkt[2] = 0xA1u;
    pkt[4] = (uint8_t)status;
    pkt[5] = (uint8_t)hid;
    pkt[6] = (uint8_t)(out_p23 & 0xFFu);
    pkt[7] = (uint8_t)((out_p23 >> 8) & 0xFFu);
    pkt[8] = (uint8_t)(out_cnt & 0xFFu);
    pkt[9] = (uint8_t)(out_mode & 0xFFu);
    pkt[10] = (uint8_t)(out_rep & 0xFFu);
    pkt[11] = (uint8_t)((out_rep >> 8) & 0xFFu);
    pkt[12] = (uint8_t)(out_gap & 0xFFu);
    pkt[13] = (uint8_t)((out_gap >> 8) & 0xFFu);
    pkt[14] = (uint8_t)((out_gap >> 16) & 0xFFu);
    pkt[15] = 0u;
    pkt[3] = FN_CALC_CHK(pkt);
}

__attribute__((section(".text.upper_macro"), naked, used))
void hook_cmd21_entry(void) {
    __asm__ volatile (
        "cmp.w   r8, #0xF0              \n\t"
        "bhs     1f                     \n\t"
        "movw    r0, #0x8B58            \n\t"
        "movt    r0, #0x0805            \n\t"
        "b.w     stock_cmd21_resume     \n\t"
        "1:                             \n\t"
        "mov     r0, r4                 \n\t"
        "mov     r1, r5                 \n\t"
        "mov     r2, r8                 \n\t"
        "bl      hook_cmd21_direct_c    \n\t"
        "b.w     stock_hid_send_reply   \n\t"
    );
}

/*
 * Hook #7E (cmd 0x23 sel 8 @ 0x08055AA0): Mark CHAIN_NEXT continuation slots (and, from
 * App V1.1.10, slots referenced by 0xF600|slot layer keycodes) as occupied so stock's
 * auto-allocator never hands them out.
 */
__attribute__((section(".text.upper_macro"), noinline, used))
uint32_t hook_macro_alloc_c(uint32_t used_mask) {
    /* App V1.1.10: also protects slots referenced by layer keycodes 0xF600|slot */
    return macro_used_mask(used_mask);
}

__attribute__((section(".text.upper_macro"), naked, used))
void hook_macro_alloc_entry(void) {
    __asm__ volatile (
        "uxth.w  r0, r12                \n\t"
        "bl      hook_macro_alloc_c     \n\t"
        "movw    r1, #0xFFFF            \n\t"
        "b.w     stock_macro_alloc_res  \n\t"
    );
}

/*
 * Hook #7F (sub_8051800 case 6 press @ 0x08051C7C): Start macro in concurrent 4-voice pool
 * (or set toggle-stop bit if already running on this key).
 */
__attribute__((section(".text.upper_macro"), noinline, used))
void hook_macro_case6_press_c(uint32_t row_col, uint32_t entry_ptr, uint32_t mode_ptr) {
    uint32_t row = row_col >> 8;
    uint32_t col = row_col & 0xFFu;
    if (row >= 6u || col >= 21u) {
        return;
    }

    uint32_t head_slot = ((uint32_t)read_u16(entry_ptr + 0x860u) >> 7) & 0x0Fu;
    uint8_t mode_b = read_u8(mode_ptr);
    if ((mode_b & 0x80u) != 0u) {
        /* Already active on this key -> signal Mode-1 toggle stop only for Toggle macros */
        uint32_t hdr1 = read_u32(MACRO_SRAM_BASE + (head_slot << 9) + 0x1FCu);
        if ((hdr1 >> 24) == 1u) {
            bm_set(MACRO_TGL_BM, row, col, 1u);
        }
        return;
    }

    uint32_t hdr0 = read_u32(MACRO_SRAM_BASE + (head_slot << 9) + 0x1F8u);
    uint32_t hdr_flags = (hdr0 >> 24) & 0xFFu;
    uint32_t rep_cnt = hdr0 & 0xFFFFu;
    uint32_t owner = row * 21u + col + 1u;

    volatile macro_voice_t *voices = (volatile macro_voice_t *)MACRO_VOICES_BASE;
    if ((hdr_flags & MHDR_EXCLUSIVE) != 0u) {
        for (uint32_t i = 0u; i < MACRO_MAX_VOICES; ++i) {
            if (voices[i].owner != 0u) {
                macro_stop_voice(&voices[i]);
            }
        }
    }

    volatile macro_voice_t *v = macro_find_voice(owner);
    if (v == (volatile macro_voice_t *)0) {
        for (uint32_t i = 0u; i < MACRO_MAX_VOICES; ++i) {
            if (voices[i].owner == 0u) {
                v = &voices[i];
                break;
            }
        }
    }
    if (v == (volatile macro_voice_t *)0) {
        /* All 4 concurrent voices busy -> cleanly evict voice 0 */
        macro_stop_voice(&voices[0]);
        v = &voices[0];
    }

    v->owner    = (uint8_t)owner;
    v->cur_slot = (uint8_t)head_slot;
    v->cur_step = 0u;
    v->held_cnt = 0u;

    uint32_t now = macro_atomic_tick();
    uint32_t evt0 = macro_read_evt(head_slot, 0u);
    uint32_t d0 = macro_decode_delay_ticks(evt0, now, row, col);

    uint32_t t_addr = CFG_BASE + row * 0x54u + (col << 2);
    write_u32(t_addr,          now + d0);
    write_u32(t_addr + 0x668u, now);

    uint16_t rem = (rep_cnt == 0u) ? 0u : ((rep_cnt == 0xFFFFu) ? 0xFFFFu : (uint16_t)(rep_cnt - 1u));
    write_u16(entry_ptr + 0x95Cu, rem);

    write_u8(mode_ptr, (uint8_t)(mode_b | 0x80u));
    bm_set(MACRO_RUN_BM, row, col, 1u);
    bm_set(MACRO_TGL_BM, row, col, 0u);
}

__attribute__((section(".text.upper_macro"), naked, used))
void hook_macro_case6_entry(void) {
    __asm__ volatile (
        "ldr     r3, [sp, #0x48]          \n\t"
        "cmp     r3, #1                   \n\t"
        "bne.w   stock_macro_c6_not_press \n\t"
        "orr.w   r0, r10, lr, lsl #8      \n\t"
        "ldr     r1, [sp, #0x4C]          \n\t"
        "mov     r2, r11                  \n\t"
        "bl      hook_macro_case6_press_c \n\t"
        "ldr.w   lr, [sp, #0x50]          \n\t"
        "mov.w   r12, #0x15               \n\t"
        "b.w     stock_macro_c6_done      \n\t"
    );
}

/*
 * Hook #7G (sub_8051800 macro tick @ 0x08052A74): Concurrent 125 us + PRNG + Chained Macro Engine.
 *
 * App V1.1.10: the per-voice playback step lives in macro_voice_run() so KeyType 6 keys
 * (per-key timers in CFG_BASE SRAM) and layer-macro voices (0xF600|slot keycodes, timers in
 * the voice extension block) share one engine.
 */
typedef struct {
    uint32_t row, col, layer_active;
    uint8_t *mod_ptr;
    uint32_t head_slot;
    uint32_t act_lim;        /* 0 or >= 84 = run to terminator / chain */
    uint32_t t_next_addr;    /* u32 next event tick */
    uint32_t t_loop_addr;    /* u32 loop gap target tick */
    uint32_t rem_addr;       /* u16 remaining repeats (0xFFFF = forever) */
    uint32_t run;            /* in/out: 1 = stepping events, 0 = waiting in loop gap */
    uint32_t restarted;      /* out: a new iteration started this scan */
} mctx_t;

static inline uint32_t macro_kc_emittable(uint32_t kc) {
    return kc != 0u && kc != 0xFFFFu && (kc & 0xFFF0u) != LMACRO_KC_BASE;
}

/* Returns 1 when the voice must stop. stop_req: toggle stop; released: hold-mode key up. */
__attribute__((section(".text.upper_macro"), noinline))
static uint32_t macro_voice_run(volatile macro_voice_t *v, mctx_t *x, uint32_t stop_req, uint32_t released) {
    uint32_t head_slot  = x->head_slot;
    uint32_t head_hdr0  = read_u32(MACRO_SRAM_BASE + (head_slot << 9) + 0x1F8u);
    uint32_t head_hdr1  = read_u32(MACRO_SRAM_BASE + (head_slot << 9) + 0x1FCu);
    uint32_t head_flags = (head_hdr0 >> 24) & 0xFFu;
    uint32_t loop_mode  = (head_hdr1 >> 24) & 0xFFu;
    uint32_t gap_raw    = head_hdr1 & 0x00FFFFFFu;
    uint32_t gap_ticks  = ((head_flags & MHDR_GAP_125US) != 0u) ? gap_raw : (gap_raw << 3);
    x->restarted = 0u;

    /* Instant 0-scan stop checks BEFORE executing/emitting held keys */
    if (loop_mode == 1u) {
        if (stop_req) {
            return 1u;
        }
    } else if (loop_mode == 2u) {
        if (released) {
            return 1u;
        }
    } else if (loop_mode == 3u) {
        if (released) {
            write_u16(x->rem_addr, 0u);
        }
    }

    /* Keep 8 kHz scan awake while macro is active (bits 2 & 3) */
    write_u16(POLL_FLAGS_ADDR, (uint16_t)(read_u16(POLL_FLAGS_ADDR) | 0x0Cu));

    uint32_t now = macro_atomic_tick();
    uint32_t row = x->row, col = x->col;

    if (x->run) {
        uint32_t cur_slot   = (uint32_t)v->cur_slot & 0x0Fu;
        uint32_t cur_step   = (uint32_t)v->cur_step;
        uint32_t slot_hdr0  = read_u32(MACRO_SRAM_BASE + (cur_slot << 9) + 0x1F8u);
        uint32_t slot_flags = (slot_hdr0 >> 24) & 0xFFu;
        uint32_t is_chained = (slot_flags & MHDR_CHAIN_NEXT) != 0u;
        uint32_t act_lim    = x->act_lim;
        uint32_t slot_lim   = (!is_chained && cur_slot == head_slot && act_lim != 0u && act_lim < MACRO_EVENTS_SLOT)
                              ? act_lim : MACRO_EVENTS_SLOT;

        /* Seamless multi-slot continuation when reaching end of a chained slot */
        if (is_chained && cur_step >= MACRO_EVENTS_SLOT) {
            uint32_t nxt = (slot_flags >> 4) & 0x0Fu;
            if (nxt != cur_slot && nxt != head_slot) {
                cur_slot = nxt;
                cur_step = 0u;
                v->cur_slot = (uint8_t)cur_slot;
                v->cur_step = 0u;
                slot_hdr0  = read_u32(MACRO_SRAM_BASE + (cur_slot << 9) + 0x1F8u);
                slot_flags = (slot_hdr0 >> 24) & 0xFFu;
                is_chained = (slot_flags & MHDR_CHAIN_NEXT) != 0u;
                slot_lim   = MACRO_EVENTS_SLOT;
            }
        }

        uint16_t kc = (cur_step < slot_lim) ? macro_read_kc(cur_slot, cur_step) : 0u;
        if (cur_step >= slot_lim || kc == 0u || kc == 0xFFFFu) {
            /* Iteration complete (V1.1.11: still-held sticky media/mouse codes get 0x0B) */
            macro_release_held(v);
            uint16_t rem = read_u16(x->rem_addr);
            if (rem == 0u) {
                return 1u;
            }
            write_u32(x->t_loop_addr, now + gap_ticks);
            x->run = 0u;
            return 0u;
        }

        uint32_t target_tick = read_u32(x->t_next_addr);
        if ((int32_t)(now - target_tick) >= 0) {
            uint32_t evt = macro_read_evt(cur_slot, cur_step);
            uint32_t act = (evt >> 24) & 0x0Fu;
            if (act == 1u) {
                /* Key DOWN: deduplicated push into voice held[0..13] */
                uint32_t cnt = v->held_cnt;
                uint32_t found = 0u;
                for (uint32_t i = 0u; i < cnt; ++i) {
                    if (v->held[i] == kc) {
                        found = 1u;
                        break;
                    }
                }
                if (!found && cnt < MACRO_MAX_HELD) {
                    v->held[cnt] = kc;
                    v->held_cnt = (uint8_t)(cnt + 1u);
                }
            } else if (act == 8u) {
                /* Key UP: remove from voice held[] and compact */
                uint32_t cnt = v->held_cnt;
                for (uint32_t i = 0u; i < cnt; ++i) {
                    if (v->held[i] == kc) {
                        for (uint32_t j = i + 1u; j < cnt; ++j) {
                            v->held[j - 1u] = v->held[j];
                        }
                        v->held[cnt - 1u] = 0u;
                        v->held_cnt = (uint8_t)(cnt - 1u);
                        /* V1.1.11: media/mouse codes need the explicit release */
                        macro_release_sticky(v->owner, kc);
                        break;
                    }
                }
            }

            uint32_t next_step = cur_step + 1u;
            v->cur_step = (uint8_t)next_step;

            /* Schedule delay before next step (bounds-checked, fixing stock's step-83 OOB bug!) */
            uint32_t delay_ticks = 0u;
            if (next_step < slot_lim) {
                uint16_t nkc = macro_read_kc(cur_slot, next_step);
                if (nkc != 0u && nkc != 0xFFFFu) {
                    delay_ticks = macro_decode_delay_ticks(macro_read_evt(cur_slot, next_step), now, row, col);
                }
            } else if (is_chained && next_step == MACRO_EVENTS_SLOT) {
                uint32_t nxt = (slot_flags >> 4) & 0x0Fu;
                if (nxt != cur_slot && nxt != head_slot) {
                    uint16_t nkc = macro_read_kc(nxt, 0u);
                    if (nkc != 0u && nkc != 0xFFFFu) {
                        delay_ticks = macro_decode_delay_ticks(macro_read_evt(nxt, 0u), now, row, col);
                    }
                }
            }
            write_u32(x->t_next_addr, now + delay_ticks);
        }

        /* Emit all currently held keys for this voice (layer-macro keycodes never nest) */
        uint32_t hcnt = v->held_cnt;
        if (hcnt > MACRO_MAX_HELD) {
            hcnt = MACRO_MAX_HELD;
        }
        for (uint32_t i = 0u; i < hcnt; ++i) {
            uint16_t hkc = v->held[i];
            if (macro_kc_emittable(hkc)) {
                FN_EMIT_KEY(row, col, x->layer_active, hkc, 1u, x->mod_ptr);
            }
        }
    } else {
        /* Waiting in inter-loop gap */
        uint16_t rem = read_u16(x->rem_addr);
        if (rem == 0u) {
            return 1u;
        }
        uint32_t loop_target = read_u32(x->t_loop_addr);
        if ((int32_t)(now - loop_target) >= 0) {
            if (rem != 0xFFFFu) {
                write_u16(x->rem_addr, (uint16_t)(rem - 1u));
            }
            v->cur_slot = (uint8_t)head_slot;
            v->cur_step = 0u;
            v->held_cnt = 0u;
            uint32_t d0 = macro_decode_delay_ticks(macro_read_evt(head_slot, 0u), now, row, col);
            write_u32(x->t_next_addr, now + d0);
            write_u32(x->t_loop_addr, now);
            x->run = 1u;
            x->restarted = 1u;
        }
    }
    return 0u;
}

__attribute__((section(".text.upper_macro"), noinline, used))
void hook_macro_tick_c(uint32_t row_col, uint32_t sp_base, uint32_t mode_ptr) {
    uint32_t row = row_col >> 8;
    uint32_t col = row_col & 0xFFu;
    if (row >= 6u || col >= 21u) {
        return;
    }

    uint32_t st        = read_u32(sp_base + 0x48u);
    uint32_t entry_ptr = read_u32(sp_base + 0x4Cu);

    uint32_t owner = row * 21u + col + 1u;
    volatile macro_voice_t *v = macro_find_voice(owner);
    if (v == (volatile macro_voice_t *)0) {
        macro_clear_key_active(owner);
        return;
    }

    uint32_t t_addr = CFG_BASE + row * 0x54u + (col << 2);
    mctx_t x;
    x.row = row;
    x.col = col;
    x.layer_active = read_u32(sp_base + 0x40u);
    x.mod_ptr = (uint8_t *)read_u32(sp_base + 0x44u);
    x.head_slot = ((uint32_t)read_u16(entry_ptr + 0x860u) >> 7) & 0x0Fu;
    x.act_lim = (uint32_t)read_u16(entry_ptr + 0xA58u);
    x.t_next_addr = t_addr;
    x.t_loop_addr = t_addr + 0x668u;
    x.rem_addr = entry_ptr + 0x95Cu;
    x.run = bm_get(MACRO_RUN_BM, row, col);

    if (macro_voice_run(v, &x, bm_get(MACRO_TGL_BM, row, col), st == 0x0Bu)) {
        macro_stop_voice(v);
        return;
    }
    bm_set(MACRO_RUN_BM, row, col, x.run);
    if (x.restarted) {
        write_u8(mode_ptr, (uint8_t)(read_u8(mode_ptr) | 0x80u));
    }
}

__attribute__((section(".text.upper_macro"), naked, used))
void hook_macro_tick_entry(void) {
    __asm__ volatile (
        "ldrb.w  r1, [r9]               \n\t"
        "and.w   r0, r1, #0x8F          \n\t"
        "cmp     r0, #0x86              \n\t"
        "bne.w   stock_macro_tick_skip  \n\t"
        "orr.w   r0, r10, lr, lsl #8    \n\t"
        "mov     r1, sp                 \n\t"
        "mov     r2, r9                 \n\t"
        "bl      hook_macro_tick_c      \n\t"
        "ldr.w   lr, [sp, #0x50]        \n\t"
        "b.w     stock_macro_tick_skip  \n\t"
    );
}

/* ============================================================================
 * App V1.1.10 Hook #8: Layer macro keycodes (0xF600 | slot), used-slot mask,
 * cmd 0x21 rw 3/4 slot readback, and cmd 0x1E trigger-report diagnostic.
 * ============================================================================ */

/* Layer-voice extension (12 B per voice) in unused matrix slots (3,15..20) and (4,15..20):
 *   +0 u32 t_next, +4 u32 t_loop, +8 u16 rem, +10 u8 head_slot, +11 u8 flags */
#define LV_FLAG_RUN  0x01u
#define LV_FLAG_TGL  0x02u

static inline uint32_t lvoice_ext(uint32_t i) {
    return ((i < 2u) ? 0x200098FCu : 0x20009950u) + (i & 1u) * 12u;
}

static inline uint32_t key_present(uint32_t idx) {
    return idx < 126u && KEY_MUX[idx] != 0xFFu;
}

/*
 * Slots in use: KeyType 6 key bindings + layer keycodes 0xF600|slot in the 4 SRAM layer maps
 * + every slot reachable through CHAIN_NEXT links from those.
 */
__attribute__((section(".text.upper_macro"), noinline))
static uint32_t macro_used_mask(uint32_t used_mask) {
    for (uint32_t idx = 0u; idx < 126u; ++idx) {
        if (!key_present(idx)) {
            continue;
        }
        uint32_t r = idx / 21u;
        uint32_t c = idx - r * 21u;
        uint32_t off16 = r * 0x2Au + (c << 1);
        if ((read_u8(CFG_BASE + 0x5E8u + r * 0x15u + c) & 0x0Fu) == 6u) {
            used_mask |= 1u << ((read_u16(CFG_BASE + off16 + 0x860u) >> 7) & 0x0Fu);
        }
        for (uint32_t layer = 0u; layer < 4u; ++layer) {
            uint32_t kc = read_u16(LAYER0_BASE + layer * 0xFCu + off16);
            if ((kc & 0xFFF0u) == LMACRO_KC_BASE) {
                used_mask |= 1u << (kc & 0x0Fu);
            }
        }
    }
    used_mask &= 0xFFFFu;
    for (uint32_t pass = 0u; pass < MACRO_SLOTS; ++pass) {
        uint32_t prev = used_mask;
        for (uint32_t s = 0u; s < MACRO_SLOTS; ++s) {
            if ((used_mask & (1u << s)) != 0u) {
                uint32_t flags = (read_u32(MACRO_SRAM_BASE + (s << 9) + 0x1F8u) >> 24) & 0xFFu;
                if ((flags & MHDR_CHAIN_NEXT) != 0u) {
                    used_mask |= 1u << ((flags >> 4) & 0x0Fu);
                }
            }
        }
        if (used_mask == prev) {
            break;
        }
    }
    return used_mask;
}

/* Hook #8A: sub_8053188 entry (0x08053188) -> 0xF600|slot press/release */
__attribute__((section(".text.upper_macro"), noinline, used))
uint32_t lmacro_emit_c(uint32_t row, uint32_t col, uint32_t kc, uint32_t state) {
    if (row >= 6u || col >= 21u) {
        return 0u;
    }
    uint32_t slot = kc & 0x0Fu;
    uint32_t owner = (row * 21u + col + 1u) | LMACRO_OWNER_BIT;
    volatile macro_voice_t *voices = (volatile macro_voice_t *)MACRO_VOICES_BASE;
    volatile macro_voice_t *v = macro_find_voice(owner);

    if (state != 1u) {
        return 0u; /* held / release: the per-scan ticker reads the physical key state */
    }
    if (v != (volatile macro_voice_t *)0) {
        /* Already running on this key -> Mode-1 toggle stop, otherwise ignore re-press */
        uint32_t i = (uint32_t)(v - voices);
        uint32_t ext = lvoice_ext(i);
        uint32_t hdr1 = read_u32(MACRO_SRAM_BASE + ((read_u8(ext + 10u) & 0x0Fu) << 9) + 0x1FCu);
        if ((hdr1 >> 24) == 1u) {
            write_u8(ext + 11u, (uint8_t)(read_u8(ext + 11u) | LV_FLAG_TGL));
        }
        return 0u;
    }

    uint32_t hdr0 = read_u32(MACRO_SRAM_BASE + (slot << 9) + 0x1F8u);
    uint32_t rep_cnt = hdr0 & 0xFFFFu;
    if (((hdr0 >> 24) & MHDR_EXCLUSIVE) != 0u) {
        for (uint32_t i = 0u; i < MACRO_MAX_VOICES; ++i) {
            if (voices[i].owner != 0u) {
                macro_stop_voice(&voices[i]);
            }
        }
    }
    for (uint32_t i = 0u; i < MACRO_MAX_VOICES; ++i) {
        if (voices[i].owner == 0u) {
            v = &voices[i];
            break;
        }
    }
    if (v == (volatile macro_voice_t *)0) {
        macro_stop_voice(&voices[0]);
        v = &voices[0];
    }
    uint32_t ext = lvoice_ext((uint32_t)(v - voices));
    uint32_t now = macro_atomic_tick();
    uint32_t d0 = macro_decode_delay_ticks(macro_read_evt(slot, 0u), now, row, col);
    write_u32(ext + 0u, now + d0);
    write_u32(ext + 4u, now);
    write_u16(ext + 8u, (uint16_t)((rep_cnt == 0u) ? 0u : ((rep_cnt == 0xFFFFu) ? 0xFFFFu : (rep_cnt - 1u))));
    write_u8(ext + 10u, (uint8_t)slot);
    write_u8(ext + 11u, LV_FLAG_RUN);
    v->cur_slot = (uint8_t)slot;
    v->cur_step = 0u;
    v->held_cnt = 0u;
    v->owner    = (uint8_t)owner;
    return 0u;
}

__attribute__((section(".text.upper_macro"), naked, used))
void hook_emit_entry(void) {
    __asm__ volatile (
        "lsr.w   r12, r3, #4            \n\t"
        "cmp.w   r12, #0xF60            \n\t"
        "beq     1f                     \n\t"
        "push    {r4-r7, lr}            \n\t"
        "sub     sp, #4                 \n\t"
        "b.w     stock_emit_resume      \n\t"
        "1:                             \n\t"
        "mov     r2, r3                 \n\t"
        "ldr     r3, [sp]               \n\t"
        "b.w     lmacro_emit_c          \n\t"
    );
}

/* Hook #8B: runs every scan right after sub_8051800 (BL @ 0x0805140C) to play layer-macro voices */
__attribute__((section(".text.upper_macro"), noinline, used))
uint32_t hook_keys_pass_c(uint32_t layer_active, uint32_t arg1, uint8_t *mod_ptr) {
    typedef uint32_t (*fn_keys_pass_t)(uint32_t, uint32_t, uint8_t *);
    uint32_t ret = ((fn_keys_pass_t)FN_SUB_8051800)(layer_active, arg1, mod_ptr);

    volatile macro_voice_t *voices = (volatile macro_voice_t *)MACRO_VOICES_BASE;
    for (uint32_t i = 0u; i < MACRO_MAX_VOICES; ++i) {
        volatile macro_voice_t *v = &voices[i];
        uint32_t owner = v->owner;
        if ((owner & LMACRO_OWNER_BIT) == 0u) {
            continue;
        }
        uint32_t idx = (owner & 0x7Fu) - 1u;
        if (idx >= 126u) {
            macro_stop_voice(v);
            continue;
        }
        uint32_t row = idx / 21u;
        uint32_t col = idx - row * 21u;
        uint32_t ext = lvoice_ext(i);
        uint32_t flags = read_u8(ext + 11u);
        uint8_t pst = read_u8(PRESS_STATE_BASE + row * 0x15u + col);

        mctx_t x;
        x.row = row;
        x.col = col;
        x.layer_active = layer_active & 0xFFFFu;
        x.mod_ptr = mod_ptr;
        x.head_slot = read_u8(ext + 10u) & 0x0Fu;
        x.act_lim = 0u;
        x.t_next_addr = ext + 0u;
        x.t_loop_addr = ext + 4u;
        x.rem_addr = ext + 8u;
        x.run = (flags & LV_FLAG_RUN) != 0u;
        if (macro_voice_run(v, &x, (flags & LV_FLAG_TGL) != 0u, pst == 0u || pst == 0x0Bu)) {
            macro_stop_voice(v);
            continue;
        }
        write_u8(ext + 11u, (uint8_t)((flags & ~LV_FLAG_RUN) | (x.run ? LV_FLAG_RUN : 0u)));
    }
    return ret;
}

/*
 * Hook #8C: cmd 0x21 hid == 0xF0 extra ops (called from hook_cmd21_direct_c):
 *   rw 3: key -> slot lookup for physical HID p[2]
 *   rw 4: used-slot bitmap only
 * Reply A1 len 12: [status, 0xF0, target_hid, slot (0xFF = none), act_cnt, mode_byte,
 *                   used_mask u16 LE, layer_mask u16 LE, 0, 0]
 *   layer_mask = slots referenced by 0xF600|slot keycodes of target key (all 4 layers) for rw 3.
 */
__attribute__((section(".text.upper_macro"), noinline))
static void cmd21_slot_query(uint8_t *pkt, uint32_t rw) {
    uint32_t status = 0u;
    uint32_t target_hid = pkt[6];
    uint32_t slot = 0xFFu, act_cnt = 0u, mode_b = 0u, layer_mask = 0u;
    if (rw == 3u) {
        status = 1u;
        if (target_hid != 0u && target_hid <= 0xE7u) {
            uint32_t kc16 = read_u16(HID_TO_KC_ROM + (target_hid << 1));
            uint32_t coord = FN_FIND_COORD(LAYER0_ROM, 0u, kc16);
            uint32_t r = coord >> 5;
            uint32_t c = coord & 0x1Fu;
            if (coord != 0xFFu && r < 6u && c < 21u) {
                status = 0u;
                uint32_t off16 = r * 0x2Au + (c << 1);
                mode_b = read_u8(CFG_BASE + 0x5E8u + r * 0x15u + c);
                if ((mode_b & 0x0Fu) == 6u) {
                    slot = (read_u16(CFG_BASE + off16 + 0x860u) >> 7) & 0x0Fu;
                    act_cnt = read_u16(CFG_BASE + off16 + 0xA58u) & 0xFFu;
                }
                for (uint32_t layer = 0u; layer < 4u; ++layer) {
                    uint32_t kc = read_u16(LAYER0_BASE + layer * 0xFCu + off16);
                    if ((kc & 0xFFF0u) == LMACRO_KC_BASE) {
                        layer_mask |= 1u << (kc & 0x0Fu);
                    }
                }
            }
        }
    }
    uint32_t used = macro_used_mask(0u);
    pkt[0] = 0x5Cu;
    pkt[1] = 12u;
    pkt[2] = 0xA1u;
    pkt[4] = (uint8_t)status;
    pkt[5] = 0xF0u;
    pkt[6] = (uint8_t)target_hid;
    pkt[7] = (uint8_t)slot;
    pkt[8] = (uint8_t)act_cnt;
    pkt[9] = (uint8_t)mode_b;
    pkt[10] = (uint8_t)(used & 0xFFu);
    pkt[11] = (uint8_t)(used >> 8);
    pkt[12] = (uint8_t)(layer_mask & 0xFFu);
    pkt[13] = (uint8_t)(layer_mask >> 8);
    pkt[14] = 0u;
    pkt[15] = 0u;
    pkt[3] = FN_CALC_CHK(pkt);
}

/*
 * Hook #8D: cmd 0x1E trigger report (replaces BL sub_8049284 @ 0x080547B8 for unknown cmds).
 * Request : [5C, len, 1E, chk, op, arg]
 *   op 0: newest entry for physical key HID arg
 *   op 1: up to 6 newest entries (all keys), newest first
 *   op 2: clear the log
 * Reply   : [5C, len, 9E, chk, status, op, seq u16 LE, now_ms u16 LE, count, entries count x 8 B]
 *   status 0 OK, 1 bad HID / key not in matrix, 2 bad op
 *   entry  : [coord (row<<5|col), reason (1 normal, 2 intent, 3 rt, 4 rt_fast), raw_um u16 LE,
 *             v_mm_s u16 LE, t_ms u16 LE]
 * Every other unknown cmd still gets the stock [5C, 02, FF, chk, FF, cmd] reply.
 */
__attribute__((section(".text.upper_macro"), noinline, used))
void hook_cmd_default_c(uint8_t *pkt, uint32_t cmd) {
    if (cmd != 0x1Eu) {
        typedef void (*fn_def_t)(uint8_t *, uint32_t);
        ((fn_def_t)FN_SUB_8049284)(pkt, cmd);
        return;
    }
    uint32_t op = pkt[4];
    uint32_t arg = pkt[5];
    uint32_t status = 0u;
    uint32_t count = 0u;
    uint32_t want_coord = 0xFFu;
    uint32_t max_out = 0u;

    if (op == 0u) {
        status = 1u;
        if (arg != 0u && arg <= 0xE7u) {
            uint32_t coord = FN_FIND_COORD(LAYER0_ROM, 0u, read_u16(HID_TO_KC_ROM + (arg << 1)));
            if (coord != 0xFFu && (coord >> 5) < 6u && (coord & 0x1Fu) < 21u) {
                status = 0u;
                want_coord = coord;
                max_out = 1u;
            }
        }
    } else if (op == 1u) {
        max_out = 6u;
    } else if (op == 2u) {
        write_u32(TLOG_HDR_ADDR, 0u);
    } else {
        status = 2u;
    }

    uint32_t hdr = read_u32(TLOG_HDR_ADDR);
    uint32_t widx = hdr & 0xFFu;
    uint32_t have = (hdr >> 8) & 0xFFu;
    if (widx >= TLOG_ENTRIES) widx = 0u;
    if (have > TLOG_ENTRIES) have = TLOG_ENTRIES;

    for (uint32_t k = 0u; k < have && count < max_out; ++k) {
        uint32_t i = (widx + TLOG_ENTRIES - 1u - k) % TLOG_ENTRIES;
        uint32_t e = tlog_entry_addr(i);
        if (want_coord != 0xFFu && read_u8(e) != want_coord) {
            continue;
        }
        uint32_t off = 11u + count * 8u;
        for (uint32_t b = 0u; b < 8u; ++b) {
            pkt[off + b] = read_u8(e + b);
        }
        ++count;
    }

    uint32_t now_ms = macro_atomic_tick() >> 3;
    pkt[0] = 0x5Cu;
    pkt[1] = (uint8_t)(7u + count * 8u);
    pkt[2] = 0x9Eu;
    pkt[4] = (uint8_t)status;
    pkt[5] = (uint8_t)op;
    pkt[6] = (uint8_t)(hdr >> 16);
    pkt[7] = (uint8_t)(hdr >> 24);
    pkt[8] = (uint8_t)(now_ms & 0xFFu);
    pkt[9] = (uint8_t)((now_ms >> 8) & 0xFFu);
    pkt[10] = (uint8_t)count;
    pkt[3] = FN_CALC_CHK(pkt);
}
