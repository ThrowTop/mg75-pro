#pragma once

#include "app_settings.h"
#include "aui.h"
#include "guide.h"
#include "guide_view.h"
#include "keycodes.h"
#include "keymap.h"
#include "lab_analyzer.h"
#include "lights.h"
#include "live_monitor.h"
#include "macro_dsl.h"
#include "macro_store.h"
#include "mg75.h"
#include "press_trace.h"
#include "profile.h"
#include "profile_store.h"
#include "usb_info.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace mg75::ui {

using SelectionMask = std::array<bool, keyCount>;

inline constexpr std::array<const char*, ledEffectCount> ledEffectNames = {
    "Static",             // 0
    "Saturated Style",    // 1
    "Seven-Color Fall",   // 2
    "Prosperity",         // 3
    "Spinning Windmill",  // 4
    "Scanning",           // 5
    "Rainbow Dream",      // 6
    "Rainbow Wheel",      // 7
    "Breathing Rhythm",   // 8
    "Rainbow Cluster",    // 9
    "Horizontal Cycle",   // 10
    "Sine Wave",          // 11
    "Wave Motion",        // 12
    "Rainbow Beacon",     // 13
    "Starry",             // 14
    "Candy Raindrop",     // 15
    "Pixel Flow",         // 16
    "Click Highlight",    // 17
    "Shadow Chase",       // 18
    "Instant Flash",      // 19
    "Key Ripple",         // 20
    "Custom Per-Key",     // 21
};

enum Section : int {
    SectionPerformance = 0,
    SectionActions = 1,
    SectionMacros = 2,
    SectionCalibrate = 3,
    SectionDevice = 4,
    SectionLab = 5,
    SectionProfiles = 6,
    SectionLights = 7,
};

// One line of the Profiles tab. The settings themselves stay in Mg75Model::stored_.
struct ProfileRow {
    std::string name;
    bool backup = false;
    std::string summary;
    std::string error;

    bool operator==(const ProfileRow&) const = default;
};

// What the app knows about an onboard slot, from the last time it was read.
struct SlotInfo {
    bool known = false;
    std::string summary; // "" = factory settings
    int missingKeys = 0; // profile keys (Fn+F1..F4) that could be added

    bool operator==(const SlotInfo&) const = default;
};

struct RenameTarget {
    enum Kind { None, Slot, Stored } kind = None;
    int index = 0;

    bool operator==(const RenameTarget&) const = default;
};

struct ApplyPreview {
    std::string source;
    std::string target;
    int slot = 0;
    std::vector<std::string> warnings;
    std::vector<ProfileChange> changes;

    bool operator==(const ApplyPreview&) const = default;
};

enum class SelectionPreset : std::uint8_t { AD, WASD, All, Clear };

enum class SocdLiveState : std::uint8_t {
    None = 0,       // Normal active/resting key (or winning single SOCD key -> Green)
    Suppressed = 1, // Physically actuated, disabled by SOCD -> Purple
    BothActive = 2, // SOCD pair both outputting simultaneously (Both-Cancel / overlap) -> Purple
    OverlapTail = 3 // Physically released, held by SOCD micro-overlap tail -> Purple
};

enum class NumField : std::uint8_t {
    ActDepth,
    RtPress,
    RtRelease,
    TopDz,
    BotDz,
    IntentDMin,
    IntentVThresh,
    IntentRtFast,
    SocdOvMin,
    SocdOvMax,
    SocdHyst,
    Count,
};

inline constexpr std::size_t fieldSlot(NumField f) {
    return static_cast<std::size_t>(f);
}

inline constexpr std::size_t fieldCount = fieldSlot(NumField::Count);

struct FieldSpec {
    double minVal;
    double maxVal;
    double sliderMax;
    double snapStep;
    int decimals;
    const char* unit;
    bool showTicks; // Only true when discrete options <= 10
};

inline constexpr FieldSpec specOf(NumField f) {
    switch (f) {
    case NumField::ActDepth:      return {0.10, 3.40,   3.40,  0.01,  2, "mm",   false};
    case NumField::RtPress:       return {0.01, 2.00,   1.50,  0.01,  2, "mm",   false};
    case NumField::RtRelease:     return {0.01, 2.00,   1.50,  0.01,  2, "mm",   false};
    case NumField::TopDz:         return {0.00, 1.00,   0.80,  0.01,  2, "mm",   false};
    case NumField::BotDz:         return {0.00, 1.00,   0.80,  0.01,  2, "mm",   false};
    case NumField::IntentDMin:    return {0.05, 2.00,   2.00,  0.01,  2, "mm",   false};
    case NumField::IntentVThresh: return {5.0,  1500.0, 500.0, 1.0,   0, "mm/s", false};
    case NumField::IntentRtFast:  return {0.02, 0.99,   0.50,  0.01,  2, "mm",   false};
    case NumField::SocdOvMin:     return {0.0,  31.875, 20.0,  0.125, 2, "ms",   false};
    case NumField::SocdOvMax:     return {0.0,  31.875, 20.0,  0.125, 2, "ms",   false};
    case NumField::SocdHyst:      return {10.0, 630.0,  300.0, 10.0,  0, "um",   false};
    case NumField::Count:         break;
    }
    return {0.0, 1.0, 1.0, 1.0, 0, "", false};
}

inline double snapField(NumField f, double v) {
    const auto s = specOf(f);
    v = std::clamp(v, s.minVal, s.maxVal);
    if (s.snapStep > 0.0)
        v = std::round(v / s.snapStep) * s.snapStep;
    return std::clamp(v, s.minVal, s.maxVal);
}

inline std::string formatField(NumField f, double v) {
    const auto s = specOf(f);
    if (s.decimals <= 0)
        return std::format("{:.0f}", v);
    if (f == NumField::SocdOvMin || f == NumField::SocdOvMax) {
        const int ticks = static_cast<int>(std::lround(v / 0.125));
        if ((ticks & 1) != 0)
            return std::format("{:.3f}", ticks * 0.125);
    }
    return std::format("{:.{}f}", v, s.decimals);
}

inline std::optional<double> parseNumber(std::string text) {
    for (std::size_t at; (at = text.find("\xE2\x88\x92")) != std::string::npos;)
        text.replace(at, 3, "-");
    const auto begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos)
        return std::nullopt;
    double value = 0;
    const auto [end, err] = std::from_chars(text.data() + begin, text.data() + text.size(), value);
    if (err != std::errc{} || !std::isfinite(value))
        return std::nullopt;
    return value;
}

inline SelectionMask makeMask(std::initializer_list<std::uint8_t> hids) {
    SelectionMask m{};
    for (std::uint8_t h : hids)
        if (const auto idx = findKeyByHid(h))
            m[*idx] = true;
    return m;
}

inline std::size_t firstSelected(const SelectionMask& sel) {
    for (std::size_t i = 0; i < keyCount; ++i)
        if (sel[i] && keymap[i].configurable)
            return i;
    return 46; // 'A'
}

inline std::string selectionSummary(const SelectionMask& sel) {
    int n = 0;
    std::string names;
    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!sel[i] || !keymap[i].configurable)
            continue;
        if (n < 5) {
            if (!names.empty())
                names += ", ";
            names += keymap[i].name;
        }
        ++n;
    }
    if (n == 0)
        return "No key selected";
    if (n > 5)
        return std::format("{} keys ({}, …)", n, names);
    return std::format("{} ({})", names, n == 1 ? "1 key" : std::format("{} keys", n));
}

// Fine-grained @Observable model (keetv2 style): every view reads only the exact
// ObservationTracked properties it renders, so pressing a key invalidates only
// that single KeyCapView, dragging a slider invalidates only that single row,
// and idle state / window resize / sidebar toggle run zero body rebuilds.
class Mg75Model {
public:
    // Navigation & chrome
    aui::ObservationTracked<int> activeTab = int(SectionPerformance);
    aui::ObservationTracked<bool> showActionMap = false;
    aui::ObservationTracked<int> actionLayer = 0; // 0 = Standard (sel 0), 1 = FN (sel 1)
    aui::ObservationTracked<int> actionGroup = 0; // ActionGroup
    aui::ObservationTracked<std::optional<std::uint16_t>> pendingActionCode;
    aui::ObservationTracked<std::string> pendingMacroName; // Actions tab: library macro picked as the action
    aui::ObservationTracked<MacroSlotNames> macroSlotNames = loadMacroSlotNames();
    aui::ObservationTracked<Topic> topic = Topic::Keyboard;
    aui::ObservationTracked<GuideTarget> guideTarget;
    aui::ObservationTracked<aui::NavigationSplitViewVisibility> columns =
        aui::NavigationSplitViewVisibility::DetailOnly;
    aui::ObservationTracked<bool> confirmingPaste = false;

    // Profiles tab
    aui::ObservationTracked<std::vector<ProfileRow>> profileRows;
    aui::ObservationTracked<SlotNames> slotNames = loadSlotNames();
    std::array<aui::ObservationTracked<SlotInfo>, slotCount> slotInfo{};
    aui::ObservationTracked<AppSettings> settings = loadAppSettings();
    aui::ObservationTracked<RenameTarget> renaming;
    aui::ObservationTracked<std::string> renameText;
    aui::ObservationTracked<ApplyPreview> applyPreview;
    aui::ObservationTracked<bool> showingApplyPreview = false;
    aui::ObservationTracked<bool> importingProfile = false;
    aui::ObservationTracked<bool> confirmingDelete = false;
    aui::ObservationTracked<std::string> deleteName;

    // Connection / device status
    aui::ObservationTracked<bool> connected = false;
    aui::ObservationTracked<bool> busy = false;
    aui::ObservationTracked<std::string> statusText = std::string("Connecting…");
    aui::ObservationTracked<std::string> error;
    aui::ObservationTracked<std::string> note;
    aui::ObservationTracked<bool> noteError = false;
    aui::ObservationTracked<bool> liveRunning = false;
    aui::ObservationTracked<bool> calibrating = false;
    aui::ObservationTracked<bool> showCalibration = false;
    aui::ObservationTracked<std::string> firmwareVersion;
    aui::ObservationTracked<bool> fwV119 = false; // App V1.1.9+: raw ADC toggle, 16 macro slots, macro engine v2
    aui::ObservationTracked<bool> fwV1110 = false; // App V1.1.10+: cmd 0x1E trigger report, layer macros
    aui::ObservationTracked<bool> fwV1111 = false; // App V1.1.11+: RT below actuation only, cmd 0x1E decision speed
    aui::ObservationTracked<int> pollingRateIdx = 0;
    aui::ObservationTracked<int> profileIndex = 0;
    aui::ObservationTracked<int> calibratedCount = 0;
    aui::ObservationTracked<std::vector<SocdPair>> socdPairs;
    aui::ObservationTracked<std::vector<MacroKeyBinding>> macroBindings;

    // Macro IDE state (observed ONLY by Macros views!)
    aui::ObservationTracked<std::vector<SavedMacroFile>> macroFiles;
    aui::ObservationTracked<int> selectedMacroIdx = 0;
    aui::ObservationTracked<std::string> macroName = std::string("Quick Tap");
    aui::ObservationTracked<std::string> macroSource;
    aui::ObservationTracked<bool> macroDirty = false;
    aui::ObservationTracked<int> macroTargetKeyIdx = 0; // Key index to bind macro to
    aui::ObservationTracked<int> macroUiMode = 0;       // 0=Once, 1=Repeat, 2=Toggle, 3=Hold, 4=HoldFinish
    aui::ObservationTracked<std::string> macroRepeatText = std::string("2");
    aui::ObservationTracked<std::string> macroIntervalText = std::string("0");
    aui::ObservationTracked<bool> macroExclusive = false;
    aui::ObservationTracked<bool> macroShowHelp = false;
    aui::ObservationTracked<MacroCompileResult> macroCompile;

    // Per-key retained state (each key observed independently!)
    std::array<aui::ObservationTracked<std::uint16_t>, keyCount> liveDepth{};
    std::array<aui::ObservationTracked<bool>, keyCount> livePressed{};
    std::array<aui::ObservationTracked<SocdLiveState>, keyCount> liveSocdState{};
    std::array<aui::ObservationTracked<bool>, keyCount> keySelected{};
    std::array<aui::ObservationTracked<KeyConfig>, keyCount> keyConfig{};
    std::array<aui::ObservationTracked<bool>, keyCount> keyCalibrated{};
    std::array<aui::ObservationTracked<std::uint16_t>, keyCount> keyRestCal{};
    std::array<aui::ObservationTracked<std::uint16_t>, keyCount> keyMinCal{};

    // Selection summary (read only by keyboard header & Apply button counts)
    aui::ObservationTracked<std::size_t> primaryKey = 46; // 'A'
    aui::ObservationTracked<int> selectedCount = 2;
    aui::ObservationTracked<std::string> selectionText = std::string("A, D (2 keys)");

    // Non-numeric drafts (each observed only by its own section)
    aui::ObservationTracked<int> actModeIdx = 2;
    aui::ObservationTracked<bool> intentEnabled = false;
    aui::ObservationTracked<bool> intentRtFastOn = false;
    aui::ObservationTracked<bool> rtBelowActOnly = false; // App V1.1.11+ per-key flag (sel 5 + 2000)
    aui::ObservationTracked<int> socdKeyAIdx = 46;
    aui::ObservationTracked<int> socdKeyBIdx = 48;
    aui::ObservationTracked<int> socdPick = -1; // 0 / 1: the next key clicked on the board becomes key A / B
    aui::ObservationTracked<int> socdMode = 4; // 0..4 = cmd 0x2C modes, 5 = Deepest Key (cmd 0x2D)
    aui::ObservationTracked<int> socdDist = 0;
    aui::ObservationTracked<int> socdBottomMode = 1;
    aui::ObservationTracked<bool> superResponsive = false;
    aui::ObservationTracked<bool> rawAdc = false;

    // Lights tab. `light` is what the keyboard shows; changes are written as they are made.
    aui::ObservationTracked<LightSettings> light;
    aui::ObservationTracked<std::vector<LightLook>> lightLooks;
    std::array<aui::ObservationTracked<std::uint32_t>, keyCount> keyColor{}; // the app's copy, active slot
    aui::ObservationTracked<bool> keyColorsKnown = false;
    aui::ObservationTracked<std::uint32_t> brushColor = 0xFF0000u;
    aui::ObservationTracked<int> renamingLook = -1;
    aui::ObservationTracked<std::string> lookNameText;
    aui::ObservationTracked<bool> confirmingDeleteLook = false;
    aui::ObservationTracked<bool> confirmingKeyLook = false;
    aui::ObservationTracked<std::string> deleteLookName;

    // Per-field numeric value & text-box edit state (each row observes ONLY its own slot!)
    std::array<aui::ObservationTracked<double>, fieldCount> fieldVal{};
    std::array<aui::ObservationTracked<std::optional<std::string>>, fieldCount> fieldEdit{};
    std::array<aui::ObservationTracked<bool>, fieldCount> fieldInvalid{};

    // Press graph (Performance tab). The recording itself stays in the LiveMonitor.
    static constexpr std::array<double, 4> traceWindowsMs{500, 1000, 2000, 4000};
    aui::ObservationTracked<int> traceTick = 0; // bumped when there is something new to draw
    aui::ObservationTracked<int> traceWindowIdx = 1;
    aui::ObservationTracked<std::array<int, 2>> traceKeys = std::array{-1, -1};

    // Lab / Console tab state (observed ONLY by Lab views!)
    aui::ObservationTracked<UsbLinkInfo> usbInfo;
    aui::ObservationTracked<bool> usbBusy = false;
    aui::ObservationTracked<LabSnapshot> labSnap;
    aui::ObservationTracked<std::vector<PacketLogEntry>> packetLogs;
    aui::ObservationTracked<bool> logTelemetry = false;
    aui::ObservationTracked<std::string> rawCmdInput = std::string("5c 00 01 00 00");
    aui::ObservationTracked<std::string> rawCmdStatus;
    aui::ObservationTracked<bool> rawCmdError = false;

    Mg75Model() {
        fieldVal[fieldSlot(NumField::ActDepth)] = 1.60;
        fieldVal[fieldSlot(NumField::RtPress)] = 0.20;
        fieldVal[fieldSlot(NumField::RtRelease)] = 0.20;
        fieldVal[fieldSlot(NumField::TopDz)] = 0.10;
        fieldVal[fieldSlot(NumField::BotDz)] = 0.10;
        fieldVal[fieldSlot(NumField::IntentDMin)] = 0.60;
        fieldVal[fieldSlot(NumField::IntentVThresh)] = 80.0;
        fieldVal[fieldSlot(NumField::IntentRtFast)] = 0.10;
        fieldVal[fieldSlot(NumField::SocdOvMin)] = 1.0;
        fieldVal[fieldSlot(NumField::SocdOvMax)] = 8.0;
        fieldVal[fieldSlot(NumField::SocdHyst)] = 100.0;
        socdPartner_.fill(-1);
        for (int s = 0; s < slotCount; ++s)
            showSlotInfo(s);
        applySelectionMask(makeMask({0x04, 0x07}), false);
        reloadMacroLibrary(0);
        setPacketLogNotifier(&Mg75Model::onPacketLoggedStatic, this);
    }

    ~Mg75Model() {
        setPacketLogNotifier(nullptr, nullptr);
        alive_->store(false, std::memory_order_release);
        monitor_.reset();
    }

    Mg75Model(const Mg75Model&) = delete;
    Mg75Model& operator=(const Mg75Model&) = delete;

    GuideLink guideLink() {
        return {aui::Binding<Topic>(topic), aui::Binding<GuideTarget>(guideTarget),
            aui::Binding<aui::NavigationSplitViewVisibility>(columns)};
    }

    void setTab(int tab) {
        activeTab = tab;
        cancelSocdPick();
        const bool showCal = calibrating.get() || tab == SectionCalibrate;
        if (showCalibration.get() != showCal)
            showCalibration = showCal;
        const bool isActions = (tab == SectionActions);
        if (showActionMap.get() != isActions)
            showActionMap = isActions;
        if (isActions && selectedCount.get() > 1)
            collapseToFocus();
        if (tab == SectionProfiles) {
            reloadProfiles();
            readActiveSlot();
        }
        if (tab == SectionLights)
            reloadLooks();
        const bool isLab = (tab == SectionLab);
        labTabActive_.store(isLab, std::memory_order_relaxed);
        if (monitor_) {
            monitor_->setLabEnabled(isLab);
            monitor_->setTraceEnabled(tab == SectionPerformance);
        }
        if (isLab) {
            packetLogs = recentPacketLogs();
            if (usbInfo.get().portNumber == 0 && usbInfo.get().error.empty() && !usbBusy.get())
                refreshUsbInfo();
            syncLabConfig();
        }
    }

    // -----------------------------------------------------------------------
    // Numeric field editing

    double fieldValue(NumField f) const {
        return fieldVal[fieldSlot(f)].get();
    }

    void setFieldValue(NumField f, double raw) {
        const double v = snapField(f, raw);
        const std::size_t idx = fieldSlot(f);
        if (std::abs(fieldVal[idx].get() - v) > 1e-9)
            fieldVal[idx] = v;
        if (f == NumField::SocdOvMin && fieldVal[fieldSlot(NumField::SocdOvMax)].get() < v)
            fieldVal[fieldSlot(NumField::SocdOvMax)] = v;
        else if (f == NumField::SocdOvMax && v < fieldVal[fieldSlot(NumField::SocdOvMin)].get())
            fieldVal[idx] = fieldVal[fieldSlot(NumField::SocdOvMin)].get();
    }

    void clearEdit(NumField f) {
        const std::size_t idx = fieldSlot(f);
        if (fieldEdit[idx].get().has_value())
            fieldEdit[idx] = std::optional<std::string>{};
        if (fieldInvalid[idx].get())
            fieldInvalid[idx] = false;
    }

    void clearAllEdits() {
        for (std::size_t i = 0; i < fieldCount; ++i) {
            if (fieldEdit[i].get().has_value())
                fieldEdit[i] = std::optional<std::string>{};
            if (fieldInvalid[i].get())
                fieldInvalid[i] = false;
        }
    }

    void submitField(NumField f) {
        const std::size_t idx = fieldSlot(f);
        const auto ed = fieldEdit[idx].get();
        if (!ed)
            return;
        const auto parsed = parseNumber(*ed);
        if (!parsed) {
            fieldInvalid[idx] = true;
            return;
        }
        fieldEdit[idx] = std::optional<std::string>{};
        fieldInvalid[idx] = false;
        setFieldValue(f, *parsed);
    }

    void commitFields(std::initializer_list<NumField> list) {
        for (NumField f : list)
            submitField(f);
    }

    // -----------------------------------------------------------------------
    // Selection

    std::vector<std::uint8_t> selectedHids() const {
        std::vector<std::uint8_t> out;
        for (std::size_t i = 0; i < keyCount; ++i)
            if (selectionMask_[i] && keymap[i].configurable)
                out.push_back(keymap[i].hid);
        return out;
    }

    // The focused key (primaryKey: header, sliders, Lab) is the most recently selected key.
    // selectionOrder_ keeps the selected keys oldest first, so deselecting the focused key
    // falls back to the one selected before it.
    void applySelectionMask(const SelectionMask& next, bool syncDrafts = true) {
        bool any = false;
        for (std::size_t i = 0; i < keyCount; ++i) {
            const bool on = next[i] && keymap[i].configurable;
            any = any || on;
            if (selectionMask_[i] != on) {
                selectionMask_[i] = on;
                keySelected[i] = on;
            }
        }
        // A preset or wholesale change keeps the current focus if it is still selected;
        // otherwise its first key (in keymap order) takes the focus.
        std::erase_if(selectionOrder_, [this](std::size_t i) { return !selectionMask_[i]; });
        for (std::size_t i = keyCount; i-- > 0;)
            if (selectionMask_[i] && std::find(selectionOrder_.begin(), selectionOrder_.end(), i) == selectionOrder_.end())
                selectionOrder_.insert(selectionOrder_.begin(), i);
        if (any && !selectionMask_[primaryKey.get()])
            moveFocusTo(firstSelected(selectionMask_));
        selectionChanged(syncDrafts && any);
    }

    void setKeySelected(std::size_t idx, bool on, bool syncDrafts = false) {
        if (idx >= keyCount || !keymap[idx].configurable)
            return;
        if (selectionMask_[idx] != on) {
            selectionMask_[idx] = on;
            keySelected[idx] = on;
        }
        std::erase(selectionOrder_, idx);
        if (on)
            moveFocusTo(idx);
        else if (primaryKey.get() == idx && !selectionOrder_.empty())
            moveFocusTo(selectionOrder_.back());
        selectionChanged(syncDrafts);
    }

    void selectOnly(std::size_t idx) {
        if (idx >= keyCount || !keymap[idx].configurable)
            return;
        SelectionMask one{};
        one[idx] = true;
        applySelectionMask(one, false);
        moveFocusTo(idx);
        selectionChanged(true);
    }

    // Actions tab: one key at a time. Any other selection collapses to the focused key.
    bool singleSelect() const { return activeTab.get() == SectionActions; }

    void collapseToFocus() {
        SelectionMask one{};
        one[primaryKey.get()] = true;
        applySelectionMask(one, true);
    }

    void moveFocusTo(std::size_t idx) {
        std::erase(selectionOrder_, idx);
        if (selectionMask_[idx])
            selectionOrder_.push_back(idx);
        if (primaryKey.get() != idx)
            primaryKey = idx;
    }

    void selectionChanged(bool syncDrafts) {
        int count = 0;
        for (std::size_t i = 0; i < keyCount; ++i)
            if (selectionMask_[i] && keymap[i].configurable)
                ++count;
        if (selectedCount.get() != count)
            selectedCount = count;
        selectionText = selectionSummary(selectionMask_);
        if (syncDrafts && snapshot_)
            syncKeyDraftsFromSnapshot(primaryKey.get());
        syncLabConfig();
    }

    void setPlateLayout(float pad, float scale) {
        platePad_ = pad;
        plateScale_ = scale;
    }

    std::optional<std::size_t> hitTestKey(float x, float y, bool withFn = false) const {
        for (std::size_t i = 0; i < keyCount; ++i) {
            const auto& k = keymap[i];
            if (!k.configurable && !withFn)
                continue;
            const float x0 = platePad_ + k.x * plateScale_;
            const float y0 = platePad_ + k.y * plateScale_;
            const float x1 = x0 + k.w * plateScale_;
            const float y1 = y0 + k.h * plateScale_;
            if (x >= x0 && x <= x1 && y >= y0 && y <= y1)
                return i;
        }
        return std::nullopt;
    }

    void handlePlateDragChanged(float startX, float startY, float curX, float curY) {
        if (activeTab.get() == SectionLights) {
            brushDragChanged(startX, startY, curX, curY);
            return;
        }
        if (socdPickStroke_)
            return;
        if (socdPick.get() >= 0) {
            socdPickStroke_ = true; // the rest of this press must not paint the selection
            if (const auto hit = hitTestKey(startX, startY))
                pickSocdKey(int(*hit));
            return;
        }
        if (!paintActive_) {
            paintActive_ = true;
            paintLastX_ = curX;
            paintLastY_ = curY;
            auto first = hitTestKey(startX, startY);
            if (!first)
                first = hitTestKey(curX, curY);
            if (first) {
                paintLastKey_ = *first;
                if (singleSelect()) {
                    paintTarget_ = true;
                    selectOnly(*first);
                } else if (selectionMask_[*first] && primaryKey.get() != *first) {
                    // A click on a selected key that is not focused focuses it; a drag from it adds keys.
                    paintTarget_ = true;
                    moveFocusTo(*first);
                    selectionChanged(true);
                } else {
                    paintTarget_ = !selectionMask_[*first];
                    setKeySelected(*first, paintTarget_, true);
                }
            } else {
                paintTarget_ = true;
                paintLastKey_ = keyCount;
            }
            return;
        }

        const float dx = curX - paintLastX_;
        const float dy = curY - paintLastY_;
        const float dist = std::hypot(dx, dy);
        const int steps = std::max(1, static_cast<int>(std::ceil(dist / 6.0f)));
        for (int s = 1; s <= steps; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(steps);
            const float px = paintLastX_ + dx * t;
            const float py = paintLastY_ + dy * t;
            if (const auto hit = hitTestKey(px, py)) {
                if (selectionMask_[*hit] != paintTarget_ || *hit != paintLastKey_) {
                    paintLastKey_ = *hit;
                    if (singleSelect())
                        selectOnly(*hit); // latest key under the pointer wins
                    else
                        setKeySelected(*hit, paintTarget_, false);
                }
            }
        }
        paintLastX_ = curX;
        paintLastY_ = curY;
    }

    void handlePlateDragEnded() {
        if (brushStroke_) {
            brushDragEnded();
            return;
        }
        if (socdPickStroke_) {
            socdPickStroke_ = false;
            return;
        }
        paintActive_ = false;
        paintLastKey_ = keyCount;
        if (snapshot_)
            syncKeyDraftsFromSnapshot(primaryKey.get());
    }

    void handleKeyClick(std::size_t idx, bool multi) {
        if (idx >= keyCount || !keymap[idx].configurable)
            return;
        if (multi && !singleSelect())
            setKeySelected(idx, !selectionMask_[idx], true);
        else
            selectOnly(idx);
    }

    void applyPreset(SelectionPreset preset) {
        if (preset == SelectionPreset::AD) {
            applySelectionMask(makeMask({0x04, 0x07}), true);
        } else if (preset == SelectionPreset::WASD) {
            applySelectionMask(makeMask({0x1A, 0x04, 0x16, 0x07}), true);
        } else if (preset == SelectionPreset::Clear) {
            SelectionMask none{};
            applySelectionMask(none, false);
        } else {
            SelectionMask all{};
            for (std::size_t i = 0; i < keyCount; ++i)
                all[i] = keymap[i].configurable;
            applySelectionMask(all, true);
        }
    }

    void loadSocdPair(std::size_t pairIdx) {
        if (!snapshot_ || pairIdx >= snapshot_->socdPairs.size())
            return;
        cancelSocdPick();
        applySocdDraft(snapshot_->socdPairs[pairIdx]);
        const auto& p = snapshot_->socdPairs[pairIdx];
        applySelectionMask(makeMask({p.keyA, p.keyB}), true);
    }

    // Clicking the key button that is already waiting cancels it.
    void toggleSocdPick(int side) { socdPick = socdPick.get() == side ? -1 : side; }

    void cancelSocdPick() {
        if (socdPick.get() != -1)
            socdPick = -1;
    }

    // Picking the pair's other key swaps the two, so the pair always has two different keys.
    void pickSocdKey(int idx) {
        const bool sideB = socdPick.get() == 1;
        cancelSocdPick();
        auto& mine = sideB ? socdKeyBIdx : socdKeyAIdx;
        auto& other = sideB ? socdKeyAIdx : socdKeyBIdx;
        if (other.get() == idx)
            other = mine.get();
        mine = idx;
    }

    // -----------------------------------------------------------------------
    // Event-driven LiveMonitor (coalesced push to main thread, zero idle work)

    void startLive() {
        if (monitor_)
            return;
        auto alive = alive_;
        monitor_ = std::make_unique<LiveMonitor>(
            [this, alive](const TelemetryFrame& frame) {
                if (!alive->load(std::memory_order_acquire))
                    return;
                {
                    std::scoped_lock lock(pendingMutex_);
                    pendingFrame_ = frame;
                }
                if (!pendingScheduled_.exchange(true, std::memory_order_acq_rel)) {
                    aui::DispatchQueue::main.async([this, alive] {
                        pendingScheduled_.store(false, std::memory_order_release);
                        if (!alive->load(std::memory_order_acquire))
                            return;
                        TelemetryFrame f;
                        {
                            std::scoped_lock lock(pendingMutex_);
                            f = pendingFrame_;
                        }
                        applyTelemetryOnMain(f);
                    });
                }
            },
            [this, alive](const LabSnapshot& snap) {
                if (!alive->load(std::memory_order_acquire) || !labTabActive_.load(std::memory_order_relaxed))
                    return;
                {
                    std::scoped_lock lock(pendingLabMutex_);
                    pendingLab_ = snap;
                }
                if (!pendingLabScheduled_.exchange(true, std::memory_order_acq_rel)) {
                    aui::DispatchQueue::main.async([this, alive] {
                        pendingLabScheduled_.store(false, std::memory_order_release);
                        if (!alive->load(std::memory_order_acquire))
                            return;
                        LabSnapshot s;
                        {
                            std::scoped_lock lock(pendingLabMutex_);
                            s = pendingLab_;
                        }
                        labSnap = std::move(s);
                    });
                }
            },
            [this, alive](int slot) {
                aui::DispatchQueue::main.async([this, alive, slot] {
                    if (alive->load(std::memory_order_acquire))
                        slotSwitchedOnKeyboard(slot);
                });
            },
            [this, alive] {
                if (!alive->load(std::memory_order_acquire) || traceScheduled_.exchange(true, std::memory_order_acq_rel))
                    return;
                aui::DispatchQueue::main.async([this, alive] {
                    traceScheduled_.store(false, std::memory_order_release);
                    if (alive->load(std::memory_order_acquire))
                        traceTick = traceTick.get() + 1;
                });
            });
        if (snapshot_)
            monitor_->setShownSlot(profileIndex.get());
        monitor_->setIncludeCal(calibrating.get());
        monitor_->setLabEnabled(labTabActive_.load(std::memory_order_relaxed));
        monitor_->setTraceEnabled(activeTab.get() == SectionPerformance);
        monitor_->setTriggerReportEnabled(fwV1110.get());
        syncLabConfig();
        liveRunning = true;
    }

    void stopLive() {
        if (!monitor_)
            return;
        monitor_.reset();
        liveRunning = false;
        for (std::size_t i = 0; i < keyCount; ++i) {
            if (liveDepth[i].get() != 0)
                liveDepth[i] = 0;
            if (livePressed[i].get())
                livePressed[i] = false;
            if (liveSocdState[i].get() != SocdLiveState::None)
                liveSocdState[i] = SocdLiveState::None;
        }
    }

    // Reading this in a body redraws it whenever the recording grows.
    std::shared_ptr<const TraceSnapshot> pressTrace() {
        (void)traceTick.get();
        if (demoTrace_)
            return demoTrace_;
        auto t = std::make_shared<TraceSnapshot>();
        if (monitor_)
            *t = monitor_->latestTrace();
        t->keys = traceKeys.get();
        return t;
    }

    std::array<int, 2> pressGraphKeys() { return demoTrace_ ? demoTrace_->keys : traceKeys.get(); }

    void showDemoTrace() {
        demoTrace_ = std::make_shared<const TraceSnapshot>(demoTrace());
        traceWindowIdx = 2;
    }

    void toggleLive() {
        if (monitor_)
            stopLive();
        else
            startLive();
    }

    // -----------------------------------------------------------------------
    // Device transactions (off UI thread)

    template <class Fn>
    void runDeviceTask(std::string okNote, Fn work) {
        if (busy.get())
            return;
        busy = true;
        noteError = false;
        auto alive = alive_;

        std::thread([this, alive, okNote = std::move(okNote), work = std::move(work)] {
            std::string err = work();
            SnapshotResult snapRes;
            if (err.empty()) {
                snapRes = readFullSnapshot();
                err = snapRes.error;
            }
            aui::DispatchQueue::main.async([this, alive, okNote, err, snapRes = std::move(snapRes)] {
                if (!alive->load(std::memory_order_acquire))
                    return;
                busy = false;
                if (!err.empty()) {
                    error = err;
                    note = err;
                    noteError = true;
                    if (!snapshot_) {
                        connected = false;
                        statusText = "Disconnected";
                    }
                } else if (snapRes.snapshot) {
                    error = std::string{};
                    note = okNote;
                    noteError = false;
                    applySnapshotOnMain(*snapRes.snapshot);
                    if (activeTab.get() == SectionProfiles && !slotCopies_[static_cast<std::size_t>(profileIndex.get())])
                        readActiveSlot(); // the first look at this slot
                }
            });
        }).detach();
    }

    void refresh(std::string okNote = {}) {
        runDeviceTask(std::move(okNote), [] { return std::string{}; });
    }

    void setCalMode(bool enable) {
        if (enable && !monitor_)
            startLive();
        else if (monitor_)
            monitor_->setIncludeCal(enable);
        calibrating = enable;
        if (enable)
            activeTab = int(SectionCalibrate);
        showCalibration = enable || activeTab.get() == SectionCalibrate;
        runDeviceTask(
            enable ? "Calibration active — press every key firmly until green, then click Save & Exit"
                   : "Calibration saved to flash",
            [enable] { return setCalibrationMode(enable); });
    }

    void applyActuation() {
        commitFields({NumField::ActDepth, NumField::RtPress, NumField::RtRelease, NumField::TopDz, NumField::BotDz});
        const auto hids = selectedHids();
        if (hids.empty())
            return;
        const int mi = actModeIdx.get();
        const ActMode m = mi == 2 ? ActMode::RapidTrigger : mi == 1 ? ActMode::Fixed : ActMode::Global;
        const auto act = static_cast<std::uint16_t>(std::lround(fieldValue(NumField::ActDepth) * 1000.0));
        const auto rtp = static_cast<std::uint16_t>(std::lround(fieldValue(NumField::RtPress) * 1000.0));
        const auto rtr = static_cast<std::uint16_t>(std::lround(fieldValue(NumField::RtRelease) * 1000.0));
        const auto tdz = static_cast<std::uint16_t>(std::lround(fieldValue(NumField::TopDz) * 1000.0));
        const auto bdz = static_cast<std::uint16_t>(std::lround(fieldValue(NumField::BotDz) * 1000.0));
        // The flag is only sent on App V1.1.11+; older firmware reads sel 5 >= 1000 as rt_fast off.
        const bool sendFlag = fwV1111.get();
        const bool below = rtBelowActOnly.get();
        runDeviceTask(std::format("Updated actuation/RT on {} key(s)", hids.size()),
            [hids, m, act, rtp, rtr, tdz, bdz, sendFlag, below] {
                if (auto err = writeKeyActuation(hids, m, act, rtp, rtr, tdz, bdz); !err.empty())
                    return err;
                return sendFlag ? writeKeyRtBelowAct(hids, below) : std::string{};
            });
    }

    void applyIntent() {
        commitFields({NumField::IntentDMin, NumField::IntentVThresh, NumField::IntentRtFast});
        const auto hids = selectedHids();
        if (hids.empty())
            return;
        const bool on = intentEnabled.get();
        const double dMin = fieldValue(NumField::IntentDMin);
        const int vTh = int(std::lround(fieldValue(NumField::IntentVThresh)));
        const std::uint16_t rf =
            intentRtFastOn.get() ? static_cast<std::uint16_t>(std::lround(fieldValue(NumField::IntentRtFast) * 1000.0))
                                 : 0;
        runDeviceTask(
            on ? std::format("Intent ON ({:.2f} mm @ {} mm/s) on {} key(s)", dMin, vTh, hids.size())
               : std::format("Intent OFF on {} key(s)", hids.size()),
            [hids, on, dMin, vTh, rf] {
                return writeKeyIntent(hids, on, static_cast<std::uint16_t>(std::lround(dMin * 1000.0)),
                    static_cast<std::uint16_t>(vTh), rf);
            });
    }

    void resetSelectedPerformance() {
        const auto hids = selectedHids();
        if (hids.empty())
            return;
        runDeviceTask(std::format("Reset actuation/RT/Intent on {} key(s)", hids.size()),
            [hids] { return resetKeyPerformance(hids); });
    }

    void pickAction(std::uint16_t code) {
        pendingMacroName = std::string{};
        pendingActionCode = code;
    }

    void pickMacroAction(const std::string& name) {
        pendingActionCode = std::nullopt;
        pendingMacroName = name;
    }

    // Name of the library macro the app last put in `code`'s slot (active profile), or "".
    std::string layerMacroName(std::uint16_t code) const {
        if (!isLayerMacroKeycode(code))
            return {};
        const int p = std::clamp(profileIndex.get(), 0, 3);
        return macroSlotNames.get()[p][code & 0x0F];
    }

    std::string actionDisplayName(std::uint16_t code) const {
        const auto name = layerMacroName(code);
        return name.empty() ? formatKeycodeName(code) : std::format("Macro: {}", name);
    }

    void applySelectedMacroMapping() {
        const auto hids = selectedHids();
        const std::string name = pendingMacroName.get();
        if (hids.size() != 1 || name.empty())
            return;
        const auto files = macroFiles.get();
        const auto it = std::find_if(files.begin(), files.end(), [&](const SavedMacroFile& f) { return f.name == name; });
        if (it == files.end()) {
            note = std::format("Macro '{}' is no longer in the library", name);
            noteError = true;
            return;
        }
        MacroHeader once;
        once.loopMode = MacroLoopMode::FixedRepeat;
        once.repeatCount = 1;
        const auto res = compileMacroDsl(it->source, once, true);
        if (!res.ok) {
            note = std::format("Macro '{}' line {}: {}", name, res.errorLine, res.error);
            noteError = true;
            return;
        }
        const std::uint8_t hid = hids.front();
        const int layer = actionLayer.get();
        const int profile = std::clamp(profileIndex.get(), 0, 3);
        auto alive = alive_;
        runDeviceTask(std::format("Mapped {} on {} to macro '{}'", keyNameByHid(hid), layer == 1 ? "FN" : "Standard", name),
            [this, alive, hid, layer, profile, name, evs = res.events, hdr = res.header] {
                int slot = -1;
                auto err = writeLayerMacro(hid, layer, evs, hdr, slot);
                if (err.empty() && slot >= 0) {
                    aui::DispatchQueue::main.async([this, alive, profile, slot, name] {
                        if (!alive->load(std::memory_order_acquire))
                            return;
                        auto names = macroSlotNames.get();
                        names[profile][slot] = name;
                        saveMacroSlotNames(names);
                        macroSlotNames = names;
                        pendingMacroName = std::string{};
                    });
                }
                return err;
            });
    }

    void applySelectedMapping() {
        if (!pendingMacroName.get().empty()) {
            applySelectedMacroMapping();
            return;
        }
        const auto hids = selectedHids();
        const auto code = pendingActionCode.get();
        if (hids.empty() || !code)
            return;
        const int layer = actionLayer.get();
        const auto kc = *code;
        runDeviceTask(std::format("Mapped {} key(s) on {} to {}", hids.size(), layer == 1 ? "FN" : "Standard",
                          formatKeycodeName(kc)),
            [hids, layer, kc] { return writeKeyMapping(hids, layer, kc); });
    }

    void resetSelectedMapping() {
        const auto hids = selectedHids();
        if (hids.empty())
            return;
        const int layer = actionLayer.get();
        runDeviceTask(std::format("Reset {} layer mapping on {} key(s)", layer == 1 ? "FN" : "Standard", hids.size()),
            [hids, layer] { return resetKeyMapping(hids, layer); });
    }

    void clearSelectedSocd() {
        const auto hids = selectedHids();
        if (hids.empty())
            return;
        runDeviceTask(std::format("Cleared SOCD on {} key(s)", hids.size()),
            [hids] { return clearSpecialMode(hids); });
    }

    // -----------------------------------------------------------------------
    // Macro DSL IDE & hardware binding

    void reloadMacroLibrary(int selectIdx = -1) {
        auto files = loadMacroLibrary();
        macroFiles = files;
        if (files.empty()) {
            selectedMacroIdx = -1;
            macroName = std::string("Untitled");
            setMacroSource("# New macro\n@mode once\n\ntap A 15ms\n", false);
            return;
        }
        const int idx = (selectIdx >= 0 && selectIdx < int(files.size()))
            ? selectIdx
            : std::clamp(selectedMacroIdx.get(), 0, int(files.size()) - 1);
        selectMacroFile(idx);
    }

    void selectMacroFile(int idx) {
        const auto files = macroFiles.get();
        if (idx < 0 || idx >= int(files.size()))
            return;
        selectedMacroIdx = idx;
        macroName = files[static_cast<std::size_t>(idx)].name;
        setMacroSource(files[static_cast<std::size_t>(idx)].source, false);
    }

    void newMacroFile() {
        const auto files = macroFiles.get();
        std::string base = "Macro";
        int n = int(files.size()) + 1;
        auto exists = [&](const std::string& candidate) {
            for (const auto& f : files)
                if (f.name == candidate)
                    return true;
            return false;
        };
        std::string name = std::format("{} {}", base, n);
        while (exists(name))
            name = std::format("{} {}", base, ++n);
        const std::string starter =
            "# " + name + "\n"
            "@mode once\n\n"
            "tap SPACE 15ms\n";
        saveMacroFile(name, starter);
        auto next = loadMacroLibrary();
        macroFiles = next;
        int newIdx = 0;
        for (int i = 0; i < int(next.size()); ++i)
            if (next[static_cast<std::size_t>(i)].name == name)
                newIdx = i;
        selectMacroFile(newIdx);
        note = std::format("Created {}.macro", name);
        noteError = false;
    }

    void saveCurrentMacro() {
        const std::string clean = sanitizeMacroName(macroName.get());
        macroName = clean;
        const std::string src = macroSource.get();
        const std::string err = saveMacroFile(clean, src);
        if (!err.empty()) {
            note = err;
            noteError = true;
            return;
        }
        macroDirty = false;
        auto files = loadMacroLibrary();
        macroFiles = files;
        for (int i = 0; i < int(files.size()); ++i) {
            if (files[static_cast<std::size_t>(i)].name == clean) {
                selectedMacroIdx = i;
                break;
            }
        }
        note = std::format("Saved {}.macro", clean);
        noteError = false;
    }

    void deleteCurrentMacro() {
        const std::string name = macroName.get();
        if (name.empty())
            return;
        deleteMacroFile(name);
        note = std::format("Deleted {}.macro", name);
        noteError = false;
        reloadMacroLibrary(0);
    }

    void setMacroSource(const std::string& src, bool markDirty = true) {
        macroSource = src;
        if (markDirty)
            macroDirty = true;
        else
            macroDirty = false;
        recompileMacro();
    }

    void appendMacroSnippet(const std::string& snippet) {
        std::string s = macroSource.get();
        if (!s.empty() && s.back() != '\n')
            s.push_back('\n');
        s += snippet;
        if (!s.empty() && s.back() != '\n')
            s.push_back('\n');
        setMacroSource(s, true);
    }

    void upsertMacroDirective(const std::string& prefix, const std::string& lineText) {
        std::string src = macroSource.get();
        std::string out;
        bool replaced = false;
        std::size_t pos = 0;
        const std::string upperPrefix = mg75::detail::toUpperAscii(prefix);
        while (pos <= src.size()) {
            const std::size_t nl = src.find('\n', pos);
            std::string line = (nl == std::string::npos) ? src.substr(pos) : src.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            const std::string trimmed = std::string(mg75::detail::trimView(line));
            if (!replaced && mg75::detail::toUpperAscii(trimmed).starts_with(upperPrefix)) {
                if (!lineText.empty()) {
                    out += lineText;
                    out.push_back('\n');
                }
                replaced = true;
            } else {
                out += line;
                if (nl != std::string::npos)
                    out.push_back('\n');
            }
            if (nl == std::string::npos)
                break;
            pos = nl + 1;
        }
        if (!replaced && !lineText.empty()) {
            out = lineText + "\n" + out;
        }
        setMacroSource(out, true);
    }

    void setMacroUiMode(int modeIdx) {
        macroUiMode = std::clamp(modeIdx, 0, 4);
        std::string directive;
        if (modeIdx == 0) directive = "@mode once";
        else if (modeIdx == 1) {
            unsigned rep = 2;
            const auto s = macroRepeatText.get();
            std::from_chars(s.data(), s.data() + s.size(), rep);
            rep = std::clamp(rep, 1u, 65535u);
            directive = std::format("@mode repeat {}", rep);
        } else if (modeIdx == 2) directive = "@mode toggle";
        else if (modeIdx == 3) directive = "@mode hold";
        else directive = "@mode hold_finish";
        upsertMacroDirective("@mode", directive);
    }

    void applyMacroRepeatText(const std::string& txt) {
        macroRepeatText = txt;
        unsigned rep = 0;
        const auto [end, ec] = std::from_chars(txt.data(), txt.data() + txt.size(), rep);
        if (ec == std::errc{} && end == txt.data() + txt.size() && rep >= 1 && rep <= 65535) {
            macroUiMode = 1;
            upsertMacroDirective("@mode", std::format("@mode repeat {}", rep));
        }
    }

    void applyMacroIntervalText(const std::string& txt) {
        macroIntervalText = txt;
        if (const auto ticks = mg75::detail::parseDurationTicks(txt)) {
            if (*ticks == 0)
                upsertMacroDirective("@interval", "");
            else
                upsertMacroDirective("@interval", std::format("@interval {}", formatMacroTicks(*ticks)));
        }
    }

    void setMacroExclusive(bool on) {
        macroExclusive = on;
        upsertMacroDirective("@exclusive", on ? "@exclusive" : "");
    }

    // Disconnected: allow every feature and let the write path check the real firmware.
    bool macroTargetsV119() const { return !connected.get() || fwV119.get(); }

    // Loop-gap text box value: "25", "0.5" (ms, no unit).
    static std::string intervalFieldText(std::uint32_t ticks) {
        std::string t = formatMacroTicks(ticks);
        t.resize(t.size() - 2);
        return t;
    }

    void recompileMacro() {
        MacroHeader fb;
        const int uiMode = macroUiMode.get();
        if (uiMode == 0) { fb.loopMode = MacroLoopMode::FixedRepeat; fb.repeatCount = 1; }
        else if (uiMode == 1) {
            fb.loopMode = MacroLoopMode::FixedRepeat;
            unsigned rep = 2;
            const auto s = macroRepeatText.get();
            std::from_chars(s.data(), s.data() + s.size(), rep);
            fb.repeatCount = static_cast<std::uint16_t>(std::clamp(rep, 1u, 65535u));
        } else if (uiMode == 2) fb.loopMode = MacroLoopMode::Toggle;
        else if (uiMode == 3) fb.loopMode = MacroLoopMode::HoldStop;
        else fb.loopMode = MacroLoopMode::HoldFinish;

        if (const auto iv = mg75::detail::parseDurationTicks(macroIntervalText.get()))
            fb.intervalTicks = *iv;

        auto res = compileMacroDsl(macroSource.get(), fb, macroTargetsV119());
        if (res.hasModeDirective) {
            int nextMode = 0;
            if (res.header.loopMode == MacroLoopMode::FixedRepeat) {
                nextMode = res.header.repeatCount <= 1 ? 0 : 1;
                if (nextMode == 1) {
                    const auto repStr = std::to_string(res.header.repeatCount);
                    if (macroRepeatText.get() != repStr)
                        macroRepeatText = repStr;
                }
            } else if (res.header.loopMode == MacroLoopMode::Toggle) nextMode = 2;
            else if (res.header.loopMode == MacroLoopMode::HoldStop) nextMode = 3;
            else nextMode = 4;
            if (macroUiMode.get() != nextMode)
                macroUiMode = nextMode;
        }
        if (res.hasIntervalDirective) {
            const auto ivStr = intervalFieldText(res.header.intervalTicks);
            if (macroIntervalText.get() != ivStr)
                macroIntervalText = ivStr;
        }
        if (macroExclusive.get() != res.header.exclusive)
            macroExclusive = res.header.exclusive;
        macroCompile = std::move(res);
    }

    void writeMacroToTargetKey() {
        recompileMacro();
        const auto compiled = macroCompile.get();
        if (!compiled.ok) {
            note = std::format("Fix line {}: {}", compiled.errorLine, compiled.error);
            noteError = true;
            return;
        }
        const int ki = std::clamp<int>(macroTargetKeyIdx.get(), 0, int(keyCount) - 1);
        if (!keymap[ki].configurable) {
            note = "Choose a configurable trigger key";
            noteError = true;
            return;
        }
        const std::uint8_t hid = keymap[ki].hid;
        if (macroDirty.get())
            saveCurrentMacro();
        const auto evs = compiled.events;
        const auto hdr = compiled.header;
        const std::string mName = macroName.get();
        runDeviceTask(std::format("Flashed macro '{}' ({} events) to key {}", mName, evs.size(), keymap[ki].name),
            [hid, evs, hdr] { return writeKeyMacro(hid, evs, hdr); });
    }

    void clearMacroOnKey(std::uint8_t hid) {
        if (hid == 0)
            return;
        runDeviceTask(std::format("Cleared macro on key {}", keyNameByHid(hid)),
            [hid] { return clearSpecialMode({hid}); });
    }

    void applySocd() {
        commitFields({NumField::SocdOvMin, NumField::SocdOvMax, NumField::SocdHyst});
        const std::uint8_t hA = keymap[std::clamp<int>(socdKeyAIdx.get(), 0, int(keyCount) - 1)].hid;
        const std::uint8_t hB = keymap[std::clamp<int>(socdKeyBIdx.get(), 0, int(keyCount) - 1)].hid;
        const int mode = socdMode.get();
        if (mode == 5) {
            runDeviceTask(std::format("Applied Deepest Key on {} <-> {}", keyNameByHid(hA), keyNameByHid(hB)),
                [hA, hB] { return writeRsPair(hA, hB); });
            return;
        }
        SocdPair sp;
        sp.keyA = hA;
        sp.keyB = hB;
        sp.mode = static_cast<std::uint8_t>(mode);
        if (mode == 4) {
            const int minT = std::clamp<int>(int(std::lround(fieldValue(NumField::SocdOvMin) / 0.125)), 0, 255);
            const int maxT = std::clamp<int>(int(std::lround(fieldValue(NumField::SocdOvMax) / 0.125)), minT, 255);
            const int hu = std::clamp<int>(int(std::lround(fieldValue(NumField::SocdHyst) / 10.0)), 1, 63);
            const int bm = socdBottomMode.get();
            const int dist = socdDist.get();
            sp.delay = static_cast<std::uint8_t>(minT);
            sp.flags = static_cast<std::uint8_t>(((hu << 2) | (bm ? 2 : 0)) & 0xFE);
            sp.kcA = static_cast<std::uint16_t>(((dist & 1) << 8) | (maxT & 0xFF));
            sp.kcB = 0;
        }
        runDeviceTask(std::format("Applied SOCD mode {} on {} <-> {}", mode, keyNameByHid(hA), keyNameByHid(hB)),
            [sp] { return writeSocdPair(sp); });
    }

    // Super-Responsive / raw ADC switches apply at once.
    void applyPerformanceFlags(bool sr, bool raw) {
        if (!snapshot_)
            return;
        superResponsive = sr;
        rawAdc = raw;
        runDeviceTask(std::format("Super-Responsive {} · Raw ADC {}", sr ? "ON" : "OFF", raw ? "1-frame" : "4-frame avg"),
            [sr, raw] { return writePerformanceFlags(sr, raw); });
    }

    // -----------------------------------------------------------------------
    // Lights

    bool lightsReady() const { return connected.get() && !busy.get() && !calibrating.get(); }

    // Applies one change to the shown light and writes it.
    template <class F> void changeLight(F change) {
        if (!lightsReady())
            return;
        auto l = light.get();
        change(l);
        if (l == light.get() && !keysOutOfStep(l.mode))
            return;
        light = l;
        pushLight(false);
    }

    // For colours the app did not paint, which cover the effects.
    void clearPaintedKeys() { fillKeys(nullptr, 0); }

    void pickEffect(int mode) {
        changeLight([mode](LightSettings& l) {
            l.on = true;
            l.mode = mode;
        });
    }

    // The colour row edits the plain colour, or the brush while painting keys.
    std::uint32_t shownColor() const {
        return light.get().mode == perKeyEffect ? brushColor.get() : light.get().color;
    }
    void setShownColor(std::uint32_t rgb) {
        if (light.get().mode == perKeyEffect)
            brushColor = rgb;
        else
            changeLight([rgb](LightSettings& l) { l.color = rgb; });
    }
    void setPalette(std::vector<std::uint32_t> colors) {
        auto s = settings.get();
        s.palette = std::move(colors);
        setSettings(s);
    }

    void fillKeys(const SelectionMask* only, std::uint32_t rgb) {
        if (!lightsReady())
            return;
        for (std::size_t i = 0; i < keyCount; ++i)
            if ((!only || (*only)[i]) && keyColor[i].get() != rgb)
                keyColor[i] = rgb;
        storeAndPushKeyColors();
    }

    void reloadLooks() {
        renamingLook = -1; // rows moved
        lightLooks = loadLightLooks();
    }

    bool lookIsActive(const LightLook& look) const {
        const auto l = light.get();
        if (!connected.get() || !look.error.empty() || !sameLight(look.light, l))
            return false;
        if (!l.on || l.mode != perKeyEffect || !look.keys)
            return true;
        return keyColorsKnown.get() && *look.keys == shownKeyColors();
    }

    void applyLook(int i, bool replaceUnknown = false) {
        const auto* look = lookAt(i);
        if (!look || !look->error.empty() || !lightsReady())
            return;
        if (look->keys && look->light.mode == perKeyEffect && !keyColorsKnown.get() && !replaceUnknown) {
            askedLook_ = i; // colours the app did not paint cannot be saved first
            confirmingKeyLook = true;
            return;
        }
        const auto keys = look->keys;
        // Settings the effect does not use stay as they are, so switching back finds them.
        auto l = look->light;
        const auto old = light.get();
        if (!effectUsesColor(l.mode))
            l.color = old.color;
        if (!effectUsesSpeed(l.mode))
            l.speed = old.speed;
        if (!effectUsesDirection(l.mode))
            l.direction = old.direction;
        light = l;
        if (keys && l.mode == perKeyEffect) {
            showKeyColors(keys);
            storeAndPushKeyColors();
        } else {
            pushLight(false);
        }
    }

    void applyAskedLook() { applyLook(askedLook_, true); }

    void saveCurrentLook() {
        LightLook look;
        look.light = light.get();
        if (look.light.mode == perKeyEffect && !keyColorsKnown.get()) {
            showResult("Paint the keys first: the app cannot read the colours already on the keyboard", {});
            return;
        }
        if (look.light.mode == perKeyEffect)
            look.keys = shownKeyColors();
        look.name = freeLookName(ledEffectNames[static_cast<std::size_t>(look.light.mode)]);
        if (!showResult(saveLightLook(look), std::format("Saved \"{}\"", look.name)))
            return;
        reloadLooks();
        const auto& all = lightLooks.get();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].name == look.name)
                beginRenameLook(int(i));
    }

    void beginRenameLook(int i) {
        if (const auto* look = lookAt(i)) {
            lookNameText = look->name;
            renamingLook = i;
        }
    }

    void commitRenameLook() {
        const auto* look = lookAt(renamingLook.get());
        const auto text = lookNameText.get();
        if (!look || text.find_first_not_of(' ') == std::string::npos) {
            renamingLook = -1;
            return;
        }
        if (showResult(renameLightLook(look->name, text), {}))
            reloadLooks();
    }

    // Replaces a look with what the keyboard shows now.
    void updateLook(int i) {
        const auto* look = lookAt(i);
        if (!look)
            return;
        LightLook next;
        next.name = look->name;
        next.light = light.get();
        if (next.light.mode == perKeyEffect) {
            if (!keyColorsKnown.get()) {
                showResult("Paint the keys first: the app cannot read the colours already on the keyboard", {});
                return;
            }
            next.keys = shownKeyColors();
        }
        if (showResult(saveLightLook(next), std::format("Updated \"{}\"", next.name)))
            reloadLooks();
    }

    void askDeleteLook(int i) {
        if (const auto* look = lookAt(i)) {
            deleteLookName = look->name;
            confirmingDeleteLook = true;
        }
    }

    void deleteLookAsked() {
        const auto name = deleteLookName.get();
        if (showResult(deleteLightLook(name), std::format("Deleted \"{}\"", name)))
            reloadLooks();
    }

    void copySetup() {
        if (!snapshot_)
            return;
        const auto txt = encodeSetupText(*snapshot_);
        aui::NSPasteboard::general.clearContents();
        aui::NSPasteboard::general.setString(txt, aui::NSPasteboard::PasteboardType::String);
        note = "Copied MG75V1 setup to clipboard";
        noteError = false;
    }

    void pasteSetup() {
        const auto txt = aui::NSPasteboard::general.string(aui::NSPasteboard::PasteboardType::String).value_or("");
        if (txt.empty()) {
            note = "Clipboard is empty";
            noteError = true;
            return;
        }
        const int slot = profileIndex.get();
        const auto mine = appSide(slot);
        runDeviceTask(std::format("Applied setup from clipboard (P{} was backed up in Profiles)", slot + 1), [txt, slot, mine] {
            ProfileData before;
            std::string backup;
            if (auto err = readSlotProfile(slot, before); !err.empty())
                return err;
            mine.addTo(before);
            if (auto err = backUpSlot(slot, before, backup); !err.empty())
                return err;
            return applySetupText(txt);
        });
    }

    // -----------------------------------------------------------------------
    // Profiles

    bool profilesIdle() const { return connected.get() && !busy.get() && !calibrating.get(); }

    std::string slotTitle(int slot) const {
        const auto& name = slotNames.get()[static_cast<std::size_t>(slot)];
        return name.empty() ? std::format("P{}", slot + 1) : std::format("P{} \"{}\"", slot + 1, name);
    }

    void reloadProfiles() {
        stored_ = loadStoredProfiles();
        std::vector<ProfileRow> rows;
        for (const auto& p : stored_)
            rows.push_back({p.name, p.backup, p.error.empty() ? summaryText(p.data) + " · " + p.savedAt : std::string{}, p.error});
        renaming = RenameTarget{}; // rows moved
        profileRows = std::move(rows);
    }

    // A full read, about a second. The active slot may have been changed or switched outside the app.
    void readActiveSlot() {
        if (!profilesIdle())
            return;
        auto alive = alive_;
        std::thread([this, alive] {
            int slot = -1;
            ProfileData p;
            if (!readActiveProfile(slot, p).empty())
                return;
            aui::DispatchQueue::main.async([this, alive, slot, p = std::move(p)] {
                if (!alive->load(std::memory_order_acquire))
                    return;
                setSlotCopy(slot, p);
                if (slot != profileIndex.get())
                    refresh();
            });
        }).detach();
    }

    // Reads all four slots; with `addKeys`, adds the missing Fn+F1..F4 profile keys to them first.
    void checkSlots(bool addKeys) {
        struct Out {
            std::string error;
            std::array<ProfileData, slotCount> slots;
            SnapshotResult snap;
        };
        runWorker(addKeys ? "Adding Fn+F1–F4 to every slot…" : "Reading all four slots…",
            [addKeys] {
                Out o;
                o.error = readAllSlots(addKeys, o.slots);
                o.snap = readFullSnapshot();
                return o;
            },
            [this, addKeys](const Out& o) {
                if (o.snap.snapshot)
                    applySnapshotOnMain(*o.snap.snapshot);
                if (!showResult(o.error, addKeys ? "Fn+F1–F4 switch profiles on every slot" : "Read all four slots"))
                    return;
                for (int s = 0; s < slotCount; ++s)
                    setSlotCopy(s, o.slots[static_cast<std::size_t>(s)]);
            });
    }

    void setProfileKeys(bool on) {
        auto s = settings.get();
        s.profileKeys = on;
        if (setSettings(s) && on)
            checkSlots(true);
    }

    // Fn+F1..F4 and the like. The monitor calls again until the app shows the slot, so a busy moment
    // only delays it.
    void slotSwitchedOnKeyboard(int slot) {
        if (slot == profileIndex.get() || !profilesIdle() || lightWriting_ || brushStroke_)
            return;
        refresh();
    }

    void switchToSlot(int slot) {
        runDeviceTask(std::format("Switched to {}", slotTitle(slot)), [slot] { return writeProfileIndex(slot); });
    }

    void saveSlotAsProfile(int slot) {
        const auto& given = slotNames.get()[static_cast<std::size_t>(slot)];
        const auto wanted = given.empty() ? std::format("Profile {}", slot + 1) : given;
        const auto mine = appSide(slot);
        struct Out {
            std::string error, name;
            ProfileData data;
        };
        runWorker(std::format("Reading P{}…", slot + 1),
            [slot, wanted, mine] {
                Out o;
                ProfileData p;
                if ((o.error = readSlotProfile(slot, p)).empty()) {
                    mine.addTo(p);
                    o.data = p;
                    o.name = freeProfileName(wanted);
                    o.error = saveStoredProfile(o.name, false, p);
                }
                return o;
            },
            [this, slot](const Out& o) {
                if (!showResult(o.error, std::format("Saved P{} as \"{}\"", slot + 1, o.name)))
                    return;
                setSlotCopy(slot, o.data);
                reloadProfiles();
                for (std::size_t i = 0; i < stored_.size(); ++i)
                    if (!stored_[i].backup && stored_[i].name == o.name)
                        beginRename({RenameTarget::Stored, int(i)});
            });
    }

    void newDefaultProfile() {
        auto p = defaultProfile();
        p.firmware = firmwareVersion.get();
        if (settings.get().profileKeys)
            addProfileKeys(p);
        const auto name = freeProfileName("New Profile");
        if (showResult(saveStoredProfile(name, false, p), std::format("Created \"{}\"", name)))
            reloadProfiles();
    }

    void duplicateProfile(int i) {
        const auto* p = storedAt(i);
        if (!p)
            return;
        const auto name = freeProfileName(p->name + " copy");
        if (showResult(saveStoredProfile(name, false, p->data), std::format("Created \"{}\"", name)))
            reloadProfiles();
    }

    void keepBackup(int i) {
        const auto* p = storedAt(i);
        if (!p)
            return;
        const auto name = freeProfileName(p->name);
        if (showResult(renameStoredProfile(p->name, true, name), std::format("Kept \"{}\"", name)))
            reloadProfiles();
    }

    void beginRename(RenameTarget target) {
        if (target.kind == RenameTarget::Slot)
            renameText = slotNames.get()[static_cast<std::size_t>(target.index)];
        else if (const auto* p = storedAt(target.index))
            renameText = p->name;
        renaming = target;
    }

    void commitRename() {
        const auto target = renaming.get();
        const auto text = renameText.get();
        const bool blank = text.find_first_not_of(' ') == std::string::npos;
        if (target.kind == RenameTarget::Slot) {
            auto names = slotNames.get();
            names[static_cast<std::size_t>(target.index)] = blank ? std::string{} : cleanProfileName(text);
            setSlotNames(names);
            renaming = RenameTarget{};
        } else if (const auto* p = storedAt(target.index); p && !blank) {
            if (showResult(renameStoredProfile(p->name, p->backup, text), {}))
                reloadProfiles();
        }
    }

    void askDeleteProfile(int i) {
        if (const auto* p = storedAt(i)) {
            deleteName = p->name;
            deleteBackup_ = p->backup;
            confirmingDelete = true;
        }
    }

    void deleteAsked() {
        const auto name = deleteName.get();
        if (showResult(deleteStoredProfile(name, deleteBackup_), std::format("Deleted \"{}\"", name)))
            reloadProfiles();
    }

    void importProfile(const std::string& path) {
        std::string name;
        if (showResult(importProfileFile(path, name), std::format("Imported \"{}\"", name)))
            reloadProfiles();
    }

    void exportProfile(int i) {
        const auto* p = storedAt(i);
        if (!p)
            return;
        aui::NSSavePanel panel;
        panel.title = "Export Profile";
        panel.prompt = "Export";
        panel.nameFieldStringValue = p->name + ".json";
        exportData_ = p->data;
        const bool shown = panel.begin([this](aui::NSApplication::ModalResponse response, const aui::URL& url) {
            if (response == aui::NSApplication::ModalResponse::OK)
                showResult(exportProfileFile(url.path(), exportData_), "Exported " + url.lastPathComponent());
        });
        if (!shown)
            showResult("Could not open the save dialog", {});
    }

    void previewStored(int i, int slot) {
        if (const auto* p = storedAt(i))
            startPreview("\"" + p->name + "\"", p->backup ? std::string{} : p->name, -1, p->data, slot, p->backup);
    }

    void previewSlotCopy(int from, int to) {
        startPreview(slotTitle(from), slotNames.get()[static_cast<std::size_t>(from)], from, {}, to);
    }

    void applyPreviewed() {
        showingApplyPreview = false;
        const int slot = applyPreview.get().slot;
        const auto source = applyPreview.get().source;
        const auto mine = appSide(slot);
        struct Out {
            ApplyResult result;
            SnapshotResult snap;
            std::string backup;
        };
        runWorker(std::format("Writing {} to P{}…", source, slot + 1),
            [slot, mine, data = pendingApply_] {
                Out o;
                o.result = applyProfileToSlot(slot, data, [&](const ProfileData& before) {
                    auto b = before;
                    mine.addTo(b);
                    return backUpSlot(slot, b, o.backup);
                });
                o.snap = readFullSnapshot();
                return o;
            },
            [this, slot, source](const Out& o) {
                std::string err = o.result.error;
                if (!err.empty() && o.result.written)
                    err += std::format(". P{} may be incomplete: restore \"{}\" to put it back", slot + 1, o.backup);
                if (o.snap.snapshot)
                    applySnapshotOnMain(*o.snap.snapshot);
                if (showResult(err, std::format("Applied {} to P{} and checked it. The old settings are in \"{}\"", source,
                                           slot + 1, o.backup))) {
                    if (pendingApply_.keyColors) {
                        setSlotColors(slot, *pendingApply_.keyColors);
                        if (slot == profileIndex.get())
                            showKeyColors(pendingApply_.keyColors);
                    }
                    auto macros = macroSlotNames.get();
                    auto& mine = macros[static_cast<std::size_t>(slot)];
                    mine.fill({});
                    for (const auto& pm : pendingApply_.macros)
                        mine[pm.slot] = pm.name;
                    saveMacroSlotNames(macros);
                    macroSlotNames = macros;
                    if (!pendingSlotName_.empty()) {
                        auto slots = slotNames.get();
                        slots[static_cast<std::size_t>(slot)] = pendingSlotName_;
                        setSlotNames(slots);
                    }
                    setSlotCopy(slot, pendingApply_);
                }
                reloadProfiles();
            });
    }

    // -----------------------------------------------------------------------
    // Lab / Console actions

    void refreshUsbInfo() {
        if (usbBusy.get())
            return;
        usbBusy = true;
        auto alive = alive_;
        std::thread([this, alive] {
            auto info = queryUsbLinkInfo();
            aui::DispatchQueue::main.async([this, alive, info = std::move(info)] {
                if (!alive->load(std::memory_order_acquire))
                    return;
                usbBusy = false;
                usbInfo = std::move(info);
            });
        }).detach();
    }

    void resetLabStats() {
        if (monitor_)
            monitor_->resetLabStats();
        else
            labSnap = LabSnapshot{};
    }

    void setLogTelemetry(bool enable) {
        setLogTelemetryPackets(enable);
        logTelemetry = enable;
    }

    void clearConsoleLog() {
        clearPacketLogs();
        packetLogs = std::vector<PacketLogEntry>{};
    }

    void copyConsoleLog() {
        const auto logs = recentPacketLogs();
        std::string out;
        for (const auto& e : logs) {
            out += std::format("#{:04d} t={:7.3f}s {} cmd=0x{:02X} len={:2d} ({}) | {}\n", e.seq, e.relSeconds,
                e.isTx ? "HOST->KBD" : "KBD->HOST", e.cmd, e.payloadLen, e.summary, formatPacketHex(e.raw, 48));
        }
        aui::NSPasteboard::general.clearContents();
        aui::NSPasteboard::general.setString(out, aui::NSPasteboard::PasteboardType::String);
        rawCmdStatus = std::format("Copied {} packet(s) to clipboard", logs.size());
        rawCmdError = false;
    }

    void sendRawHex(const std::string& hexText) {
        // Parse space/comma-separated hex bytes (accepts optional 0x prefix)
        std::vector<std::uint8_t> bytes;
        const char* p = hexText.data();
        const char* end = p + hexText.size();
        while (p < end) {
            while (p < end && (*p == ' ' || *p == '\t' || *p == ',' || *p == ':' || *p == '\r' || *p == '\n'))
                ++p;
            if (p >= end)
                break;
            if (p + 1 < end && p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
                p += 2;
            unsigned val = 0;
            const auto [next, ec] = std::from_chars(p, end, val, 16);
            if (ec != std::errc{} || val > 0xFFu) {
                rawCmdStatus = "Invalid hex byte (use space-separated hex, e.g. '5c 00 01 00 00')";
                rawCmdError = true;
                return;
            }
            bytes.push_back(static_cast<std::uint8_t>(val));
            p = next;
        }
        if (bytes.empty()) {
            rawCmdStatus = "Enter hex bytes first";
            rawCmdError = true;
            return;
        }

        auto alive = alive_;
        rawCmdStatus = "Sending…";
        rawCmdError = false;
        std::thread([this, alive, bytes = std::move(bytes)] {
            auto res = sendRawVendorCommand(bytes);
            aui::DispatchQueue::main.async([this, alive, res = std::move(res)] {
                if (!alive->load(std::memory_order_acquire))
                    return;
                if (!res.ok) {
                    rawCmdStatus = res.error;
                    rawCmdError = true;
                } else {
                    rawCmdStatus = std::format("RX cmd=0x{:02X} ok | {}", res.rx[2], formatPacketHex(res.rx, 24));
                    rawCmdError = false;
                }
                packetLogs = recentPacketLogs();
            });
        }).detach();
    }

private:
    // What the app knows about a slot and the keyboard cannot tell: macro names and key colours.
    struct AppSide {
        std::array<std::string, 16> macroNames;
        std::optional<KeyColors> keyColors;

        void addTo(ProfileData& p) const {
            for (auto& m : p.macros)
                m.name = macroNames[m.slot];
            p.keyColors = keyColors;
        }
    };

    AppSide appSide(int slot) const {
        const auto i = static_cast<std::size_t>(slot);
        return {macroSlotNames.get()[i], slotColors_[i]};
    }

    const LightLook* lookAt(int i) const {
        const auto& all = lightLooks.get();
        return i >= 0 && i < int(all.size()) ? &all[static_cast<std::size_t>(i)] : nullptr;
    }

    KeyColors shownKeyColors() const {
        KeyColors c{};
        for (std::size_t i = 0; i < keyCount; ++i)
            c[i] = keyColor[i].get();
        return c;
    }

    void showKeyColors(const std::optional<KeyColors>& colors) {
        const auto c = colors.value_or(KeyColors{});
        for (std::size_t i = 0; i < keyCount; ++i)
            if (keyColor[i].get() != c[i])
                keyColor[i] = c[i];
        if (keyColorsKnown.get() != colors.has_value())
            keyColorsKnown = colors.has_value();
    }

    void setSlotColors(int slot, const KeyColors& colors) {
        slotColors_[static_cast<std::size_t>(slot)] = colors;
        if (const auto err = saveSlotKeyColors(slotColors_); !err.empty())
            showResult(err, {});
    }

    void storeAndPushKeyColors() {
        keyColorsKnown = true;
        pushLight(true);
    }

    void brushDragChanged(float startX, float startY, float curX, float curY) {
        if (!lightsReady())
            return;
        if (!brushStroke_) {
            brushStroke_ = true;
            brushChanged_ = false;
            paintLastX_ = startX;
            paintLastY_ = startY;
        }
        const float dx = curX - paintLastX_, dy = curY - paintLastY_;
        const int steps = std::max(1, static_cast<int>(std::ceil(std::hypot(dx, dy) / 6.0f)));
        const auto rgb = brushColor.get();
        for (int s = 0; s <= steps; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(steps);
            const auto hit = hitTestKey(paintLastX_ + dx * t, paintLastY_ + dy * t, true);
            if (hit && (keyColor[*hit].get() != rgb || !keyColorsKnown.get())) {
                keyColor[*hit] = rgb;
                brushChanged_ = true;
            }
        }
        paintLastX_ = curX;
        paintLastY_ = curY;
    }

    void brushDragEnded() {
        brushStroke_ = false;
        if (brushChanged_)
            storeAndPushKeyColors();
    }

    // Writes the shown light off the main thread. Changes made while a write runs go out together
    // in the next one, so a slider or a live colour panel cannot build up a queue.
    void pushLight(bool withKeys) {
        lightQueued_ = true;
        keysQueued_ |= withKeys;
        if (!lightWriting_)
            writeQueuedLight();
    }

    // True when the painted keys must be written or cleared for `mode` (see keyColorsFor).
    bool keysOutOfStep(int mode) const { return keyColorsKnown.get() && keysLit_ != (mode == perKeyEffect); }

    void writeQueuedLight() {
        const bool edited = keysQueued_;
        const bool withKeys = edited || keysOutOfStep(light.get().mode);
        const int slot = profileIndex.get();
        const auto l = light.get();
        const auto keys = shownKeyColors();
        lightQueued_ = keysQueued_ = false;
        lightWriting_ = true;
        auto alive = alive_;
        std::thread([this, alive, edited, withKeys, slot, l, keys] {
            const auto err = writeLights(slot, l, withKeys ? &keys : nullptr);
            aui::DispatchQueue::main.async([this, alive, edited, withKeys, slot, l, keys, err] {
                if (!alive->load(std::memory_order_acquire))
                    return;
                lightWriting_ = false;
                if (!err.empty()) {
                    lightQueued_ = keysQueued_ = false;
                    if (busy.get()) // a task is running: its own refresh shows the real state
                        showResult(err, {});
                    else
                        runDeviceTask(err, [] { return std::string{}; });
                    return;
                }
                if (snapshot_)
                    putLight(snapshot_->global, l);
                if (withKeys)
                    keysLit_ = l.mode == perKeyEffect;
                if (edited)
                    setSlotColors(slot, keys);
                if (lightQueued_)
                    writeQueuedLight();
            });
        }).detach();
    }

    static void putLight(GlobalConfig& g, const LightSettings& l) {
        g.ledOn = l.on;
        g.ledDirection = l.direction;
        g.ledMode = l.mode;
        g.ledBrightness = l.brightness;
        g.ledSpeed = l.speed;
        g.ledColor = l.color;
    }

    static LightSettings lightOf(const GlobalConfig& g) {
        LightSettings l;
        l.on = g.ledOn;
        l.direction = g.ledDirection;
        l.mode = std::clamp(g.ledMode, 0, ledEffectCount - 1);
        l.brightness = std::clamp(g.ledBrightness, 0, 4);
        l.speed = std::clamp(g.ledSpeed, 0, 4);
        l.color = g.ledColor;
        return l;
    }

    static std::string summaryText(const ProfileData& p) {
        const auto s = profileSummary(p);
        return s.empty() ? std::string("Factory settings") : s;
    }

    void setSlotCopy(int slot, ProfileData p) {
        appSide(slot).addTo(p);
        auto& mine = slotCopies_[static_cast<std::size_t>(slot)];
        if (mine && mine->sameSettings(p))
            return;
        mine = std::move(p);
        if (const auto err = saveSlotCopy(slot, *mine); !err.empty())
            showResult(err, {});
        showSlotInfo(slot);
    }

    // Keeps the active slot's copy in step after every change, with no extra read. Macro contents and
    // the FN2/FN3 layers are not in a snapshot; they wait for the next full read.
    void updateSlotCopy(const DeviceSnapshot& snap) {
        const int slot = std::clamp(snap.global.profileIndex, 0, slotCount - 1);
        const auto& known = slotCopies_[static_cast<std::size_t>(slot)];
        if (!known)
            return;
        auto p = *known;
        p.rateIdx = snap.global.pollingRateIdx;
        std::copy_n(snap.global.raw18.begin() + 5, p.block.size(), p.block.begin());
        p.socd = snap.socdPairs;
        for (std::size_t i = 0; i < keyCount; ++i) {
            if (!keymap[i].configurable)
                continue;
            auto& k = p.keys[i];
            const auto& now = snap.keys[i];
            k.mode = now.mode;
            k.actUm = now.actUm;
            k.sel5 = now.sel5;
            k.sel6 = now.sel6;
            k.sel7 = now.sel7;
            k.rtPressUm = now.rtPressUm;
            k.rtReleaseUm = now.rtReleaseUm;
            k.topDzUm = now.topDzUm;
            k.botDzUm = now.botDzUm;
            k.map[0] = now.mapStd;
            k.map[1] = now.mapFn;
            k.rsPairHid = now.rsPairHid;
            if (now.keyType() != 6) {
                k.macroSlot = 0xFF;
                k.macroCount = 0;
            }
        }
        setSlotCopy(slot, std::move(p));
    }

    void showSlotInfo(int slot) {
        const auto i = static_cast<std::size_t>(slot);
        SlotInfo info;
        if (const auto& p = slotCopies_[i])
            info = {true, profileSummary(*p), missingProfileKeys(*p)};
        if (slotInfo[i].get() != info)
            slotInfo[i] = info;
    }

    bool setSettings(const AppSettings& s) {
        settings = s;
        const auto err = saveAppSettings(s);
        return err.empty() || showResult(err, {});
    }

    const StoredProfile* storedAt(int i) const {
        return i >= 0 && i < int(stored_.size()) ? &stored_[static_cast<std::size_t>(i)] : nullptr;
    }

    void setSlotNames(const SlotNames& names) {
        saveSlotNames(names);
        slotNames = names;
    }

    // Shows the outcome; true on success.
    bool showResult(const std::string& err, const std::string& okNote) {
        error = std::string{};
        note = err.empty() ? okNote : err;
        noteError = !err.empty();
        return err.empty();
    }

    // Runs `work` off the main thread with the app marked busy, then `done(result)` on it.
    template <class Work, class Done> void runWorker(std::string progress, Work work, Done done) {
        if (busy.get())
            return;
        busy = true;
        error = std::string{};
        note = std::move(progress);
        noteError = false;
        auto alive = alive_;
        std::thread([this, alive, work = std::move(work), done = std::move(done)]() mutable {
            auto out = work();
            aui::DispatchQueue::main.async([this, alive, out = std::move(out), done = std::move(done)] {
                if (!alive->load(std::memory_order_acquire))
                    return;
                busy = false;
                done(out);
            });
        }).detach();
    }

    // Reads the target slot (and `fromSlot`, if one is given), then shows what applying changes.
    void startPreview(std::string source, std::string newSlotName, int fromSlot, ProfileData data, int slot,
        bool exact = false) {
        const bool addKeys = settings.get().profileKeys && !exact; // a backup goes back as it was
        const auto fromSide = appSide(fromSlot >= 0 ? fromSlot : slot);
        const auto toSide = appSide(slot);
        struct Out {
            std::string error;
            ProfileData data;
            ApplyPreview preview;
        };
        runWorker(std::format("Reading P{}…", slot + 1),
            [=, target = slotTitle(slot)] {
                Out o;
                o.data = data;
                if (fromSlot >= 0) {
                    if (!(o.error = readSlotProfile(fromSlot, o.data)).empty())
                        return o;
                    fromSide.addTo(o.data);
                }
                ProfileData now;
                if (!(o.error = readSlotProfile(slot, now)).empty())
                    return o;
                toSide.addTo(now);
                if (!o.data.keyColors)
                    o.data.keyColors = now.keyColors; // the profile has none: keep the slot's
                o.preview = {source, "Changes to " + target, slot, {}, {}};
                o.data = adaptProfile(o.data, parseAppVersion(now.firmware), o.preview.warnings);
                if (addKeys)
                    addProfileKeys(o.data);
                if (auto w = unsavedContentWarning(now); !w.empty())
                    o.preview.warnings.push_back(std::move(w));
                o.preview.changes = diffProfiles(now, o.data);
                return o;
            },
            [this, newSlotName](const Out& o) {
                if (!showResult(o.error, {}))
                    return;
                if (o.preview.changes.empty()) {
                    std::string text = std::format("P{} already has these settings", o.preview.slot + 1);
                    for (const auto& w : o.preview.warnings)
                        text += ". " + w;
                    showResult({}, text);
                    return;
                }
                pendingApply_ = o.data;
                pendingSlotName_ = newSlotName;
                applyPreview = o.preview;
                showingApplyPreview = true;
            });
    }

    void applyTelemetryOnMain(const TelemetryFrame& f) {
        for (std::size_t i = 0; i < keyCount; ++i) {
            if (liveDepth[i].get() != f.depthUm[i])
                liveDepth[i] = f.depthUm[i];
            const bool phys = f.pressState[i] != 0 && f.pressState[i] != 0x0B;
            if (livePressed[i].get() != phys)
                livePressed[i] = phys;

            SocdLiveState socd = SocdLiveState::None;
            const int partner = socdPartner_[i];
            if (partner >= 0) {
                const bool os = f.osPressed[i] != 0;
                const bool pOs = f.osPressed[static_cast<std::size_t>(partner)] != 0;
                if (phys && !os)
                    socd = SocdLiveState::Suppressed;
                else if (!phys && os)
                    socd = SocdLiveState::OverlapTail;
                else if (os && pOs)
                    socd = SocdLiveState::BothActive;
            }
            if (liveSocdState[i].get() != socd)
                liveSocdState[i] = socd;
        }
        if (f.hasCal)
            applyCalibrationOnMain(f.cal);
    }

    void applyCalibrationOnMain(const CalibrationData& cal) {
        int count = 0;
        for (std::size_t i = 0; i < keyCount; ++i) {
            const bool ok = cal.isCalibrated(i);
            if (ok)
                ++count;
            if (keyCalibrated[i].get() != ok)
                keyCalibrated[i] = ok;
            if (keyRestCal[i].get() != cal.restCal[i])
                keyRestCal[i] = cal.restCal[i];
            if (keyMinCal[i].get() != cal.minCal[i])
                keyMinCal[i] = cal.minCal[i];
        }
        if (calibratedCount.get() != count)
            calibratedCount = count;
    }

    void syncKeyDraftsFromSnapshot(std::size_t idx) {
        if (!snapshot_)
            return;
        const auto& kc = snapshot_->keys[idx];
        actModeIdx = kc.actMode() == ActMode::RapidTrigger ? 2 : kc.actMode() == ActMode::Fixed ? 1 : 0;
        fieldVal[fieldSlot(NumField::ActDepth)] = std::clamp(kc.actUm / 1000.0, 0.10, 3.40);
        fieldVal[fieldSlot(NumField::RtPress)] = std::clamp(kc.rtPressUm / 1000.0, 0.01, 2.00);
        fieldVal[fieldSlot(NumField::RtRelease)] = std::clamp(kc.rtReleaseUm / 1000.0, 0.01, 2.00);
        fieldVal[fieldSlot(NumField::TopDz)] = std::clamp(kc.topDzUm / 1000.0, 0.00, 1.00);
        fieldVal[fieldSlot(NumField::BotDz)] = std::clamp(kc.botDzUm / 1000.0, 0.00, 1.00);
        rtBelowActOnly = fwV1111.get() && kc.rtBelowActOnly();

        intentEnabled = kc.intentEnabled();
        fieldVal[fieldSlot(NumField::IntentDMin)] = std::clamp(kc.intentDMinUm() / 1000.0, 0.05, 2.00);
        fieldVal[fieldSlot(NumField::IntentVThresh)] = double(std::clamp<int>(kc.intentVThresh(), 5, 1500));
        const auto rf = kc.intentRtFastUm();
        intentRtFastOn = rf >= 20;
        fieldVal[fieldSlot(NumField::IntentRtFast)] = rf >= 20 ? std::clamp(rf / 1000.0, 0.02, 0.99) : 0.10;
        clearAllEdits();
    }

    void applySocdDraft(const SocdPair& sp) {
        if (const auto a = findKeyByHid(sp.keyA))
            socdKeyAIdx = int(*a);
        if (const auto b = findKeyByHid(sp.keyB))
            socdKeyBIdx = int(*b);
        socdMode = std::clamp<int>(sp.mode, 0, 4);
        fieldVal[fieldSlot(NumField::SocdOvMin)] = sp.ovMinTicks() * 0.125;
        fieldVal[fieldSlot(NumField::SocdOvMax)] = sp.ovMaxTicks() * 0.125;
        socdDist = sp.uniformDist() ? 1 : 0;
        fieldVal[fieldSlot(NumField::SocdHyst)] = double(std::clamp(sp.hystUm(), 10, 630));
        socdBottomMode = sp.bothCancel() ? 1 : 0;
    }

    void applySnapshotOnMain(const DeviceSnapshot& snap) {
        const bool targetedV119 = macroTargetsV119();
        snapshot_ = std::make_shared<DeviceSnapshot>(snap);
        connected = true;

        std::string ver = snap.global.firmwareVersion;
        if (ver.starts_with("App "))
            ver.erase(0, 4);
        const int hz = pollingRatesHz[snap.global.pollingRateIdx];
        const std::string rate = hz >= 1000 ? std::format("{}k", hz / 1000) : std::format("{}", hz);
        statusText = std::format("{} · {} · P{}", ver, rate, snap.global.profileIndex + 1);
        firmwareVersion = snap.global.firmwareVersion;
        const bool v119 = parseAppVersion(snap.global.firmwareVersion) >= appV119;
        fwV119 = v119;
        fwV1110 = parseAppVersion(snap.global.firmwareVersion) >= appV1110;
        fwV1111 = parseAppVersion(snap.global.firmwareVersion) >= appV1111;
        if (monitor_)
            monitor_->setTriggerReportEnabled(fwV1110.get());
        if (targetedV119 != macroTargetsV119())
            recompileMacro(); // the script's V1.1.9-only features may now be errors, or allowed
        pollingRateIdx = snap.global.pollingRateIdx;
        profileIndex = snap.global.profileIndex;
        if (monitor_)
            monitor_->setShownSlot(snap.global.profileIndex);

        superResponsive = snap.global.superResponsive;
        rawAdc = snap.global.rawAdc;
        if (!lightWriting_ && !brushStroke_) { // else the write in flight is newer than this read
            if (const auto l = lightOf(snap.global); light.get() != l)
                light = l;
            keysLit_.reset(); // another slot or program may have changed them
            showKeyColors(slotColors_[static_cast<std::size_t>(std::clamp(snap.global.profileIndex, 0, slotCount - 1))]);
        }

        for (std::size_t i = 0; i < keyCount; ++i)
            if (keyConfig[i].get() != snap.keys[i])
                keyConfig[i] = snap.keys[i];

        applyCalibrationOnMain(snap.cal);
        socdPartner_.fill(-1);
        for (const auto& sp : snap.socdPairs) {
            const auto a = findKeyByHid(sp.keyA);
            const auto b = findKeyByHid(sp.keyB);
            if (a && b) {
                socdPartner_[*a] = int(*b);
                socdPartner_[*b] = int(*a);
            }
        }
        for (std::size_t i = 0; i < keyCount; ++i) {
            if (snap.keys[i].keyType() == 9 && snap.keys[i].rsPairHid != 0) {
                if (const auto b = findKeyByHid(snap.keys[i].rsPairHid)) {
                    socdPartner_[i] = int(*b);
                    socdPartner_[*b] = int(i);
                }
            }
        }
        socdPairs = snap.socdPairs;
        macroBindings = snap.macroBindings;
        if (!snap.socdPairs.empty())
            applySocdDraft(snap.socdPairs.front());

        syncKeyDraftsFromSnapshot(primaryKey.get());
        syncLabConfig();
        updateSlotCopy(snap);
    }

    // The focused key, with its partner when the keyboard has it in a SOCD pair. Keymap order, so moving
    // the focus from one key of the pair to the other keeps the graph.
    void syncTraceKeys() {
        const int focus = int(primaryKey.get());
        const int partner = socdPartner_[primaryKey.get()];
        const std::array keys = partner < 0 ? std::array{focus, -1} : std::array{std::min(focus, partner), std::max(focus, partner)};
        if (traceKeys.get() != keys)
            traceKeys = keys;
        if (!monitor_)
            return;
        const auto intent = [&](int k) { return k >= 0 && snapshot_ && snapshot_->keys[std::size_t(k)].intentEnabled(); };
        monitor_->configureTrace(keys[0], keys[1], intent(keys[0]) || intent(keys[1]));
    }

    void syncLabConfig() {
        syncTraceKeys();
        if (!monitor_)
            return;
        const std::size_t focus = primaryKey.get();
        const std::size_t sA = static_cast<std::size_t>(std::clamp<int>(socdKeyAIdx.get(), 0, int(keyCount) - 1));
        const std::size_t sB = static_cast<std::size_t>(std::clamp<int>(socdKeyBIdx.get(), 0, int(keyCount) - 1));
        std::array<KeyConfig, keyCount> kcs{};
        if (snapshot_)
            kcs = snapshot_->keys;
        monitor_->configureLab(focus, sA, sB, kcs);
    }

    static void onPacketLoggedStatic(void* ctx) {
        static_cast<Mg75Model*>(ctx)->notifyPacketLog();
    }

    void notifyPacketLog() {
        if (!alive_->load(std::memory_order_acquire) || !labTabActive_.load(std::memory_order_relaxed))
            return;
        if (!pendingLogScheduled_.exchange(true, std::memory_order_acq_rel)) {
            auto alive = alive_;
            aui::DispatchQueue::main.async([this, alive] {
                pendingLogScheduled_.store(false, std::memory_order_release);
                if (!alive->load(std::memory_order_acquire))
                    return;
                packetLogs = recentPacketLogs();
            });
        }
    }

    std::shared_ptr<DeviceSnapshot> snapshot_;
    std::vector<StoredProfile> stored_; // profileRows, with their settings
    ProfileData pendingApply_;          // what the open preview will write
    std::string pendingSlotName_;
    ProfileData exportData_;
    bool deleteBackup_ = false;
    SlotCopies slotCopies_ = loadSlotCopies();
    SlotKeyColors slotColors_ = loadSlotKeyColors(); // last painted by the app, per slot
    bool lightWriting_ = false; // a write is running
    std::optional<bool> keysLit_; // painted colours are on the active slot; empty = not known
    bool lightQueued_ = false;  // `light` changed since it started
    bool keysQueued_ = false;   // so did the key colours
    bool brushStroke_ = false;
    int askedLook_ = -1;
    bool brushChanged_ = false;
    SelectionMask selectionMask_{};
    std::vector<std::size_t> selectionOrder_; // selected keys, oldest first; back() is the focus
    float platePad_ = 10.0f;
    float plateScale_ = 1.24f;
    bool paintActive_ = false;
    bool paintTarget_ = true;
    float paintLastX_ = 0.0f;
    float paintLastY_ = 0.0f;
    std::size_t paintLastKey_ = keyCount;
    bool socdPickStroke_ = false; // the press that picked a SOCD key is still down
    std::array<int, keyCount> socdPartner_{};
    std::unique_ptr<LiveMonitor> monitor_;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    std::atomic<bool> labTabActive_{false};
    std::atomic<bool> traceScheduled_{false};
    std::shared_ptr<const TraceSnapshot> demoTrace_; // --tab press-demo
    std::mutex pendingMutex_;
    TelemetryFrame pendingFrame_{};
    std::atomic<bool> pendingScheduled_{false};
    std::mutex pendingLabMutex_;
    LabSnapshot pendingLab_{};
    std::atomic<bool> pendingLabScheduled_{false};
    std::atomic<bool> pendingLogScheduled_{false};
};

} // namespace mg75::ui
