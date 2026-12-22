#pragma once

#include "app_model.h"
#include "aui.h"
#include "guide_view.h"
#include "keymap.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace mg75::ui {

namespace lab_detail {

template <class Trailing, class Body>
void labCard(Mg75Model* model, const char* title, const char* subtitle, const char* symbol, aui::Color tint, Doc doc,
    const Trailing& trailing, const Body& body) {
    using namespace aui;
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
        HStack({.spacing = 10}, [&] {
            Image({.systemName = symbol})
                .font(Font::Title3)
                .foregroundStyle(ShapeStyle(tint))
                .frame({.width = 24});
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                Text(title).font(Font::Headline);
                Text(subtitle).font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
            });
            infoButton(model->guideLink(), doc);
            Spacer();
            trailing();
        }).padding(EdgeInsets{.top = 12, .leading = 16, .bottom = 12, .trailing = 16});

        Divider().padding(Edge::Set::Horizontal, 16);

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 10}, [&] { body(); })
            .padding(EdgeInsets{.top = 12, .leading = 16, .bottom = 14, .trailing = 16});
    })
        .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
        .background(ShapeStyle::Quinary, RoundedRectangle{12});
}

inline void metricPill(const char* label, const std::string& value, aui::ShapeStyle valueStyle = aui::ShapeStyle::Primary) {
    using namespace aui;
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 2}, [&] {
        Text(label).font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
        Text(value).font(Font::Callout).bold().monospacedDigit().foregroundStyle(valueStyle);
    })
        .padding(EdgeInsets{.top = 6, .leading = 10, .bottom = 6, .trailing = 10})
        .background(Color(1, 1, 1, 0.04), RoundedRectangle{8});
}

inline std::string formatIntervalHz(int speedCode, std::uint8_t bInterval) {
    if (bInterval == 0)
        return "—";
    if (speedCode >= 2) {
        // High-Speed microframe formula: 2^(bInterval - 1) * 125 us
        const int exp = std::clamp(int(bInterval) - 1, 0, 15);
        const int ticks = 1 << exp;
        const double hz = 8000.0 / double(ticks);
        if (hz >= 1000.0)
            return std::format("{:.0f} Hz ({} us)", hz, ticks * 125);
        return std::format("{:.1f} Hz ({:.2f} ms)", hz, ticks * 0.125);
    }
    const double hz = 1000.0 / double(bInterval);
    return std::format("{:.0f} Hz ({} ms)", hz, int(bInterval));
}

} // namespace lab_detail

// ---------------------------------------------------------------------------
// Card 1: USB Link & Descriptor Inspector (native port of usb_speed.py)

struct UsbInspectorCard {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto info = m->usbInfo.get();
        const bool busy = m->usbBusy.get();
        const double hz = m->labSnap.get().pollHz;

        lab_detail::labCard(m, "USB Link & Descriptors",
            "Read-only parent hub IOCTL speed, endpoints, and bInterval check", "waveform", Color::Teal, Doc::LabTools,
            [&] {
                Button("Inspect USB", {.systemImage = "arrow.clockwise"}, [m] { m->refreshUsbInfo(); })
                    .disabled(busy);
            },
            [&] {
                if (busy) {
                    Text("Querying parent USB hub descriptors…")
                        .font(Font::Callout)
                        .foregroundStyle(ShapeStyle::Secondary);
                    return;
                }
                if (!info.error.empty()) {
                    Text(info.error).font(Font::Callout).foregroundStyle(Color::Red);
                    return;
                }
                if (info.portNumber <= 0) {
                    Text("Click Inspect USB to query negotiated USB speed and endpoint descriptors.")
                        .font(Font::Callout)
                        .foregroundStyle(ShapeStyle::Secondary);
                    return;
                }

                HStack({.spacing = 8}, [&] {
                    lab_detail::metricPill("USB Speed", info.speedName,
                        info.speedCode >= 2 ? ShapeStyle(Color::Green) : ShapeStyle(Color::Orange));
                    lab_detail::metricPill("Device",
                        std::format("{:04X}:{:04X} · bcdUSB {:#06x} · EP0 {} B", info.vid, info.pid, info.bcdUsb,
                            int(info.maxPacketSize0)));
                    lab_detail::metricPill("Port / HS Qualifier",
                        std::format("Port #{} · {}", info.portNumber,
                            info.hasDeviceQualifier ? "HS Capable" : "FS Only"));
                    if (hz > 1.0) {
                        lab_detail::metricPill("Vendor Poll", std::format("{:.0f} Hz", hz), ShapeStyle(Color::Cyan));
                    }
                    Spacer();
                });

                Text(std::format("Hub: {}", info.hubInstanceId))
                    .font(Font::Caption.monospaced())
                    .foregroundStyle(ShapeStyle::Secondary);

                if (!info.endpoints.empty()) {
                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 3}, [&] {
                        for (const auto& ep : info.endpoints) {
                            const bool isIn = (ep.address & 0x80u) != 0;
                            const char* xfer = (ep.attributes & 3u) == 3u ? "INT"
                                             : (ep.attributes & 3u) == 2u ? "BULK"
                                                                          : "CTRL";
                            Text(std::format("IF {:d} (Class 0x{:02X})  EP 0x{:02X} {:<3s} {:<4s}  maxpkt={:2d} B  "
                                             "bInterval={:d}  -> {}",
                                     int(ep.iface), int(ep.ifaceClass), int(ep.address), isIn ? "IN" : "OUT", xfer,
                                     int(ep.maxPacketSize), int(ep.interval),
                                     lab_detail::formatIntervalHz(info.speedCode, ep.interval)))
                                .font(Font::Caption.monospaced())
                                .foregroundStyle(ep.address == 0x81 ? ShapeStyle(Color::Green) : ShapeStyle::Secondary);
                        }
                    })
                        .padding(10)
                        .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                        .background(Color(0.07, 0.08, 0.10), RoundedRectangle{8});
                }
            });
    }
};

// ---------------------------------------------------------------------------
// Card 2: Velocity Profiler & Live Intent Verifier (profile_velocity.py + verify_intent_live.py)

struct VelocityIntentLabCard {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto s = m->labSnap.get();
        const bool live = m->liveRunning.get();
        const std::size_t fk = s.focusKeyIdx < keyCount ? s.focusKeyIdx : 46;

        lab_detail::labCard(m, "Velocity Profiler & Intent Trigger Verifier",
            "Live 1 um downward speed (mm/s) and actuation depth classification", "bolt.fill", Color::Orange,
            Doc::LabTools,
            [&] {
                HStack({.spacing = 6}, [&] {
                    Button("A", [m] { m->applySelectionMask(makeMask({0x04}), true); });
                    Button("D", [m] { m->applySelectionMask(makeMask({0x07}), true); });
                    Button("W", [m] { m->applySelectionMask(makeMask({0x1A}), true); });
                    Button("S", [m] { m->applySelectionMask(makeMask({0x16}), true); });
                    Button(live ? "Stop Live" : "Start Live", {.systemImage = live ? "stop.fill" : "play.fill"},
                        [m] { m->toggleLive(); });
                    Button("Reset", {.systemImage = "arrow.counterclockwise"}, [m] { m->resetLabStats(); });
                });
            },
            [&] {
                HStack({.spacing = 8}, [&] {
                    lab_detail::metricPill("Focus Key", keymap[fk].name, ShapeStyle(Color::Accent));
                    lab_detail::metricPill("Live Speed", std::format("{:.0f} mm/s", s.liveVelMmS),
                        s.liveVelMmS >= 80.0 ? ShapeStyle(Color::Orange) : ShapeStyle::Primary);
                    lab_detail::metricPill("Peak Speed", std::format("{:.0f} mm/s", s.peakVelMmS));
                    lab_detail::metricPill("Early (0.1–0.6 mm)", std::format("{:.0f} mm/s", s.peakEarlyVelMmS),
                        ShapeStyle(Color::Cyan));
                    Spacer();
                });

                // Live velocity bar (0..400 mm/s)
                HStack({.spacing = 10}, [&] {
                    Text("0").font(Font::Caption).monospacedDigit().foregroundStyle(ShapeStyle::Secondary);
                    Canvas([liveV = s.liveVelMmS, peakV = s.peakEarlyVelMmS](GraphicsContext& ctx, CGSize sz) {
                        ctx.fill(Path::rect({{0, 0}, sz}), ShapeStyle::Quaternary);
                        const CGFloat lf = std::clamp<CGFloat>(CGFloat(liveV / 400.0), 0.0f, 1.0f);
                        if (lf > 0)
                            ctx.fill(Path::rect({{0, 0}, {sz.width * lf, sz.height}}), Color::Orange);
                        const CGFloat pf = std::clamp<CGFloat>(CGFloat(peakV / 400.0), 0.0f, 1.0f);
                        if (pf > 0.01f)
                            ctx.fill(Path::rect({{sz.width * pf - 1.0f, 0}, {2.0f, sz.height}}), Color::Cyan);
                    })
                        .clipShape(Capsule{})
                        .frame({.minWidth = 160, .maxWidth = infinity, .minHeight = 9, .maxHeight = 9});
                    Text("400+ mm/s").font(Font::Caption).monospacedDigit().foregroundStyle(ShapeStyle::Secondary);
                });

                // The host's Intent guess (polled depth + estimated speed) only runs when the firmware
                // has no trigger report (< App V1.1.10). With the report it is replaced, not shown beside it.
                if (!s.fwReportActive) {
                    HStack({.spacing = 8}, [&] {
                        lab_detail::metricPill("Intent Early",
                            s.intentEarlyCount > 0
                                ? std::format("{} (min {:.2f} · med {:.2f} · max {:.2f} mm)", s.intentEarlyCount,
                                      s.intentMinUm / 1000.0, s.intentMedUm / 1000.0, s.intentMaxUm / 1000.0)
                                : "0",
                            ShapeStyle(Color::Green));
                        lab_detail::metricPill("Normal Fallback",
                            s.normalFallbackCount > 0
                                ? std::format("{} (med {:.2f} mm)", s.normalFallbackCount, s.normalMedUm / 1000.0)
                                : "0");
                        lab_detail::metricPill("RT Re-Press", std::format("{}", s.rtRepressCount), ShapeStyle(Color::Orange));
                        lab_detail::metricPill("Early but slow", std::format("{}", s.intentSlowCount),
                            s.intentSlowCount > 0 ? ShapeStyle(Color::Red) : ShapeStyle::Secondary);
                        Spacer();
                    });

                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 3}, [&] {
                        if (s.intentEvents.empty()) {
                            Text("Press keys slowly (fallback) then tap rapidly (Intent Early) to log actuation depths & speeds.")
                                .font(Font::Caption.monospaced())
                                .foregroundStyle(ShapeStyle::Secondary);
                        } else {
                            const std::size_t show = std::min<std::size_t>(s.intentEvents.size(), 10);
                            for (std::size_t i = 0; i < show; ++i) {
                                const auto& ev = s.intentEvents[i];
                                const ShapeStyle st = ev.tone == 1 ? ShapeStyle(Color::Green)
                                                    : ev.tone == 3 ? ShapeStyle(Color::Orange)
                                                                   : ShapeStyle::Secondary;
                                Text(ev.text).font(Font::Caption.monospaced()).foregroundStyle(st);
                            }
                        }
                    })
                        .padding(10)
                        .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                        .background(Color(0.07, 0.08, 0.10), RoundedRectangle{8});
                }

                // Firmware's own verdict per press (cmd 0x1E, App V1.1.10+), Intent-enabled keys only.
                if (!s.fwReportActive) {
                    Text(m->connected.get() && !m->fwV1110.get()
                             ? "Firmware trigger report: needs App V1.1.10 firmware."
                             : "Firmware trigger report: starts with live telemetry on App V1.1.10 firmware.")
                        .font(Font::Caption)
                        .foregroundStyle(ShapeStyle::Secondary);
                    return;
                }
                Text("Firmware trigger report (keyboard's own depth and speed, Intent-enabled keys)")
                    .font(Font::Callout.weight(Font::Weight::Semibold));
                HStack({.spacing = 8}, [&] {
                    lab_detail::metricPill("FW Intent",
                        s.fwIntentCount > 0
                            ? std::format("{} (med {:.2f} mm)", s.fwIntentCount, s.fwIntentMedUm / 1000.0)
                            : "0",
                        ShapeStyle(Color::Green));
                    lab_detail::metricPill("FW Normal",
                        s.fwNormalCount > 0
                            ? std::format("{} (med {:.2f} mm)", s.fwNormalCount, s.fwNormalMedUm / 1000.0)
                            : "0");
                    lab_detail::metricPill("FW RT / RT fast", std::format("{} / {}", s.fwRtCount, s.fwRtFastCount),
                        ShapeStyle(Color::Orange));
                    lab_detail::metricPill("Intent, v < gate", std::format("{}", s.fwIntentSlowCount),
                        s.fwIntentSlowCount > 0 ? ShapeStyle(Color::Red) : ShapeStyle::Secondary);
                    Spacer();
                });
                // docs/firmware-contract.md §2 "cmd 0x1E Intent below its gate answer".
                Text(m->fwV1111.get()
                         ? "App V1.1.11+: Intent and rt_fast entries report the speed of the check that confirmed the "
                           "trigger, so \"Intent, v < gate\" should stay 0. Any count there is a real anomaly."
                         : "App V1.1.10: the reported speed is measured again one scan after the trigger, so "
                           "\"Intent, v < gate\" can count presses that passed the gate (a logging artifact). "
                           "App V1.1.11 reports the decision speed.")
                    .font(Font::Caption)
                    .foregroundStyle(ShapeStyle::Secondary);
                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 3}, [&] {
                    if (s.fwEvents.empty()) {
                        Text("Press a key with Intent enabled: each press shows the firmware's reason, depth and speed.")
                            .font(Font::Caption.monospaced())
                            .foregroundStyle(ShapeStyle::Secondary);
                    } else {
                        const std::size_t show = std::min<std::size_t>(s.fwEvents.size(), 10);
                        for (std::size_t i = 0; i < show; ++i) {
                            const auto& ev = s.fwEvents[i];
                            const ShapeStyle st = ev.tone == 1 ? ShapeStyle(Color::Green)
                                                : ev.tone == 3 ? ShapeStyle(Color::Orange)
                                                               : ShapeStyle::Secondary;
                            Text(ev.text).font(Font::Caption.monospaced()).foregroundStyle(st);
                        }
                    }
                })
                    .padding(10)
                    .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                    .background(Color(0.07, 0.08, 0.10), RoundedRectangle{8});
            });
    }
};

// ---------------------------------------------------------------------------
// Card 3: SOCD Overlap & Transition Analyzer (native port of capture_socd_trace.py)

struct SocdTraceLabCard {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto s = m->labSnap.get();
        const char* nameA = keymap[s.socdKeyAIdx < keyCount ? s.socdKeyAIdx : 46].name;
        const char* nameB = keymap[s.socdKeyBIdx < keyCount ? s.socdKeyBIdx : 48].name;
        const std::string title = std::format("SOCD Overlap Analyzer ({} <-> {})", nameA, nameB);

        lab_detail::labCard(m, title.c_str(),
            "Measures post-SOCD OS key flip overlaps, neutral gaps, and bell/uniform distribution",
            "arrow.left.arrow.right", Color::Purple, Doc::LabTools,
            [&] {
                Button("Reset", {.systemImage = "arrow.counterclockwise"}, [m] { m->resetLabStats(); });
            },
            [&] {
                HStack({.spacing = 8}, [&] {
                    lab_detail::metricPill("Overlap Flips", std::format("{}", s.overlapFlips), ShapeStyle(Color::Purple));
                    lab_detail::metricPill("Direct (0 ms)", std::format("{}", s.directFlips), ShapeStyle(Color::Orange));
                    lab_detail::metricPill("Neutral Gaps", std::format("{}", s.neutralGaps));
                    lab_detail::metricPill("Dual Holds (>35 ms)", std::format("{}", s.longDualHolds));
                    Spacer();
                });

                if (s.overlapFlips > 0) {
                    Text(std::format("Micro-overlaps (<=35 ms): min {:.2f} ms · med {:.2f} ms · mean {:.2f} ms · "
                                     "max {:.2f} ms · stdev {:.2f} ms",
                             s.ovMinMs, s.ovMedMs, s.ovMeanMs, s.ovMaxMs, s.ovStdevMs))
                        .font(Font::Caption.monospaced())
                        .foregroundStyle(Color::Purple);

                    // 20-bin visual overlap histogram (0.0..10.0 ms, 0.5 ms per bin)
                    int peak = 1;
                    for (int c : s.ovHistBins)
                        peak = std::max(peak, c);

                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 4}, [&] {
                        HStack({.alignment = VerticalAlignment::Bottom, .spacing = 3}, [&] {
                            for (std::size_t b = 0; b < s.ovHistBins.size(); ++b) {
                                const int cnt = s.ovHistBins[b];
                                const CGFloat bh = cnt > 0 ? std::max<CGFloat>(4.0f, 54.0f * CGFloat(cnt) / CGFloat(peak))
                                                           : 2.0f;
                                RoundedRectangle{2}
                                    .fill(cnt > 0 ? Color::Purple : Color(1, 1, 1, 0.08))
                                    .frame({.minWidth = 8, .maxWidth = infinity, .minHeight = bh, .maxHeight = bh});
                            }
                        }).frame({.maxWidth = infinity, .minHeight = 56, .maxHeight = 56});

                        HStack([] {
                            Text("0.0 ms");
                            Spacer();
                            Text("2.5 ms");
                            Spacer();
                            Text("5.0 ms");
                            Spacer();
                            Text("7.5 ms");
                            Spacer();
                            Text("10+ ms");
                        })
                            .font(Font::Caption)
                            .monospacedDigit()
                            .foregroundStyle(ShapeStyle::Secondary);
                    })
                        .padding(10)
                        .frame({.maxWidth = infinity})
                        .background(Color(0.07, 0.08, 0.10), RoundedRectangle{8});
                }

                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 3}, [&] {
                    if (s.socdEvents.empty()) {
                        Text(std::format("Strafe {} <-> {} rapidly to measure micro-overlap distribution, neutral gaps, "
                                         "and dual bottom-out holds.",
                                 nameA, nameB))
                            .font(Font::Caption.monospaced())
                            .foregroundStyle(ShapeStyle::Secondary);
                    } else {
                        const std::size_t show = std::min<std::size_t>(s.socdEvents.size(), 10);
                        for (std::size_t i = 0; i < show; ++i) {
                            const auto& ev = s.socdEvents[i];
                            const ShapeStyle st = ev.tone == 2 ? ShapeStyle(Color::Purple)
                                                : ev.tone == 3 ? ShapeStyle(Color::Orange)
                                                               : ShapeStyle::Secondary;
                            Text(ev.text).font(Font::Caption.monospaced()).foregroundStyle(st);
                        }
                    }
                })
                    .padding(10)
                    .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                    .background(Color(0.07, 0.08, 0.10), RoundedRectangle{8});
            });
    }
};

// ---------------------------------------------------------------------------
// Card 4: Raw HID Vendor Protocol Console (TX/RX log + safe sender)

struct RawConsoleCard {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto logs = m->packetLogs.get();
        const auto status = m->rawCmdStatus.get();
        const bool statusErr = m->rawCmdError.get();
        const bool logTel = m->logTelemetry.get();

        lab_detail::labCard(m, "Raw HID Protocol Console (0xFFA0)",
            "Live JingTai V1 TX/RX monitor & safe framed command sender (DFU & reset blocked)", "gearshape.fill",
            Color::Blue, Doc::LabTools,
            [&] {
                HStack({.spacing = 8}, [&] {
                    Text("Log 0x12/0x1E").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                    Toggle("Log 0x12/0x1E",
                        Binding<bool>([m] { return m->logTelemetry.get(); },
                            [m](bool on) { m->setLogTelemetry(on); }))
                        .toggleStyle(ToggleStyle::Switch)
                        .labelsHidden();
                    Button("Copy", {.systemImage = "doc.on.doc"}, [m] { m->copyConsoleLog(); })
                        .disabled(logs.empty());
                    Button("Clear", {.systemImage = "trash"}, [m] { m->clearConsoleLog(); })
                        .disabled(logs.empty());
                });
            },
            [&] {
                // Quick read-only probes
                HStack({.spacing = 6}, [&] {
                    Text("Quick probes:").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                    Button("Version (0x01)", [m] {
                        m->rawCmdInput = "5c 00 01 00 00";
                        m->sendRawHex("5c 00 01 00 00");
                    });
                    Button("Global (0x18)", [m] {
                        m->rawCmdInput = "5c 00 18 00 00";
                        m->sendRawHex("5c 00 18 00 00");
                    });
                    Button("Rate (0x00/50)", [m] {
                        m->rawCmdInput = "5c 00 00 00 50 00";
                        m->sendRawHex("5c 00 00 00 50 00");
                    });
                    Button("Profile (0x00/70)", [m] {
                        m->rawCmdInput = "5c 00 00 00 70 00";
                        m->sendRawHex("5c 00 00 00 70 00");
                    });
                    Spacer();
                });

                // Custom raw hex input (auto-computes len & checksum)
                HStack({.spacing = 8}, [&] {
                    TextField("5c 00 01 00 00 (auto len & checksum)", Binding<std::string>(m->rawCmdInput))
                        .font(Font::Callout.monospaced())
                        .frame({.minWidth = 240, .maxWidth = infinity})
                        .onSubmit([m] { m->sendRawHex(m->rawCmdInput.get()); });
                    Button("Send", [m] { m->sendRawHex(m->rawCmdInput.get()); })
                        .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                        .tint(Color::Blue);
                });

                if (!status.empty()) {
                    Text(status)
                        .font(Font::Caption.monospaced())
                        .foregroundStyle(statusErr ? ShapeStyle(Color::Red) : ShapeStyle(Color::Green));
                }

                // Live TX/RX packet stream (newest at top, up to 24 visible)
                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 3}, [&] {
                    if (logs.empty()) {
                        Text(logTel ? "Waiting for HID packets…"
                                    : "No config packets logged yet (click Refresh or a quick probe above).")
                            .font(Font::Caption.monospaced())
                            .foregroundStyle(ShapeStyle::Secondary);
                    } else {
                        const std::size_t total = logs.size();
                        const std::size_t show = std::min<std::size_t>(total, 24);
                        for (std::size_t k = 0; k < show; ++k) {
                            const auto& e = logs[total - 1 - k];
                            Text(std::format("#{:03d} {:6.2f}s {} 0x{:02X} {:<20s} | {}", e.seq, e.relSeconds,
                                     e.isTx ? "TX" : "RX", int(e.cmd), e.summary, formatPacketHex(e.raw, 24)))
                                .font(Font::Caption.monospaced())
                                .foregroundStyle(e.isTx ? ShapeStyle(Color::Cyan) : ShapeStyle::Primary);
                        }
                    }
                })
                    .padding(10)
                    .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                    .background(Color(0.07, 0.08, 0.10), RoundedRectangle{8});
            });
    }
};

// ---------------------------------------------------------------------------
// Complete Lab Section

struct LabSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        View<UsbInspectorCard>({.model = props.model});
        View<VelocityIntentLabCard>({.model = props.model});
        View<SocdTraceLabCard>({.model = props.model});
        View<RawConsoleCard>({.model = props.model});
    }
};

} // namespace mg75::ui
