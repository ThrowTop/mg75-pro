#include "guide.h"

#include <array>

namespace mg75::ui {
namespace {

constexpr std::array keyboardArticles = {
    Article{int(Doc::KeyboardLive), Doc::KeyboardLive, "Live 75% Hall Travel Monitor",
        "Shows live 1 um calibrated travel (cmd 0x12 page 2) and firmware actuation state (page 3) for every key on the MG75 PRO.",
        "Click or drag across keys to paint selection: dragging from an unselected key turns every touched key ON; dragging from a selected key turns them OFF. Clicking a selected key that is not focused focuses it. The focused key (header, sliders, Lab) is always the last key you picked. Use quick-select pills (A+D, WASD, All, Clear). The Actions tab maps one key at a time: a click selects only that key. Its Macro category plays a library macro from the key on the chosen layer (for example FN+F4), on App V1.1.10 firmware. On the Performance tab corner dots show Rapid Trigger (blue), Intent Trigger (orange), SOCD (purple), and SOCD Deepest Key (teal); on the Actions tab keys show their Standard or FN layer binding.",
        "0.00 mm to 3.50 mm calibrated range (word_80596E0 switch LUT).",
        "Close hid.irok.cc in your browser before launching mg75-pro so WebHID does not contend on the vendor channel."},
    Article{int(Doc::PressGraph), Doc::PressGraph, "Press Graph",
        "Shows how deep the focused key went over time, on the Performance tab. Deeper is lower. If the key is in a SOCD pair, both keys are drawn.",
        "The lines across are the actuation point and the Intent depth, taken from the sliders, so you can move a slider and compare it with your last real presses before you apply it. The shaded edges are the deadzones. A key's line is bright while it is pressed, orange when a velocity check fired it (Intent or Fast RT re-press), and purple while SOCD holds it back, holds it down after release, or lets both keys through. The bars below show what the PC received; the newest change of direction is timed in the header. The graph stops while the keys rest, and a thin vertical line marks where a rest was cut out.",
        "Depth is sampled a few hundred times a second, so very short changes can fall between two samples. The bars of a pair come from Windows Raw Input and are timed much more finely. Orange needs App V1.1.10.",
        "Pick 0.5 s to see SOCD overlaps of a few milliseconds, or 4 s for a whole strafing run."},
};

constexpr std::array actuationArticles = {
    Article{int(Doc::Actuation), Doc::Actuation, "Actuation Point",
        "Travel depth where a key registers on a normal or slow press (cmd 0x23 selector 4).",
        "In Fixed mode the key releases 0.05 mm above this depth. In Rapid Trigger mode, crossing this depth arms dynamic re-triggering until full release. With Intent Trigger enabled, this acts as the safe fallback for slow presses.",
        "0.10 mm to 3.40 mm (100 to 3400 um).",
        "1.60 mm paired with Intent Trigger at 0.60 mm lets you rest fingers freely while fast taps actuate early."},
    Article{int(Doc::RapidTrigger), Doc::RapidTrigger, "Rapid Trigger (RT)",
        "Dynamically releases and re-actuates the key based on travel direction rather than a fixed reset point (cmd 0x23 selectors 20 & 21).",
        "Once armed, lifting by RT Release immediately releases the key; pressing down again by RT Press re-actuates it. Custom firmware App V1.1.4+ removes the hidden stock +0.10 mm / 0.16 mm fast-press bottom-out RT penalty.",
        "0.01 mm to 2.00 mm.",
        "0.20 mm press / 0.20 mm release gives crisp CS2 counter-strafing with zero accidental chatter."},
    Article{int(Doc::Deadzones), Doc::Deadzones, "Top & Bottom Deadzones",
        "Safety margins at the top (rest) and bottom-out ends of switch travel (cmd 0x23 selectors 22 & 23).",
        "Top deadzone prevents resting-finger micro-jitters from re-triggering RT near rest. Bottom deadzone sets how far you must lift off bottom-out before RT release begins.",
        "0.00 mm to 1.00 mm.",
        "0.10 mm top and 0.10 mm bottom match calibrated MG75 PRO Hall switches well."},
    Article{int(Doc::RtBelowAct), Doc::RtBelowAct, "RT Below Actuation Only (App V1.1.11)",
        "Stops Rapid Trigger from re-pressing a key while it is shallower than its actuation point. Stock RT stays armed until the key returns to the top deadzone, so with 1.60 mm actuation a key let up to 0.40 mm and pushed down by RT Press fires at 0.40 mm. With this on, only Intent's velocity checks can fire a key above the actuation point.",
        "At or deeper than the actuation point, RT works as before. Above it, a plain RT re-press is blocked: the key presses again only when it reaches the actuation point (or, if it was released less than RT Press above the actuation point, RT Press below the trough). Intent's first press and its velocity-gated Fast RT re-press still work. RT Release, the top deadzone and SOCD are unchanged, so a key fired early by Intent can still be released by RT. Stored per key as cmd 0x23 selector 5 + 2000, next to Intent's rt_fast; applied with this card's Apply button.",
        "Needs App V1.1.11 firmware (the switch is disabled on older firmware, which would read the flag as Fast RT re-press off). Not available on DKS/MPT keys, which use selector 5 as a travel point. Reset turns it off.",
        "Pair it with Intent Trigger on movement keys: fast taps still fire early and RT stays crisp deep in the travel, but a slow hover near the top can no longer re-fire the key."},
};

constexpr std::array intentArticles = {
    Article{int(Doc::IntentTrigger), Doc::IntentTrigger, "Velocity Intent Trigger (App V1.1.6)",
        "Triggers actuation early at d_min when you press fast, while ignoring slow presses and resting fingers until the normal actuation point.",
        "Reads raw Hall ADC (0x20000360) directly with zero IIR lag, tracks downward velocity in mm/s over a 1.0 ms sliding window + 0.5 ms burst-start detector, requires 2 consecutive qualifying scans to reject EMI spikes, and snaps stock IIR states so Rapid Trigger latches cleanly.",
        "d_min: 0.05 to 2.00 mm; v_thresh: 5 to 1500 mm/s. Stored in cmd 0x23 selectors 5/6/7 within [5..3500] so settings survive cold boots.",
        "Start around d_min = 0.60 mm and v_thresh = 80-120 mm/s with normal actuation at 1.60 mm."},
    Article{int(Doc::IntentRtFast), Doc::IntentRtFast, "Velocity-Gated Fast RT Re-Press",
        "Optional shallower Rapid Trigger re-press threshold when moving downward fast mid-travel (cmd 0x23 selector 5).",
        "Selector 5 also holds the App V1.1.11 \"RT below actuation only\" flag (+2000); turning Intent off keeps that flag. When RT is active and the key is released mid-travel, hovering slowly uses your normal RT Press threshold, while a fast downward tap (>= v_thresh) can re-press at rt_fast (bypassing the 30-sample moving average lag).",
        "OFF (0) or 0.02 mm to 0.99 mm (must be smaller than normal RT Press to tighten it).",
        "Leave OFF first while tuning d_min and v_thresh; try 0.10 mm once your baseline feels dialed."},
};

constexpr std::array socdArticles = {
    Article{int(Doc::SocdDepthOverlap), Doc::SocdDepthOverlap, "Depth-Priority + Randomized Micro-Overlap (Submode 4)",
        "Custom App V1.1.5+ SOCD mode (cmd 0x2C mode 4): the deeper key wins with hysteresis, and every winner flip (including RT winner-release swaps) emits a natural micro-overlap tail.",
        "To choose the pair, click a key button in the SOCD card, then click the key on the keyboard. The two priority modes are named after the picked keys. When Overlap Max > Overlap Min, each transition draws a fresh duration in 0.125 ms ticks using an entropy-mixed PRNG (triangular bell or uniform), eliminating artificial 0 ms instant [A]->[D] swaps.",
        "Overlap: 0.0 to 31.875 ms (0.125 ms steps); Hysteresis: 10 to 630 um (10 um steps).",
        "1.0 to 8.0 ms Triangular with 100 um hysteresis produces a natural bell curve peaking near 4.0-4.5 ms."},
    Article{int(Doc::SocdBottomMode), Doc::SocdBottomMode, "Dual Bottom-Out Behavior",
        "Controls what happens when both paired keys are bottomed out within 0.10 mm of max travel (with 0.10 mm Schmitt exit hysteresis).",
        "Last-to-Bottom locks the most recently bottomed key without Hall depth-variance flickering. Both-Cancel emits both keys simultaneously (neutral stop in CS2) and snaps cleanly to the remaining key when one lifts.",
        "Bottom enter: max - 0.10 mm; exit: max - 0.20 mm.",
        "Use Both-Cancel for natural dual-hold counter-stops or Last-to-Bottom for strict single-direction priority."},
    Article{int(Doc::SocdDeepestKey), Doc::SocdDeepestKey, "Deepest Key (Hidden Stock Mode)",
        "A deepest-key-wins mode built into the stock firmware (KeyType 9, cmd 0x2D) that hid.irok.cc does not offer. The deeper key wins continuously, with zero overlap.",
        "Available on both stock App V1.1.0 and custom firmware. It uses 16 um depth resolution and has no micro-overlap.",
        "Symmetric pair configured via cmd 0x2D.",
        "Prefer Submode 4 Depth+Overlap on App V1.1.5+ for 1 um depth resolution and randomized micro-overlap."},
};

constexpr std::array calibrationArticles = {
    Article{int(Doc::Calibration), Doc::Calibration, "Hall Key Calibration",
        "Measures each switch's full bottom-out ADC value (min_cal) against its resting baseline (rest_cal).",
        "Press Start Calibration (cmd 0x00 sub 0x0C): keys turn red on the board and in the UI until pressed fully past the firmware's 620-count span threshold, turning green. Press Save & Exit (sub 0x0D) to write calibration to flash.",
        "Span = rest_cal - min_cal > 620 counts (calibrated keys typically read 1100-1350 counts).",
        "Calibrate after the first flash from stock, or from anything older than App V1.1.12: that flash erases calibration and profiles. Later flashes keep them."},
};

constexpr std::array globalArticles = {
    Article{int(Doc::PollingRate), Doc::PollingRate, "USB Polling Rate",
        "Configures the USB 2.0 High-Speed polling rate (cmd 0x00 sub 0x50). Each onboard slot has its own rate.",
        "Changing polling rate briefly re-enumerates USB with the matching High-Speed bInterval (125 us at 8000 Hz).",
        "Rates: 8000, 4000, 2000, 1000, 500, 250, 125 Hz.",
        "Keep 8000 Hz for minimal latency and 125 us micro-overlap resolution."},
    Article{int(Doc::Profiles), Doc::Profiles, "Profiles",
        "Manages the four slots stored in the keyboard (P1 to P4) and any number of profiles saved on this PC.",
        "A profile holds the whole slot: polling rate, lighting, Super-Responsive, raw ADC, every key's actuation, RT, deadzones and Intent, SOCD pairs, all four layers and macros. Applying one lists every change first, backs up the slot, writes it, switches away and back so the check reads flash, and returns to the slot you were on. The keyboard uses the other slot while it is read or written. That is why a slot shows what it held when the app last read it: Check Slots reads all four again. The Fn+F1-F4 switch puts the Profile 1-4 actions on every slot, on new profiles and on profiles you apply. It only takes keys that still have their factory Fn action or none; restoring a backup never adds them, and turning it off removes nothing.",
        "Per-key colours are included once you have painted that slot in the Lights tab; colours set elsewhere cannot be read. Not included: calibration (it belongs to the keyboard, not the slot), and DKS, MPT, Mod-Tap, Toggle, End and Combo keys, which become normal keys with a warning. Macros need App V1.1.10.",
        "Profiles are JSON files in %APPDATA%\\mg75-pro\\profiles. Automatic backups are in the backups folder there and are kept until you delete them."},
    Article{int(Doc::Lighting), Doc::Lighting, "RGB Lighting & Super-Responsive Mode",
        "Controls the global RGB lighting block (cmd 0x18) and Super-Responsive Mode (r[41] bit 4 -> RAM 0x2000E748).",
        "Preserves all other firmware bytes in the 44-byte config block on every write. Stock App V1.1.0 never reads bit 4, but custom App V1.1.7+ hooks it to bypass stock's <0.50 mm choke, replace dual 1/8 IIR with a 1-stage 1/2 EMA, bypass the 1/256 + 30-sample global-index RT gate (sub_8043880), freeze dynamic RGB animations, and throttle the KB loop's 16.67 us SysTick yield to 1-in-16 passes (saving ~1-2.5 ms on RT releases and non-Intent keys without reducing 12-bit precision).",
        "The Lights tab writes every change at once and the keyboard saves it. Click an effect or a saved light to show it on the active slot. Custom Per-Key opens the keyboard for painting: pick a brush colour, then click or drag. The well opens the colour picker (type or paste a hex code there); the + button keeps the current colour in the row, and a right click replaces or removes one. Colours painted by another app cannot be read, so your first stroke replaces them all. The keyboard draws painted keys on top of every other effect, so the app clears them there while another effect is on and paints them again when you go back to Custom Per-Key; switching to Custom Per-Key with FN keys shows dark keys until then. Saved lights are JSON files in %APPDATA%\\mg75-pro\\lights. The Super-Responsive switch is in Device & Performance.",
        "Enable Super-Responsive on App V1.1.7+ for lowest RT turnaround latency and cooler static LEDs. Moving effects then show one still picture."},
    Article{int(Doc::RawAdc), Doc::RawAdc, "1-Frame Raw Hall ADC (App V1.1.9)",
        "Custom App V1.1.9 (cmd 0x18 r[41] bit 5): the firmware uses each Hall ADC frame as it arrives instead of averaging 4 DMA frames first.",
        "Skipping the average saves about 0.14-0.27 ms of scan latency. Resting noise roughly doubles, from about 11 um to about 22 um peak-to-peak. It works on its own or together with Super-Responsive Mode, and it writes as soon as you flip the switch.",
        "Off by default. Needs App V1.1.9; the switch is disabled on older firmware, where the app never touches bit 5.",
        "A/B test it: watch a resting key in the Keyboard live view with it off and on. If the extra noise makes tight RT or deadzone settings chatter, raise them a little or leave it off."},
};

constexpr std::array labArticles = {
    Article{int(Doc::LabTools), Doc::LabTools, "Lab & Diagnostics Console",
        "Native C++23 hardware diagnostics: USB hub descriptor inspector, velocity/Intent verifier, SOCD overlap analyzer, and raw JingTai V1 packet console.",
        "USB Inspector queries the parent hub via Win32 IOCTLs (read-only). Velocity & Intent Verifier measures 1 um downward speed (mm/s). On firmware older than App V1.1.10 it polls as fast as USB allows and guesses each trigger as Intent Early, Normal Fallback, or RT Re-Press from host depth and speed. On App V1.1.10+ that guess is replaced by the keyboard's own trigger report for Intent-enabled keys: the reason (normal, intent, rt, rt_fast), depth and speed the firmware measured for each press, which is exact where the host estimate is approximate. On App V1.1.10 the reported Intent speed is re-measured one scan after the trigger, so the \"Intent, v < gate\" counter can count presses that were fine; from App V1.1.11 it is the speed of the check that confirmed the trigger, so any count there is a real anomaly. SOCD Analyzer measures post-SOCD OS key flip overlaps and plots a 0.5 ms histogram. Raw Console logs TX/RX packets on 0xFFA0 and lets you send framed commands.",
        "Safety guard hard-blocks DFU/bootloader/flash opcodes (0x0A-0x0E) and factory reset (cmd 0x00 sub 0x11).",
        "Use Early (0.1-0.6 mm) Peak Speed to tune your Intent velocity gate above resting/slow speed and below fast taps."},
};

constexpr std::array topicList = {
    TopicInfo{Topic::Keyboard, "Keyboard & Live View", "keyboard", keyboardArticles},
    TopicInfo{Topic::Actuation, "Actuation & Rapid Trigger", "slider.vertical.3", actuationArticles},
    TopicInfo{Topic::Intent, "Velocity Intent Trigger", "bolt.fill", intentArticles},
    TopicInfo{Topic::Socd, "SOCD", "arrow.left.arrow.right", socdArticles},
    TopicInfo{Topic::Calibration, "Hall Calibration", "scope", calibrationArticles},
    TopicInfo{Topic::Global, "Global & Lighting", "sun.max.fill", globalArticles},
    TopicInfo{Topic::Lab, "Lab & Console", "waveform", labArticles},
};

} // namespace

std::span<const TopicInfo> topics() { return topicList; }

const TopicInfo& topicInfo(Topic topic) {
    for (const auto& t : topicList)
        if (t.topic == topic)
            return t;
    return topicList.front();
}

Topic topicOf(Doc doc) {
    for (const auto& t : topicList)
        for (const auto& a : t.articles)
            if (a.doc == doc)
                return t.topic;
    return Topic::Keyboard;
}

} // namespace mg75::ui
