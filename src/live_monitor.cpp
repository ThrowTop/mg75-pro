#include "live_monitor.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <chrono>

namespace mg75 {
namespace {

// High-resolution sleep using CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+/11)
// so 1-4 ms waits do NOT get rounded up to Windows' default 15.625 ms (64 Hz) timer tick.
void sleepPreciseMs(HANDLE timer, int ms) {
    if (ms <= 0)
        return;
    if (timer) {
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(ms) * 10000LL;
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }
    Sleep(static_cast<DWORD>(ms));
}

// Resolve a Win32 Raw Input keyboard event (VKey + MakeCode + Flags) to our keymap index.
int rawKeyToIndex(const RAWKEYBOARD& kb) {
    UINT vk = kb.VKey;
    const bool e0 = (kb.Flags & RI_KEY_E0) != 0;
    if (vk == VK_SHIFT)
        vk = MapVirtualKeyW(kb.MakeCode, MAPVK_VSC_TO_VK_EX);
    else if (vk == VK_CONTROL)
        vk = e0 ? VK_RCONTROL : VK_LCONTROL;
    else if (vk == VK_MENU)
        vk = e0 ? VK_RMENU : VK_LMENU;

    for (std::size_t i = 0; i < keyCount; ++i) {
        if (!keymap[i].configurable)
            continue;
        if (hidToWindowsVk(keymap[i].hid) == static_cast<int>(vk))
            return static_cast<int>(i);
    }
    return -1;
}

struct RawInputCtx {
    std::chrono::steady_clock::time_point t0;
    std::atomic<bool>* labEnabled = nullptr;
    std::mutex* labMutex = nullptr;
    LabAnalyzer* lab = nullptr;
    LiveMonitor::LabCallback* onLab = nullptr;
    std::atomic<bool>* traceEnabled = nullptr;
    std::mutex* traceMutex = nullptr;
    PressTrace* trace = nullptr;
    LiveMonitor::TraceCallback* onTrace = nullptr;
};

LRESULT CALLBACK rawInputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (msg == WM_INPUT) {
        auto* ctx = reinterpret_cast<RawInputCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        const bool lab = ctx && ctx->labEnabled->load(std::memory_order_relaxed);
        const bool trace = ctx && ctx->traceEnabled->load(std::memory_order_relaxed);
        if (lab || trace) {
            RAWINPUT ri{};
            UINT sz = sizeof(ri);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) !=
                    static_cast<UINT>(-1) &&
                ri.header.dwType == RIM_TYPEKEYBOARD) {
                const int idx = rawKeyToIndex(ri.data.keyboard);
                if (idx >= 0) {
                    const double tMs =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ctx->t0).count();
                    const bool isDown = (ri.data.keyboard.Flags & RI_KEY_BREAK) == 0;
                    if (trace) {
                        bool drawn = false;
                        {
                            std::scoped_lock lock(*ctx->traceMutex);
                            drawn = ctx->trace->feedOutput(tMs, static_cast<std::size_t>(idx), isDown);
                        }
                        if (drawn && *ctx->onTrace)
                            (*ctx->onTrace)();
                    }
                    bool changed = false;
                    LabSnapshot snap;
                    if (lab) {
                        std::scoped_lock lock(*ctx->labMutex);
                        changed = ctx->lab->feedRawKeyEvent(tMs, static_cast<std::size_t>(idx), isDown);
                        if (changed)
                            snap = ctx->lab->snapshot();
                    }
                    if (changed && ctx->onLab && *ctx->onLab)
                        (*ctx->onLab)(snap);
                }
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

LiveMonitor::LiveMonitor(Callback onChange, LabCallback onLab, SlotCallback onSlot, TraceCallback onTrace)
    : onChange_(std::move(onChange)),
      onLab_(std::move(onLab)),
      onSlot_(std::move(onSlot)),
      onTrace_(std::move(onTrace)),
      t0_(std::chrono::steady_clock::now()),
      worker_([this] { loop(); }),
      rawWorker_([this] { rawInputLoop(); }) {}

LiveMonitor::~LiveMonitor() {
    stop_.store(true, std::memory_order_relaxed);
    const DWORD tid = rawThreadId_.load(std::memory_order_acquire);
    if (tid != 0)
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    if (worker_.joinable())
        worker_.join();
    if (rawWorker_.joinable())
        rawWorker_.join();
}

TelemetryFrame LiveMonitor::latest() const {
    std::scoped_lock lock(mutex_);
    return frame_;
}

void LiveMonitor::configureLab(std::size_t focusKey, std::size_t socdA, std::size_t socdB,
    const std::array<KeyConfig, keyCount>& keys) {
    std::scoped_lock lock(labMutex_);
    lab_.configure(focusKey, socdA, socdB, keys);
}

void LiveMonitor::configureTrace(int keyA, int keyB, bool intent) {
    traceIntent_.store(intent, std::memory_order_relaxed);
    std::scoped_lock lock(traceMutex_);
    trace_.configure(keyA, keyB);
}

TraceSnapshot LiveMonitor::latestTrace() const {
    std::scoped_lock lock(traceMutex_);
    return trace_.snapshot();
}

void LiveMonitor::resetLabStats() {
    LabSnapshot snap;
    {
        std::scoped_lock lock(labMutex_);
        lab_.resetStats();
        snap = lab_.snapshot();
        triggerRebase_.store(true, std::memory_order_relaxed);
    }
    if (onLab_)
        onLab_(snap);
}

LabSnapshot LiveMonitor::latestLab() const {
    std::scoped_lock lock(labMutex_);
    return lab_.snapshot();
}

void LiveMonitor::rawInputLoop() {
    rawThreadId_.store(GetCurrentThreadId(), std::memory_order_release);

    static constexpr wchar_t kClassName[] = L"MG75RawInputSink";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &rawInputWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    RawInputCtx ctx{t0_, &labEnabled_, &labMutex_, &lab_, &onLab_, &traceEnabled_, &traceMutex_, &trace_, &onTrace_};
    HWND hwnd = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, &ctx);
    if (!hwnd)
        return;

    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01; // Generic Desktop
    rid.usUsage = 0x06;     // Keyboard
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = hwnd;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        {
            std::scoped_lock lock(labMutex_);
            lab_.setRawInputActive(true);
        }
        MSG msg{};
        while (!stop_.load(std::memory_order_relaxed) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = nullptr;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
    }

    DestroyWindow(hwnd);
}

void LiveMonitor::loop() {
    HANDLE hiResTimer = CreateWaitableTimerExW(nullptr, nullptr,
        CREATE_WAITABLE_TIMER_MANUAL_RESET | CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    int calTick = 0;
    std::uint16_t triggerSeq = 0;
    bool triggerWasOn = false;
    bool reportWasOn = false;
    auto nextTriggerPoll = std::chrono::steady_clock::now();
    auto nextSlotPoll = nextTriggerPoll;
    TelemetryFrame prev{};
    bool hasPrev = false;

    while (!stop_.load(std::memory_order_relaxed)) {
        const bool wantCal = includeCal_.load(std::memory_order_relaxed) && ((calTick++ % 16) == 0);
        TelemetryFrame next = prev;
        const auto err = readTelemetryFrame(next, wantCal);
        next.error = err;

        // Sample post-SOCD OS HID output state (thread-safe kernel async key table).
        for (std::size_t i = 0; i < keyCount; ++i) {
            const int vk = keymap[i].configurable ? hidToWindowsVk(keymap[i].hid) : 0;
            next.osPressed[i] = (vk != 0 && (GetAsyncKeyState(vk) & 0x8000) != 0) ? 1u : 0u;
        }

        const double tMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count();

        bool changed = !hasPrev || next.error != prev.error || next.depthUm != prev.depthUm ||
                       next.pressState != prev.pressState || next.osPressed != prev.osPressed;
        if (!changed && wantCal && next.hasCal) {
            changed = !prev.hasCal || next.cal.minCal != prev.cal.minCal || next.cal.restCal != prev.cal.restCal;
        }

        if (changed) {
            {
                std::scoped_lock lock(mutex_);
                frame_ = next;
            }
            prev = next;
            hasPrev = true;
            if (onChange_)
                onChange_(next);
        }

        const bool labOn = labEnabled_.load(std::memory_order_relaxed);
        if (labOn && err.empty()) {
            bool labChanged = false;
            LabSnapshot snap;
            {
                std::scoped_lock lock(labMutex_);
                labChanged = lab_.feed(tMs, next);
                if (labChanged)
                    snap = lab_.snapshot();
            }
            if (labChanged && onLab_)
                onLab_(snap);
        }

        const bool traceOn = traceEnabled_.load(std::memory_order_relaxed);
        bool traceMoved = false;
        if (traceOn && err.empty()) {
            {
                std::scoped_lock lock(traceMutex_);
                traceMoved = trace_.feed(tMs, next);
            }
            if (traceMoved && onTrace_)
                onTrace_();
        }

        // Firmware trigger report: one ~1 ms request every 10 ms. The log keeps the 9 newest
        // presses and a reply carries the 6 newest, so only a burst of > 6 presses inside
        // one 10 ms window could lose entries.
        // The press graph asks only while its keys move.
        const bool reportOn = err.empty() && triggerReport_.load(std::memory_order_relaxed) &&
                              (labOn || (traceOn && traceIntent_.load(std::memory_order_relaxed)));
        if (reportOn != reportWasOn) {
            reportWasOn = reportOn;
            triggerRebase_.store(true, std::memory_order_relaxed);
        }
        const bool triggerOn = labOn && reportOn;
        if (triggerOn != triggerWasOn) {
            triggerWasOn = triggerOn;
            triggerRebase_.store(true, std::memory_order_relaxed);
            LabSnapshot snap;
            {
                std::scoped_lock lock(labMutex_);
                lab_.setTriggerReportActive(triggerOn);
                lab_.takeDirty();
                snap = lab_.snapshot();
            }
            if (onLab_)
                onLab_(snap);
        }
        if (reportOn && (labOn || traceMoved || triggerRebase_.load(std::memory_order_relaxed)) &&
            std::chrono::steady_clock::now() >= nextTriggerPoll) {
            nextTriggerPoll = std::chrono::steady_clock::now() + std::chrono::milliseconds(10);
            TriggerReport rep;
            if (readTriggerReport(rep).empty()) {
                if (triggerRebase_.exchange(false, std::memory_order_relaxed)) {
                    triggerSeq = rep.seq;
                } else if (rep.seq != triggerSeq) {
                    const std::size_t fresh = std::min<std::size_t>(
                        static_cast<std::uint16_t>(rep.seq - triggerSeq), rep.entries.size());
                    triggerSeq = rep.seq;
                    if (traceOn) {
                        std::scoped_lock lock(traceMutex_);
                        for (std::size_t k = fresh; k-- > 0;) {
                            const auto& e = rep.entries[k];
                            const auto reason = TriggerReason(e.reason);
                            if (reason != TriggerReason::Intent && reason != TriggerReason::RtFast)
                                continue;
                            if (const auto key = findKeyByMatrix(e.row, e.col))
                                trace_.markIntent(*key);
                        }
                    }
                    const double nowMs =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count();
                    LabSnapshot snap;
                    if (labOn) {
                        std::scoped_lock lock(labMutex_);
                        for (std::size_t k = fresh; k-- > 0;)
                            lab_.feedTrigger(nowMs, rep.entries[k]);
                        lab_.takeDirty();
                        snap = lab_.snapshot();
                    }
                    if (labOn && onLab_)
                        onLab_(snap);
                }
            }
        }

        if (!err.empty()) {
            sleepPreciseMs(hiResTimer, 400);
            continue;
        }

        if (const int shown = shownSlot_.load(std::memory_order_relaxed);
            shown >= 0 && std::chrono::steady_clock::now() >= nextSlotPoll) {
            nextSlotPoll = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
            int slot = shown;
            if (pollActiveSlot(slot).empty() && slot != shown && onSlot_)
                onSlot_(slot);
        }

        // Lab tab on firmware without the cmd 0x1E trigger report (< App V1.1.10): never sleep,
        // so blocking vendor reads pace the loop at ~400-550 Hz and the host can guess where an
        // Intent press fired. With the trigger report the firmware says exactly why and where each
        // press fired, so the Lab uses normal pacing (1 ms while keys move, 4 ms at rest) and sends
        // the keyboard far fewer telemetry requests.
        if (labOn && !triggerOn)
            continue;

        bool anyActive = false;
        for (std::size_t i = 0; i < keyCount; ++i) {
            if (next.depthUm[i] != 0 || (next.pressState[i] != 0 && next.pressState[i] != 0x0B) ||
                next.osPressed[i] != 0) {
                anyActive = true;
                break;
            }
        }
        sleepPreciseMs(hiResTimer, anyActive ? 1 : 4);
    }

    if (hiResTimer)
        CloseHandle(hiResTimer);
}

} // namespace mg75
