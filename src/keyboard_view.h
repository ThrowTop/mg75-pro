#pragma once

#include "app_model.h"
#include "aui.h"
#include "guide_view.h"
#include "keymap.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace mg75::ui {

inline aui::Color rgbColor(std::uint32_t rgb) {
    return aui::Color(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f);
}

// One retained keycap view. Observes ONLY its own index's tracked properties, so
// pressing or releasing a key invalidates solely that single keycap (1 of 81)
// and paints with hardware-accelerated GPU SDF RoundedRectangles at full vsync.
struct KeyCapView {
    struct Props {
        Mg75Model* model = nullptr;
        std::size_t index = 0;
        aui::CGFloat w = 45.0f;
        aui::CGFloat h = 45.0f;
        aui::CGFloat rad = 5.5f;
        aui::CGFloat dotD = 5.0f;
        bool showNumbers = true;

        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const std::size_t i = props.index;
        const auto& k = keymap[i];

        if (m->activeTab.get() == SectionLights) {
            paintedKey();
            return;
        }

        const bool isSel = m->keySelected[i].get();
        const std::uint16_t depth = m->liveDepth[i].get();
        const bool pressed = m->livePressed[i].get();
        const SocdLiveState socd = m->liveSocdState[i].get();
        const bool socdPurple = socd != SocdLiveState::None;
        const bool showCal = m->showCalibration.get();
        const bool isCal = m->keyCalibrated[i].get();
        const bool showActions = m->showActionMap.get();
        const int layer = showActions ? m->actionLayer.get() : 0;
        const KeyConfig kc = m->keyConfig[i].get();

        const std::uint16_t mappedCode = layer == 1 ? kc.mapFn : kc.mapStd;
        const std::uint16_t defaultCode = defaultKeycodeForLayer(k.hid, layer);
        const bool isDisabled = showActions && k.configurable && mappedCode == 0x0000u;
        const bool isFnPass = showActions && k.configurable && layer == 1 && mappedCode == 0x0001u;
        const bool hasFnBinding = showActions && k.configurable && layer == 1 && mappedCode >= 0x0004u;
        const bool hasCustomMap = showActions && k.configurable && !isDisabled && !isFnPass && mappedCode != defaultCode;

        Color fill = k.configurable ? Color(0.16, 0.17, 0.20) : Color(0.12, 0.13, 0.15);
        if (socd == SocdLiveState::OverlapTail)
            fill = Color::Purple.withOpacity(0.30);
        else if (showCal)
            fill = isCal ? Color::Green.withOpacity(0.28) : Color::Red.withOpacity(0.28);
        else if (isSel)
            fill = Color::Accent.withOpacity(0.24);
        else if (isDisabled)
            fill = Color::Red.withOpacity(0.14);
        else if (hasCustomMap)
            fill = Color::Cyan.withOpacity(0.20);
        else if (hasFnBinding)
            fill = Color::Blue.withOpacity(0.14);
        else if (showActions && layer == 1 && k.configurable)
            fill = Color(0.11, 0.12, 0.15);

        const int pick = m->socdPick.get();
        const bool inPair = pick >= 0 && (m->socdKeyAIdx.get() == int(i) || m->socdKeyBIdx.get() == int(i));

        const Color border = (socdPurple || inPair) ? Color::Purple
                           : pressed      ? Color::Green
                           : isSel        ? Color::Accent
                           : showCal      ? (isCal ? Color::Green : Color::Red)
                           : isDisabled   ? Color::Red.withOpacity(0.45)
                           : hasCustomMap ? Color::Cyan.withOpacity(0.75)
                           : hasFnBinding ? Color::Blue.withOpacity(0.45)
                                          : Color(1, 1, 1, 0.12);
        const CGFloat borderW = (socdPurple || inPair || pressed || isSel) ? 2.0f : 1.0f;

        const bool hasRt = k.configurable && kc.actMode() == ActMode::RapidTrigger;
        const bool hasIntent = k.configurable && kc.intentEnabled();
        const bool hasMacro = k.configurable && kc.keyType() == 6;
        const bool hasSocd = k.configurable && kc.keyType() == 8;
        const bool hasRs = k.configurable && kc.keyType() == 9;
        const bool hasDots = hasRt || hasIntent || hasMacro || hasSocd || hasRs;

        ZStack([&] {
            RoundedRectangle{props.rad}.fill(fill);

            if (depth > 0) {
                const CGFloat frac = std::clamp<CGFloat>(depth / 3500.0f, 0.0f, 1.0f);
                const CGFloat fh = std::max<CGFloat>(2.0f, props.h * frac);
                const Color barColor = socdPurple ? Color::Purple.withOpacity(0.50)
                                     : pressed    ? Color::Green.withOpacity(0.45)
                                                  : Color::Cyan.withOpacity(0.35);
                ZStack({.alignment = Alignment::Bottom}, [&] {
                    Rectangle().fill(barColor).frame({.width = props.w, .height = fh});
                })
                    .frame({.width = props.w, .height = props.h})
                    .clipShape(RoundedRectangle{props.rad});
            }

            if (showActions && k.configurable) {
                const bool showMapped = (layer == 1 && mappedCode != 0x0001u) || (layer == 0 && mappedCode != k.hid);

                // Top-leading: tiny physical keycap legend when bound/remapped or explicitly disabled
                if (props.showNumbers && showMapped) {
                    Text(k.label)
                        .font(Font::system(8.0, Font::Weight::Medium))
                        .lineLimit(1)
                        .foregroundStyle(Color::White.withOpacity(0.44))
                        .padding(EdgeInsets{.top = 3.0, .leading = 3.5})
                        .frame({.width = props.w, .height = props.h, .alignment = Alignment::TopLeading});
                }

                // Center: dim physical legend for transparent FN pass-through; SF Symbol + short label for active/Off
                const char* sym = showMapped ? formatKeycodeSymbol(mappedCode) : nullptr;
                const std::string legend = showMapped ? formatKeycodeShort(mappedCode) : std::string(k.label);
                const Color textColor = (isSel || pressed || socdPurple) ? Color::White
                                      : isDisabled                       ? Color::Red.withOpacity(0.90)
                                      : hasCustomMap                     ? Color::Cyan
                                      : hasFnBinding                     ? Color::White.withOpacity(0.95)
                                      : (layer == 1)                     ? Color::White.withOpacity(0.32)
                                                                         : Color::White.withOpacity(0.90);
                if (sym && props.showNumbers) {
                    VStack({.alignment = HorizontalAlignment::Center, .spacing = 1}, [&] {
                        Image({.systemName = sym})
                            .font(Font::system(12.5, Font::Weight::Medium))
                            .foregroundStyle(textColor);
                        Text(legend)
                            .font(Font::system(7.5, Font::Weight::Medium))
                            .lineLimit(1)
                            .foregroundStyle(textColor.withOpacity(0.85));
                    }).padding(EdgeInsets{.top = 6.0});
                } else {
                    Text(legend)
                        .font(props.showNumbers ? Font::system(showMapped && legend.size() > 4 ? 9.5 : 11.0, Font::Weight::Medium)
                                                : Font::Caption)
                        .lineLimit(1)
                        .foregroundStyle(textColor);
                }
            } else {
                // Top-leading: tiny actuation point (hid.irok.cc style)
                if (props.showNumbers && k.configurable) {
                    Text(std::format("{:.2f}", kc.actUm / 1000.0))
                        .font(Font::system(8.0, Font::Weight::Medium))
                        .monospacedDigit()
                        .foregroundStyle(Color(0.42, 0.88, 0.74, 0.85))
                        .padding(EdgeInsets{.top = 3.0, .leading = 3.5})
                        .frame({.width = props.w, .height = props.h, .alignment = Alignment::TopLeading});
                }

                // Top-trailing: compact feature dots (independent of leading text, never overflows key bounds)
                if (hasDots) {
                    HStack({.spacing = 1.5}, [&] {
                        if (hasRt)
                            Circle().fill(Color::Blue).frame({.width = props.dotD, .height = props.dotD});
                        if (hasIntent)
                            Circle().fill(Color::Orange).frame({.width = props.dotD, .height = props.dotD});
                        if (hasMacro)
                            Circle().fill(Color::Yellow).frame({.width = props.dotD, .height = props.dotD});
                        if (hasSocd)
                            Circle().fill(Color::Purple).frame({.width = props.dotD, .height = props.dotD});
                        else if (hasRs)
                            Circle().fill(Color::Teal).frame({.width = props.dotD, .height = props.dotD});
                    })
                        .padding(EdgeInsets{.top = 4.5, .trailing = 4.0})
                        .frame({.width = props.w, .height = props.h, .alignment = Alignment::TopTrailing});
                }

                // Center key legend
                Text(k.label)
                    .font(props.showNumbers ? Font::system(11.0, Font::Weight::Medium) : Font::Caption)
                    .lineLimit(1)
                    .foregroundStyle((isSel || pressed || socdPurple)
                            ? ShapeStyle(Color::White)
                            : ShapeStyle(Color::White.withOpacity(k.configurable ? 0.90 : 0.42)));

                // Bottom row: tiny RT press depth (blue) or Intent d_min (orange)
                if (props.showNumbers && k.configurable && (hasRt || hasIntent)) {
                    VStack({.alignment = HorizontalAlignment::Center, .spacing = 0}, [&] {
                        Spacer();
                        if (hasRt) {
                            Text(std::format("{:.2f}", kc.rtPressUm / 1000.0))
                                .font(Font::system(8.0, Font::Weight::Medium))
                                .monospacedDigit()
                                .foregroundStyle(Color(0.44, 0.74, 1.0, 0.92));
                        } else {
                            Text(std::format("{:.2f}", kc.intentDMinUm() / 1000.0))
                                .font(Font::system(8.0, Font::Weight::Medium))
                                .monospacedDigit()
                                .foregroundStyle(Color::Orange.withOpacity(0.92));
                        }
                    })
                        .padding(EdgeInsets{.bottom = 2.0})
                        .frame({.width = props.w, .height = props.h, .alignment = Alignment::Bottom});
                }
            }

            RoundedRectangle{props.rad}.strokeBorder(border, borderW);
        })
            .frame({.width = props.w, .height = props.h});
    }

    // Lights tab: the key in its own colour, dimmed while the app does not know it.
    void paintedKey() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto rgb = m->keyColor[props.index].get();
        const Color c = rgbColor(rgb);
        const bool lit = rgb != 0;
        // Dark text on light keys, by perceived brightness.
        const bool light = 0.299f * c.red + 0.587f * c.green + 0.114f * c.blue > 0.6f;
        ZStack([&] {
            RoundedRectangle{props.rad}.fill(lit ? c : Color(0.14, 0.15, 0.18));
            Text(keymap[props.index].label)
                .font(props.showNumbers ? Font::system(11.0, Font::Weight::Medium) : Font::Caption)
                .lineLimit(1)
                .foregroundStyle(light ? Color::Black : Color::White.withOpacity(lit ? 0.95 : 0.45));
            RoundedRectangle{props.rad}.strokeBorder(Color(1, 1, 1, 0.12), 1.0f);
        })
            .frame({.width = props.w, .height = props.h});
    }
};

// Retained header bar: observes ONLY selectionText, socdPick & liveRunning.
struct KeyboardHeaderView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const bool live = m->liveRunning.get();
        if (m->activeTab.get() == SectionLights) {
            paintHeader();
            return;
        }
        const int pick = m->socdPick.get();
        const bool single = m->activeTab.get() == SectionActions; // Actions maps one key at a time
        HStack({.spacing = 8}, [&] {
            Image({.systemName = "keyboard"}).font(Font::Title3).foregroundStyle(Color::Accent);
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                Text("Keyboard").font(Font::Headline);
                Text(pick >= 0 ? std::format("Click the key to pair with {}",
                                     keymap[std::clamp<int>((pick == 0 ? m->socdKeyBIdx : m->socdKeyAIdx).get(), 0,
                                                int(keyCount) - 1)].name)
                     : single ? std::format("{} · Click a key to map it", m->selectionText.get())
                            : std::format("{} · Click or drag to select",
                                  m->selectionText.get()))
                    .font(Font::Caption)
                    .lineLimit(1)
                    .foregroundStyle(pick >= 0 ? ShapeStyle(Color::Purple) : ShapeStyle::Secondary);
            });
            infoButton(m->guideLink(), Doc::KeyboardLive);
            Spacer();
            if (!single) {
                Button("A + D", [m] { m->applyPreset(SelectionPreset::AD); });
                Button("WASD", [m] { m->applyPreset(SelectionPreset::WASD); });
                Button("All", [m] { m->applyPreset(SelectionPreset::All); });
                Button("Clear", [m] { m->applyPreset(SelectionPreset::Clear); });
            }
            Button(live ? "Stop Live" : "Start Live", {.systemImage = live ? "stop.fill" : "play.fill"},
                [m] { m->toggleLive(); });
        });
    }

    void paintHeader() {
        using namespace aui;
        Mg75Model* m = props.model;
        const bool ready = m->lightsReady();
        const bool known = m->keyColorsKnown.get();
        HStack({.spacing = 8}, [&] {
            Image({.systemName = "paintpalette.fill"}).font(Font::Title3).foregroundStyle(Color::Accent);
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                Text("Key Colours").font(Font::Headline);
                Text(known ? "Click or drag to paint with the brush colour; saved when you let go"
                           : "The colours now on this slot can't be read. Your first stroke replaces all of them.")
                    .font(Font::Caption)
                    .foregroundStyle(known ? ShapeStyle::Secondary : ShapeStyle(Color::Orange));
            });
            infoButton(m->guideLink(), Doc::Lighting);
            Spacer();
            Button("Paint WASD", [m] {
                const auto wasd = makeMask({0x1A, 0x04, 0x16, 0x07});
                m->fillKeys(&wasd, m->brushColor.get());
            }).disabled(!ready);
            Button("Fill All", [m] { m->fillKeys(nullptr, m->brushColor.get()); }).disabled(!ready);
            Button("All Off", [m] { m->fillKeys(nullptr, 0); }).disabled(!ready);
        });
    }
};

// Retained live travel readout for the primary selected key.
// Observes ONLY primaryKey and that single key's live depth / pressed / socd / config / cal.
struct LiveReadoutView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const std::size_t idx = m->primaryKey.get();
        const auto& fk = keymap[idx];
        const std::uint16_t liveUm = m->liveDepth[idx].get();
        const bool liveDown = m->livePressed[idx].get();
        const SocdLiveState socd = m->liveSocdState[idx].get();
        const bool socdPurple = socd != SocdLiveState::None;
        const KeyConfig fkc = m->keyConfig[idx].get();
        const int rest = int(m->keyRestCal[idx].get());
        const int minC = int(m->keyMinCal[idx].get());
        const int span = rest - minC;
        const bool calOk = m->keyCalibrated[idx].get();

        const char* stateLabel = socd == SocdLiveState::Suppressed  ? "SOCD OFF"
                               : socd == SocdLiveState::BothActive  ? "SOCD BOTH"
                               : socd == SocdLiveState::OverlapTail ? "OVERLAP"
                               : liveDown                           ? "ACTIVE"
                                                                    : "REST";
        const ShapeStyle stateStyle = socdPurple ? ShapeStyle(Color::Purple)
                                    : liveDown   ? ShapeStyle(Color::Green)
                                                 : ShapeStyle::Secondary;

        HStack({.spacing = 12}, [&] {
            Text(std::format("Key {}", fk.name))
                .font(Font::Headline)
                .lineLimit(1)
                .frame({.minWidth = 128, .alignment = Alignment::Leading});
            Canvas([liveUm, liveDown, socdPurple, fkc](GraphicsContext& ctx, CGSize sz) {
                ctx.fill(Path::rect({{0, 0}, sz}), ShapeStyle::Quaternary);
                const CGFloat frac = std::clamp<CGFloat>(liveUm / 3500.0f, 0.0f, 1.0f);
                if (frac > 0)
                    ctx.fill(Path::rect({{0, 0}, {sz.width * frac, sz.height}}),
                        socdPurple ? Color::Purple : (liveDown ? Color::Green : Color::Cyan));
                const CGFloat actX = sz.width * std::clamp<CGFloat>(fkc.actUm / 3500.0f, 0.0f, 1.0f);
                ctx.fill(Path::rect({{actX - 1.0f, 0}, {2.0f, sz.height}}), Color::White.withOpacity(0.85));
                if (fkc.intentEnabled()) {
                    const CGFloat inX = sz.width * std::clamp<CGFloat>(fkc.intentDMinUm() / 3500.0f, 0.0f, 1.0f);
                    ctx.fill(Path::rect({{inX - 1.0f, 0}, {2.0f, sz.height}}), Color::Orange);
                }
            })
                .clipShape(Capsule{})
                .frame({.minWidth = 140, .maxWidth = infinity, .minHeight = 9, .maxHeight = 9});
            Text(std::format("{:.2f} mm", liveUm / 1000.0))
                .font(Font::Callout)
                .monospacedDigit()
                .foregroundStyle(socdPurple ? ShapeStyle(Color::Purple)
                                 : liveDown ? ShapeStyle(Color::Green)
                                            : ShapeStyle::Primary)
                .frame({.width = 64, .alignment = Alignment::Trailing});
            Text(stateLabel)
                .font(Font::Caption)
                .foregroundStyle(stateStyle)
                .frame({.width = 68, .alignment = Alignment::Leading});
            Text(std::format("Span {} ({})", span, calOk ? "Cal OK" : "Uncal"))
                .font(Font::Caption)
                .monospacedDigit()
                .foregroundStyle(calOk ? ShapeStyle::Secondary : ShapeStyle(Color::Orange));
        });
    }
};

// Retained 75% keyboard container: NEVER re-runs when keys move, are selected,
// or settings change — only if crossing the single compact-width breakpoint.
struct KeyboardView {
    struct Props {
        Mg75Model* model = nullptr;
        bool painting = false; // Lights tab: key colours only
        bool operator==(const Props&) const = default;
    } props;

    aui::State<bool> compact = false;

    void body() {
        using namespace aui;
        constexpr CGFloat pad = 10.0f;
        const bool isCompact = compact.get();
        const CGFloat scale = isCompact ? 0.92f : 1.24f;
        const CGFloat plateW = std::floor(keyboardDesignW * scale + pad * 2);
        const CGFloat plateH = std::floor(keyboardDesignH * scale + pad * 2);
        const CGFloat rad = isCompact ? 4.5f : 5.5f;
        const CGFloat dotD = isCompact ? 3.5f : 3.5f;
        Mg75Model* m = props.model;
        m->setPlateLayout(pad, scale);

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 10}, [&] {
            View<KeyboardHeaderView>({.model = m});

            HStack([&] {
                Spacer();
                ZStack({.alignment = Alignment::TopLeading}, [&] {
                    RoundedRectangle{12}
                        .fill(Color(0.09, 0.10, 0.12))
                        .overlay([] { RoundedRectangle{12}.strokeBorder(ShapeStyle::Tertiary, 1.0f); })
                        .frame({.width = plateW, .height = plateH});

                    for (std::size_t i = 0; i < keyCount; ++i) {
                        const auto& k = keymap[i];
                        View<KeyCapView>({
                            .model = m,
                            .index = i,
                            .w = k.w * scale,
                            .h = k.h * scale,
                            .rad = rad,
                            .dotD = dotD,
                            .showNumbers = !isCompact,
                        })
                            .offset(pad + k.x * scale, pad + k.y * scale);
                    }
                })
                    .frame({.width = plateW, .height = plateH})
                    .contentShape(Rectangle{})
                    .gesture(DragGesture({.minimumDistance = 0, .coordinateSpace = CoordinateSpace::Local})
                                 .onChanged([m](const DragGesture::Value& v) {
                                     m->handlePlateDragChanged(v.startLocation.x, v.startLocation.y, v.location.x,
                                         v.location.y);
                                 })
                                 .onEnded([m] { m->handlePlateDragEnded(); })
                                 .onCancelled([m] { m->handlePlateDragEnded(); }));
                Spacer();
            });

            if (props.painting)
                return;

            View<LiveReadoutView>({.model = props.model});

            HStack({.spacing = 12}, [] {
                HStack({.spacing = 4}, [] {
                    Circle().fill(Color::Green).frame({.width = 7, .height = 7});
                    Text("Active").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                });
                HStack({.spacing = 4}, [] {
                    Circle().fill(Color::Purple).frame({.width = 7, .height = 7});
                    Text("SOCD Suppressed / Both").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                });
                HStack({.spacing = 4}, [] {
                    Circle().fill(Color::Blue).frame({.width = 7, .height = 7});
                    Text("RT").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                });
                HStack({.spacing = 4}, [] {
                    Circle().fill(Color::Orange).frame({.width = 7, .height = 7});
                    Text("Intent").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                });
                HStack({.spacing = 4}, [] {
                    Circle().fill(Color::Yellow).frame({.width = 7, .height = 7});
                    Text("Macro").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                });
                HStack({.spacing = 4}, [] {
                    Circle().fill(Color::Teal).frame({.width = 7, .height = 7});
                    Text("Deepest Key").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                });
                Spacer();
            });
        })
            .padding(14)
            .frame({.minWidth = 0, .maxWidth = infinity, .alignment = Alignment::TopLeading})
            .background(ShapeStyle::Quinary, RoundedRectangle{12})
            .onGeometryChange([](GeometryProxy proxy) { return proxy.size.width < 826.0f; },
                [this](bool c) { compact = c; });
    }
};

} // namespace mg75::ui
