#pragma once

#include "lab_analyzer.h"
#include "mg75.h"
#include "press_trace.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

namespace mg75 {

// Background HID Hall telemetry reader (cmd 0x12 page 2/3, plus page 7/8 during calibration)
// paired with a zero-idle-CPU Win32 Raw Input (WM_INPUT) listener for true 8 kHz (0.125 ms)
// SOCD overlap measurement on the Lab tab.
class LiveMonitor {
public:
    using Callback = std::function<void(const TelemetryFrame&)>;
    using LabCallback = std::function<void(const LabSnapshot&)>;

    using SlotCallback = std::function<void(int)>;
    using TraceCallback = std::function<void()>; // the press graph has something new

    explicit LiveMonitor(Callback onChange = {}, LabCallback onLab = {}, SlotCallback onSlot = {},
        TraceCallback onTrace = {});
    ~LiveMonitor();
    LiveMonitor(const LiveMonitor&) = delete;
    LiveMonitor& operator=(const LiveMonitor&) = delete;

    void setIncludeCal(bool include) { includeCal_.store(include, std::memory_order_relaxed); }
    void setLabEnabled(bool enable) { labEnabled_.store(enable, std::memory_order_relaxed); }
    // The slot the app shows. While the keyboard is on another one (its own FN keys switch without
    // telling), onSlot is called with it four times a second.
    void setShownSlot(int slot) { shownSlot_.store(slot, std::memory_order_relaxed); }
    // Poll the cmd 0x1E firmware trigger report for the Lab and the press graph (App V1.1.10+ only).
    void setTriggerReportEnabled(bool enable) { triggerReport_.store(enable, std::memory_order_relaxed); }
    void configureLab(std::size_t focusKey, std::size_t socdA, std::size_t socdB,
        const std::array<KeyConfig, keyCount>& keys);
    // Press graph: records these keys while on (keyB -1 = one key). `intent` asks the firmware which
    // presses a velocity check fired (needs the trigger report).
    void setTraceEnabled(bool enable) { traceEnabled_.store(enable, std::memory_order_relaxed); }
    void configureTrace(int keyA, int keyB, bool intent);
    TraceSnapshot latestTrace() const;
    void resetLabStats();
    LabSnapshot latestLab() const;
    TelemetryFrame latest() const;

private:
    void loop();
    void rawInputLoop();

    Callback onChange_;
    LabCallback onLab_;
    SlotCallback onSlot_;
    TraceCallback onTrace_;
    std::atomic<int> shownSlot_{-1}; // -1 = nothing shown yet
    std::chrono::steady_clock::time_point t0_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> includeCal_{false};
    std::atomic<bool> labEnabled_{false};
    std::atomic<bool> triggerReport_{false};
    std::atomic<bool> traceEnabled_{false};
    std::atomic<bool> traceIntent_{false};
    std::atomic<bool> triggerRebase_{true}; // next report sets the baseline seq instead of logging
    std::atomic<unsigned long> rawThreadId_{0};
    mutable std::mutex mutex_;
    TelemetryFrame frame_{};
    mutable std::mutex labMutex_;
    LabAnalyzer lab_;
    mutable std::mutex traceMutex_;
    PressTrace trace_;
    std::thread worker_;
    std::thread rawWorker_;
};

} // namespace mg75
