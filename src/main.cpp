#include "actions_view.h"
#include "app_model.h"
#include "aui.h"
#include "guide.h"
#include "guide_view.h"
#include "keyboard_view.h"
#include "keymap.h"
#include "lab_view.h"
#include "lights_view.h"
#include "macros_view.h"
#include "mg75.h"
#include "press_view.h"
#include "profiles_view.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

using namespace aui;
using namespace mg75::ui;

namespace {

constexpr double labelWidth = 185;

void rowLabel(Mg75Model* model, const char* title, Doc doc, const std::string& subtitle = {}, bool warn = false) {
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
        HStack({.spacing = 4}, [&] {
            Text(title);
            infoButton(model->guideLink(), doc);
        });
        if (!subtitle.empty())
            Text(subtitle)
                .font(Font::Caption)
                .foregroundStyle(warn ? ShapeStyle(Color::Red) : ShapeStyle::Secondary);
    }).frame({.width = labelWidth, .alignment = Alignment::Leading});
}

template <class Trailing, class Body>
void sectionCard(Mg75Model* model, const char* title, const char* subtitle, const char* symbol, Color tint, bool lit,
    Doc doc, const Trailing& trailing, const Body& body) {
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
        HStack({.spacing = 10}, [&] {
            Image({.systemName = symbol})
                .font(Font::Title3)
                .foregroundStyle(lit ? ShapeStyle(tint) : ShapeStyle::Tertiary)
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

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 12}, [&] { body(); })
            .padding(EdgeInsets{.top = 14, .leading = 16, .bottom = 16, .trailing = 16});
    })
        .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
        .background(ShapeStyle::Quinary, RoundedRectangle{12});
}

// ---------------------------------------------------------------------------
// Fine-grained retained views (each observes ONLY its own tracked properties)

// Single numeric Slider + TextField row: dragging this slider or typing in its
// box invalidates ONLY this row, never sibling rows, the keyboard, or chrome.
struct NumberRowView {
    struct Props {
        Mg75Model* model = nullptr;
        NumField field = NumField::ActDepth;
        const char* title = "";
        const char* subtitle = "";
        Doc doc = Doc::Actuation;
        std::optional<Color> tint = std::nullopt;

        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const NumField f = props.field;
        const std::size_t idx = fieldSlot(f);
        const auto s = specOf(f);
        const bool invalid = m->fieldInvalid[idx].get();
        const std::string sub = invalid
            ? std::format("Enter {} to {}", formatField(f, s.minVal), formatField(f, s.maxVal))
            : std::string(props.subtitle);

        HStack({.spacing = 10}, [&] {
            rowLabel(m, props.title, props.doc, sub, invalid);

            const Binding<double> sliderBind(
                [m, f] {
                    const auto sp = specOf(f);
                    return std::clamp(m->fieldVal[fieldSlot(f)].get(), sp.minVal, sp.sliderMax);
                },
                [m, f](double v) {
                    m->clearEdit(f);
                    m->setFieldValue(f, v);
                });

            const ClosedRange<double> bounds{s.minVal, s.sliderMax};
            if (s.showTicks) {
                Slider(sliderBind, bounds, s.snapStep)
                    .tint(props.tint.value_or(Color::Accent))
                    .frame({.minWidth = 120, .maxWidth = infinity});
            } else {
                Slider(sliderBind, bounds, 0.0)
                    .sliderTickMarksHidden(true)
                    .tint(props.tint.value_or(Color::Accent))
                    .frame({.minWidth = 120, .maxWidth = infinity});
            }

            TextField("", Binding<std::string>(
                              [m, f] {
                                  const auto& ed = m->fieldEdit[fieldSlot(f)].get();
                                  return ed ? *ed : formatField(f, m->fieldVal[fieldSlot(f)].get());
                              },
                              [m, f](const std::string& text) {
                                  const std::size_t slot = fieldSlot(f);
                                  m->fieldEdit[slot] = text;
                                  if (m->fieldInvalid[slot].get())
                                      m->fieldInvalid[slot] = false;
                              }))
                .monospacedDigit()
                .multilineTextAlignment(TextAlignment::Trailing)
                .frame({.width = 68})
                .onSubmit([m, f] { m->submitField(f); });

            if (s.unit[0] != '\0') {
                Text(s.unit)
                    .font(Font::Caption)
                    .foregroundStyle(ShapeStyle::Secondary)
                    .frame({.width = 36, .alignment = Alignment::Leading});
            }
        });
    }
};

struct ToolbarStatusView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const bool conn = m->connected.get();
        const bool busy = m->busy.get();
        const bool hasErr = !m->error.get().empty();
        const bool cal = m->calibrating.get();

        HStack({.spacing = 6}, [&] {
            Circle()
                .fill(conn ? Color::Green : hasErr ? Color::Red : Color::Yellow)
                .frame({.width = 8, .height = 8});
            if (busy) {
                Text("Syncing…").font(Font::Callout).foregroundStyle(ShapeStyle::Secondary);
            } else {
                Text(m->statusText.get()).font(Font::Callout).foregroundStyle(ShapeStyle::Secondary);
            }
            if (cal)
                Text("CAL").font(Font::Caption).foregroundStyle(Color::Orange).bold();
        });
    }
};

struct ToolbarActionsView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const bool conn = m->connected.get();
        const bool busy = m->busy.get();
        const bool idle = conn && !busy;

        Button("Copy", {.systemImage = "doc.on.doc"}, [m] { m->copySetup(); })
            .disabled(!conn)
            .help("Copy MG75V1 setup text to clipboard");
        Button("Paste", {.systemImage = "doc.on.clipboard"}, [m] { m->confirmingPaste = true; })
            .disabled(!idle)
            .help("Apply an MG75V1 setup from clipboard");
        Button("Refresh", {.systemImage = "arrow.clockwise"}, [m] { m->refresh("Refreshed from keyboard"); })
            .disabled(busy)
            .help("Read all settings from the keyboard");
    }
};

struct StatusBannerView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const auto err = m->error.get();
        const auto note = m->note.get();
        if (!err.empty()) {
            Text(err).font(Font::Callout).foregroundStyle(Color::Red);
        } else if (!note.empty()) {
            Text(note)
                .font(Font::Callout)
                .foregroundStyle(m->noteError.get() ? ShapeStyle(Color::Red) : ShapeStyle::Secondary);
        }
    }
};

// App V1.1.11 per-key "RT below actuation only" switch (cmd 0x23 sel 5 + 2000). It is a draft:
// the Actuation card's Apply button writes it, and only on App V1.1.11+ firmware.
struct RtBelowActRowView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const bool v1111 = m->fwV1111.get();
        const bool conn = m->connected.get();
        HStack({.spacing = 10}, [&] {
            rowLabel(m, "RT below actuation only", Doc::RtBelowAct,
                v1111 || !conn ? "No plain RT re-press above actuation" : "Needs App V1.1.11 firmware");
            Spacer();
            Toggle("RT below actuation only", m->rtBelowActOnly)
                .toggleStyle(ToggleStyle::Switch)
                .labelsHidden()
                .disabled(!v1111 || m->busy.get());
        });
    }
};

// ---------------------------------------------------------------------------
// Section 0: Actuation & Rapid Trigger

struct ActuationSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const int nSel = m->selectedCount.get();
        const bool busy = m->busy.get();
        const bool rtActive = m->actModeIdx.get() == 2;

        sectionCard(m, "Actuation & Rapid Trigger", "Per-key travel point, RT sensitivity, and deadzones",
            "slider.vertical.3", Color::Blue, rtActive, Doc::Actuation,
            [&] {
                HStack({.spacing = 8}, [&] {
                    Button("Reset", {.systemImage = "arrow.counterclockwise"},
                        [m] { m->resetSelectedPerformance(); })
                        .disabled(busy || nSel == 0)
                        .help("Reset actuation, Rapid Trigger, deadzones, and Intent Trigger on selected keys (keeps key mappings)");
                    Button(std::format("Apply ({})", nSel), [m] { m->applyActuation(); })
                        .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                        .tint(Color::Blue)
                        .disabled(busy || nSel == 0);
                });
            },
            [&] {
                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "Key mode", Doc::RapidTrigger, "Global, Fixed, or Rapid Trigger");
                    Spacer();
                    Picker("Mode", m->actModeIdx, [] {
                        Text("Global").tag(0);
                        Text("Fixed").tag(1);
                        Text("Rapid Trigger").tag(2);
                    })
                        .pickerStyle(PickerStyle::Segmented)
                        .labelsHidden()
                        .fixedSize();
                });

                View<NumberRowView>({m, NumField::ActDepth, "Actuation", "0.10–3.40 mm · normal depth",
                    Doc::Actuation});
                View<NumberRowView>({m, NumField::RtPress, "RT Press", "0.01–2.00 mm · press reset",
                    Doc::RapidTrigger});
                View<NumberRowView>({m, NumField::RtRelease, "RT Release", "0.01–2.00 mm · release reset",
                    Doc::RapidTrigger});
                View<RtBelowActRowView>({m});
                View<NumberRowView>({m, NumField::TopDz, "Top deadzone", "0.00–1.00 mm · rest margin",
                    Doc::Deadzones});
                View<NumberRowView>({m, NumField::BotDz, "Bottom deadzone", "0.00–1.00 mm · bottom margin",
                    Doc::Deadzones});
            });
    }
};

// ---------------------------------------------------------------------------
// Section 1: Velocity Intent Trigger (App V1.1.6)

struct IntentSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const int nSel = m->selectedCount.get();
        const bool busy = m->busy.get();
        const bool enabled = m->intentEnabled.get();
        const bool rtFastOn = m->intentRtFastOn.get();

        sectionCard(m, "Velocity Intent Trigger", "App V1.1.6 · Fast-press early trigger, slow fallback", "bolt.fill",
            Color::Orange, enabled, Doc::IntentTrigger,
            [&] {
                HStack({.spacing = 10}, [&] {
                    Toggle("Enable Intent", m->intentEnabled).toggleStyle(ToggleStyle::Switch).labelsHidden();
                    Button(std::format("Apply ({})", nSel), [m] { m->applyIntent(); })
                        .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                        .tint(Color::Orange)
                        .disabled(busy || nSel == 0);
                });
            },
            [&] {
                View<NumberRowView>({m, NumField::IntentDMin, "Fast trigger depth", "0.05–2.00 mm (d_min)",
                    Doc::IntentTrigger});
                View<NumberRowView>({m, NumField::IntentVThresh, "Velocity gate", "Rest ~5, fast 150+ mm/s",
                    Doc::IntentTrigger});

                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "Fast RT re-press", Doc::IntentRtFast, "Optional shallower RT when fast");
                    Spacer();
                    Toggle("Fast RT re-press", m->intentRtFastOn).toggleStyle(ToggleStyle::Switch).labelsHidden();
                });

                if (rtFastOn) {
                    View<NumberRowView>({m, NumField::IntentRtFast, "RT fast depth", "0.02–0.99 mm · fast re-press",
                        Doc::IntentRtFast});
                }
            });
    }
};

// ---------------------------------------------------------------------------
// Section 2: SOCD

// One key of the pair: click it, then click the key on the keyboard.
void socdKeyButton(Mg75Model* m, int side) {
    const bool waiting = m->socdPick.get() == side;
    const int idx = std::clamp<int>(side == 0 ? m->socdKeyAIdx.get() : m->socdKeyBIdx.get(), 0, int(mg75::keyCount) - 1);
    Text(waiting ? "Pick…" : mg75::keymap[idx].name)
        .lineLimit(1)
        .frame({.width = 96, .height = 28})
        .background(waiting ? Color::Purple.withOpacity(0.30) : Color(0.14, 0.15, 0.18), RoundedRectangle{7})
        .overlay([waiting] {
            RoundedRectangle{7}.strokeBorder(waiting ? Color::Purple : Color(1, 1, 1, 0.14), waiting ? 1.75f : 1.0f);
        })
        .contentShape(RoundedRectangle{7})
        .help(waiting ? "Click again to cancel" : "Click, then click the key on the keyboard")
        .onClick([m, side] { m->toggleSocdPick(side); });
}

struct SocdSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const bool busy = m->busy.get();
        const int nSel = m->selectedCount.get();
        const int mode = m->socdMode.get();
        const int pick = m->socdPick.get();
        const auto pairs = m->socdPairs.get();

        sectionCard(m, "SOCD", "Which key wins while two opposing keys are held",
            "arrow.left.arrow.right", Color::Purple, !pairs.empty(), Doc::SocdDepthOverlap,
            [&] {
                HStack({.spacing = 8}, [&] {
                    Button("Clear Selected", [m] { m->clearSelectedSocd(); }).disabled(busy || nSel == 0);
                    Button("Apply Pair", [m] { m->applySocd(); })
                        .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                        .tint(Color::Purple)
                        .disabled(busy);
                });
            },
            [&] {
                if (!pairs.empty()) {
                    HStack({.spacing = 6}, [&] {
                        Text("Active pairs:").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                        for (std::size_t idx = 0; idx < pairs.size(); ++idx) {
                            const auto& sp = pairs[idx];
                            Button(std::format("{} <-> {} (mode {})", mg75::keyNameByHid(sp.keyA),
                                       mg75::keyNameByHid(sp.keyB), sp.mode),
                                [m, idx] { m->loadSocdPair(idx); });
                        }
                        Spacer();
                    });
                }

                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "Key pair", Doc::SocdDepthOverlap, pick >= 0 ? "Now click a key on the keyboard" : "Click one, then a keyboard key");
                    socdKeyButton(m, 0);
                    Text("↔").foregroundStyle(ShapeStyle::Secondary);
                    socdKeyButton(m, 1);
                    Spacer();
                });

                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "SOCD mode", Doc::SocdDepthOverlap, "Custom V1.1.5+ or stock");
                    Spacer();
                    Picker("SOCD mode", m->socdMode, [m] {
                        const auto priority = [](int idx) {
                            return std::format("{} Priority", mg75::keymap[std::clamp(idx, 0, int(mg75::keyCount) - 1)].name);
                        };
                        Text("Depth + Overlap (V1.1.5+)").tag(4);
                        Text("Last Input (LIP)").tag(0);
                        Text(priority(m->socdKeyBIdx.get())).tag(1);
                        Text(priority(m->socdKeyAIdx.get())).tag(2);
                        Text("Neutral Cancel").tag(3);
                        Text("Deepest Key (stock)").tag(5);
                    })
                        .pickerStyle(PickerStyle::Menu)
                        .labelsHidden()
                        .fixedSize();
                });

                if (mode == 4) {
                    View<NumberRowView>({m, NumField::SocdOvMin, "Overlap min", "0.125 ms ticks · lower bound",
                        Doc::SocdDepthOverlap});
                    View<NumberRowView>({m, NumField::SocdOvMax, "Overlap max", "> min randomizes every flip",
                        Doc::SocdDepthOverlap});

                    HStack({.spacing = 10}, [&] {
                        rowLabel(m, "Distribution", Doc::SocdDepthOverlap, "Random overlap shape");
                        Spacer();
                        Picker("Distribution", m->socdDist, [] {
                            Text("Triangular (Bell)").tag(0);
                            Text("Uniform").tag(1);
                        })
                            .pickerStyle(PickerStyle::Segmented)
                            .labelsHidden()
                            .fixedSize();
                    });

                    View<NumberRowView>({m, NumField::SocdHyst, "Depth hysteresis", "10–630 um · anti-chatter",
                        Doc::SocdDepthOverlap});

                    HStack({.spacing = 10}, [&] {
                        rowLabel(m, "Dual bottom-out", Doc::SocdBottomMode, "Within 0.10 mm of switch bottom");
                        Spacer();
                        Picker("Bottom mode", m->socdBottomMode, [] {
                            Text("Last-to-Bottom").tag(0);
                            Text("Both Cancel").tag(1);
                        })
                            .pickerStyle(PickerStyle::Segmented)
                            .labelsHidden()
                            .fixedSize();
                    });
                }
            });
    }
};

// ---------------------------------------------------------------------------
// Press graph

struct PressGraphSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const auto keys = m->pressGraphKeys();
        const bool pair = keys[1] >= 0;
        const std::string sub = keys[0] < 0 ? std::string{}
            : pair ? std::format("{} and {} (SOCD pair)", mg75::keymap[keys[0]].name, mg75::keymap[keys[1]].name)
                   : std::format("Key {}", mg75::keymap[keys[0]].name);
        sectionCard(m, "Press Graph", sub.c_str(), "waveform", Color::Green, true, Doc::PressGraph,
            [&] {
                HStack({.spacing = 12}, [&] {
                    View<PressSwitchView>({m});
                    Picker("Time", m->traceWindowIdx, [] {
                        Text("0.5 s").tag(0);
                        Text("1 s").tag(1);
                        Text("2 s").tag(2);
                        Text("4 s").tag(3);
                    })
                        .pickerStyle(PickerStyle::Segmented)
                        .labelsHidden()
                        .fixedSize();
                });
            },
            [&] {
                View<PressGraphView>({m});
                pressGraphLegend(pair, keys);
            });
    }
};

// ---------------------------------------------------------------------------
// Section 3: Hall Key Calibration

struct CalibrateSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const bool isCal = m->calibrating.get();
        const bool busy = m->busy.get();
        const bool conn = m->connected.get();
        const int calN = m->calibratedCount.get();
        const std::size_t idx = m->primaryKey.get();
        const int rest = int(m->keyRestCal[idx].get());
        const int minC = int(m->keyMinCal[idx].get());
        const bool ok = m->keyCalibrated[idx].get();

        const std::string sub =
            std::format("{}/{} keys calibrated (span > {} counts)", calN, mg75::keyCount, mg75::calGoodSpan);

        sectionCard(m, "Hall Key Calibration", sub.c_str(), "scope", Color::Green,
            isCal || calN == int(mg75::keyCount), Doc::Calibration,
            [&] {
                Button(isCal ? "Save & Exit" : "Start Calibration", [m, isCal] { m->setCalMode(!isCal); })
                    .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                    .tint(isCal ? Color::Orange : Color::Green)
                    .disabled(!conn || busy);
            },
            [&] {
                Text(std::format("Selected key {}: rest_cal = {}, min_cal = {}, span = {} counts ({})",
                         mg75::keymap[idx].name, rest, minC, rest - minC,
                         ok ? "Calibrated" : "Needs calibration"))
                    .monospacedDigit();
                Text("Click Start Calibration (cmd 0x00 sub 0x0C), press every key firmly to bottom-out until it turns "
                     "green on the keyboard and diagram, then click Save & Exit (sub 0x0D).")
                    .font(Font::Callout)
                    .foregroundStyle(ShapeStyle::Secondary);
            });
    }
};

// ---------------------------------------------------------------------------
// Section 4: Device & Performance

struct DeviceSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const bool conn = m->connected.get();
        const bool busy = m->busy.get();
        const bool v119 = m->fwV119.get();

        sectionCard(m, "Device & Performance", "USB 2.0 High-Speed polling rate, onboard profiles, and flags",
            "gearshape.fill", Color::Blue, conn, Doc::PollingRate,
            [&] {
                Text(m->firmwareVersion.get())
                    .font(Font::Callout)
                    .monospacedDigit()
                    .foregroundStyle(ShapeStyle::Secondary);
            },
            [&] {
                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "Polling rate", Doc::PollingRate, "USB 2.0 HS report cadence");
                    Spacer();
                    Picker("Polling rate",
                        Binding<int>([m] { return m->pollingRateIdx.get(); },
                            [m](int idx) {
                                m->runDeviceTask(std::format("Polling rate set to {} Hz", mg75::pollingRatesHz[idx]),
                                    [idx] { return mg75::writePollingRate(idx); });
                            }),
                        [] {
                            for (int i = 0; i < int(mg75::pollingRatesHz.size()); ++i)
                                Text(std::format("{} Hz", mg75::pollingRatesHz[i])).tag(i);
                        })
                        .pickerStyle(PickerStyle::Menu)
                        .labelsHidden()
                        .fixedSize();
                });

                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "Onboard profile", Doc::Profiles, "The settings here belong to this slot");
                    Spacer();
                    Text(m->slotTitle(m->profileIndex.get())).foregroundStyle(ShapeStyle::Secondary);
                    Button("Profiles…", [m] { m->setTab(SectionProfiles); });
                });

                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "Super-Responsive Mode", Doc::Lighting,
                        "App V1.1.7+ fast ADC/RT + static RGB");
                    Spacer();
                    Toggle("Super-Responsive",
                        Binding<bool>([m] { return m->superResponsive.get(); },
                            [m](bool on) { m->applyPerformanceFlags(on, m->rawAdc.get()); }))
                        .toggleStyle(ToggleStyle::Switch)
                        .labelsHidden()
                        .disabled(busy || !conn);
                });

                HStack({.spacing = 10}, [&] {
                    rowLabel(m, "1-Frame Raw ADC", Doc::RawAdc,
                        v119 ? "Skips the 4-frame average: ~0.14–0.27 ms faster, ~2× resting noise"
                             : "Needs App V1.1.9 firmware");
                    Spacer();
                    Toggle("Raw ADC",
                        Binding<bool>([m] { return m->rawAdc.get(); },
                            [m](bool on) { m->applyPerformanceFlags(m->superResponsive.get(), on); }))
                        .toggleStyle(ToggleStyle::Switch)
                        .labelsHidden()
                        .disabled(busy || !conn || !v119);
                });
            });
    }
};

// ---------------------------------------------------------------------------
// Performance tab. The board is full size in every layout; what changes with the width is where the cards go.

struct PerformanceLayout {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    enum Layout {
        Stacked,    // everything in one column
        CardsBelow, // board alone on top, cards in two columns under it
        Grid,       // 2x2 with the board at the top left
    };
    State<int> layout = int(Stacked);

    static constexpr int gap = 14, boardWidth = 826, minCard = 540;

    void body() {
        Mg75Model* m = props.model;
        const int mode = m->connected.get() ? layout.get() : int(Stacked);
        const auto column = [](const auto& content) {
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = gap}, [&] { content(); })
                .frame({.minWidth = 0, .maxWidth = infinity, .alignment = Alignment::TopLeading});
        };

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = gap}, [&] {
            if (mode == Grid) {
                HStack({.alignment = VerticalAlignment::Top, .spacing = gap}, [&] {
                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = gap}, [&] {
                        View<KeyboardView>({.model = m});
                        View<IntentSection>({.model = m});
                        View<PressGraphSection>({.model = m});
                    }).frame({.width = CGFloat(boardWidth)});
                    column([&] {
                        View<ActuationSection>({.model = m});
                        View<SocdSection>({.model = m});
                    });
                });
                return;
            }
            View<KeyboardView>({.model = m});
            if (!m->connected.get())
                return;
            if (mode == CardsBelow) {
                HStack({.alignment = VerticalAlignment::Top, .spacing = gap}, [&] {
                    column([&] {
                        View<ActuationSection>({.model = m});
                        View<IntentSection>({.model = m});
                    });
                    column([&] {
                        View<SocdSection>({.model = m});
                        View<PressGraphSection>({.model = m});
                    });
                });
                return;
            }
            View<ActuationSection>({.model = m});
            View<IntentSection>({.model = m});
            View<SocdSection>({.model = m});
            View<PressGraphSection>({.model = m});
        })
            .frame({.minWidth = 0, .maxWidth = infinity, .alignment = Alignment::TopLeading})
            .onGeometryChange(
                [](GeometryProxy proxy) {
                    const auto w = proxy.size.width;
                    return w >= boardWidth + gap + minCard  ? int(Grid)
                         : w >= minCard + gap + minCard ? int(CardsBelow)
                                                        : int(Stacked);
                },
                [this](int v) { layout = v; });
    }
};

// ---------------------------------------------------------------------------
// Active tab content (observes ONLY activeTab & connected)

struct ActiveSectionView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;
        const int tab = m->activeTab.get();
        const bool showBoard = tab == SectionActions || tab == SectionCalibrate;
        if (tab == SectionPerformance) {
            View<PerformanceLayout>({.model = m});
            return;
        }
        const bool conn = m->connected.get();

        if (showBoard)
            View<KeyboardView>({.model = m});

        if (tab == SectionLab) {
            View<LabSection>({.model = m});
            return;
        }
        if (tab == SectionProfiles) {
            View<ProfilesSection>({.model = m});
            return;
        }
        if (tab == SectionMacros) {
            View<MacrosSection>({.model = m});
            return;
        }

        if (!conn)
            return;

        if (tab == SectionLights) {
            View<LightsSection>({.model = m});
            return;
        }

        switch (tab) {
        case SectionActions:   View<ActionsSection>({.model = m}); break;
        case SectionCalibrate: View<CalibrateSection>({.model = m}); break;
        case SectionDevice:    View<DeviceSection>({.model = m}); break;
        default: break;
        }
    }
};

// ---------------------------------------------------------------------------
// Root window view (observes NOTHING volatile — never rebuilds on telemetry,
// key clicks, slider drags, window resize, or sidebar slide!)

struct Mg75RootView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        Mg75Model* m = props.model;

        NavigationSplitView(
            Binding<NavigationSplitViewVisibility>(m->columns),
            [m] { View<GuideSidebar>({.guide = m->guideLink()}).navigationSplitViewColumnWidth(240, 280, 380); },
            [m] {
                ScrollView([m] {
                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 14}, [m] {
                        View<StatusBannerView>({.model = m});
                        View<ActiveSectionView>({.model = m});
                    })
                        .padding(EdgeInsets{.top = 16, .leading = 20, .bottom = 24, .trailing = 20})
                        .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading});
                })
                    .frame({.minWidth = 640, .maxWidth = infinity, .maxHeight = infinity})
                    .confirmationDialog(
                        "Apply setup from clipboard?", Binding<bool>(m->confirmingPaste),
                        [m] {
                            Button("Apply", [m] { m->pasteSetup(); });
                            Button("Cancel", ButtonRole::Cancel, [] {});
                        },
                        [] {
                            Text("Writes the key actuation, Rapid Trigger, Intent Trigger, and SOCD entries "
                                 "from the MG75V1 clipboard text to the active slot. The slot is backed up in Profiles first.");
                        })
                    .confirmationDialog(
                        "Delete this profile?", Binding<bool>(m->confirmingDelete),
                        [m] {
                            Button("Delete", ButtonRole::Destructive, [m] { m->deleteAsked(); });
                            Button("Cancel", ButtonRole::Cancel, [] {});
                        },
                        [m] { Text(m->deleteName.get()); })
                    .confirmationDialog(
                        "Delete this light?", Binding<bool>(m->confirmingDeleteLook),
                        [m] {
                            Button("Delete", ButtonRole::Destructive, [m] { m->deleteLookAsked(); });
                            Button("Cancel", ButtonRole::Cancel, [] {});
                        },
                        [m] { Text(m->deleteLookName.get()); })
                    .confirmationDialog(
                        "Replace the key colours on this slot?", Binding<bool>(m->confirmingKeyLook),
                        [m] {
                            Button("Replace", [m] { m->applyAskedLook(); });
                            Button("Cancel", ButtonRole::Cancel, [] {});
                        },
                        [] {
                            Text("The app did not paint the colours there now and can't read them, so they can't be "
                                 "backed up or restored.");
                        })
                    .sheet(Binding<bool>(m->showingApplyPreview), [m] { View<ApplyPreviewSheet>({.model = m}); })
                    .fileImporter(Binding<bool>(m->importingProfile), {UTType::Item}, [m](const Result<URL>& result) {
                        if (const auto* url = result.success())
                            m->importProfile(url->path());
                    });
            })
            .toolbar({.removing = ToolbarDefaultItemKind::Title})
            .toolbar([m] {
                ToolbarItem(ToolbarItemPlacement::Navigation, [m] { View<ToolbarStatusView>({.model = m}); });
                ToolbarItem(ToolbarItemPlacement::Principal, [m] {
                    Picker("Section",
                        Binding<int>([m] { return m->activeTab.get(); }, [m](int tab) { m->setTab(tab); }),
                        [] {
                            Text("Performance").tag(int(SectionPerformance));
                            Text("Actions").tag(int(SectionActions));
                            Text("Macros").tag(int(SectionMacros));
                            Text("Lights").tag(int(SectionLights));
                            Text("Profiles").tag(int(SectionProfiles));
                            Text("Calibrate").tag(int(SectionCalibrate));
                            Text("Device").tag(int(SectionDevice));
                            Text("Lab").tag(int(SectionLab));
                        })
                        .pickerStyle(PickerStyle::Segmented)
                        .labelsHidden()
                        .fixedSize();
                });
                ToolbarItemGroup(ToolbarItemPlacement::PrimaryAction, [m] { View<ToolbarActionsView>({.model = m}); });
            })
            .frame({.minWidth = 960, .minHeight = 640})
            .onAppear([m] {
                m->refresh();
                m->startLive();
            });
    }
};

std::unique_ptr<Mg75Model> gModel;

struct Mg75App : App<Mg75App> {
    void body() {
        WindowGroup("IROK MG75 PRO", [] { View<Mg75RootView>({.model = gModel.get()}); })
            .windowStyle(WindowStyle::TitleBar)
            .defaultSize(1440, 1000);
    }
};

} // namespace

namespace {

constexpr wchar_t kWindowTitle[] = L"IROK MG75 PRO";

// Every vendor reply reaches every open HID handle, so two running copies read each other's
// replies (phantom keys, one key's depth drawn on another). Only one copy may run: a second
// launch brings the running window forward and exits.
bool otherInstanceRunning(HANDLE& mutex) {
    mutex = CreateMutexW(nullptr, TRUE, L"Local\\mg75-pro.single-instance");
    return mutex && GetLastError() == ERROR_ALREADY_EXISTS;
}

bool windowBelongsToMg75(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        return false;
    wchar_t path[MAX_PATH]{};
    DWORD len = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(proc, 0, path, &len) != 0;
    CloseHandle(proc);
    if (!ok)
        return false;
    const std::wstring_view p(path, len);
    const auto slash = p.find_last_of(L"\\/");
    const std::wstring_view name = slash == std::wstring_view::npos ? p : p.substr(slash + 1);
    return CompareStringOrdinal(name.data(), int(name.size()), L"mg75-pro.exe", -1, TRUE) == CSTR_EQUAL;
}

void focusRunningInstance() {
    // The first copy may still be starting and have no window yet.
    for (int tries = 0; tries < 20; ++tries) {
        for (HWND hwnd = FindWindowW(nullptr, kWindowTitle); hwnd;
             hwnd = FindWindowExW(nullptr, hwnd, nullptr, kWindowTitle)) {
            if (!windowBelongsToMg75(hwnd))
                continue;
            if (IsIconic(hwnd))
                ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
            return;
        }
        Sleep(100);
    }
}

} // namespace

int main(int argc, char** argv) {
    HANDLE instanceMutex = nullptr;
    if (otherInstanceRunning(instanceMutex)) {
        focusRunningInstance();
        return 0;
    }
    gModel = std::make_unique<Mg75Model>();
    if (argc >= 3 && std::string_view(argv[1]) == "--tab") {
        const std::string_view t(argv[2]);
        if (t == "performance" || t == "actuation" || t == "intent" || t == "socd") gModel->setTab(SectionPerformance);
        else if (t == "press-demo") gModel->showDemoTrace(); // made-up presses, to look at the graph
        else if (t == "actions") gModel->setTab(SectionActions);
        else if (t == "actions-fn") {
            gModel->setTab(SectionActions);
            gModel->actionLayer = 1;
            gModel->actionGroup = int(mg75::ActionGroup::DeviceFn);
        }
        else if (t == "actions-media") {
            gModel->setTab(SectionActions);
            gModel->actionLayer = 1;
            gModel->actionGroup = int(mg75::ActionGroup::Multimedia);
        }
        else if (t == "actions-macro") {
            gModel->setTab(SectionActions);
            gModel->actionLayer = 1;
            gModel->actionGroup = int(mg75::ActionGroup::Macro);
        }
        else if (t == "macros") gModel->setTab(SectionMacros);
        else if (t == "lights") gModel->setTab(SectionLights);
        else if (t == "profiles") gModel->setTab(SectionProfiles);
        else if (t == "calibrate") gModel->setTab(SectionCalibrate);
        else if (t == "device") gModel->setTab(SectionDevice);
        else if (t == "lab") gModel->setTab(SectionLab);
    }
    const int code = Mg75App::main();
    gModel.reset();
    if (instanceMutex)
        CloseHandle(instanceMutex);
    return code;
}
