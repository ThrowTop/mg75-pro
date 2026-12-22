#pragma once

#include "app_model.h"
#include "aui.h"
#include "guide_view.h"
#include "keyboard_view.h"
#include "profiles_view.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

namespace mg75::ui {

namespace {

inline constexpr float lightTileHeight = 86.0f;

inline aui::Color hueColor(float turns, float value = 1.0f) {
    turns -= std::floor(turns);
    const auto channel = [&](float shift) {
        const float t = std::fabs(std::fmod(turns * 6.0f + shift, 6.0f) - 3.0f) - 1.0f;
        return std::clamp(t, 0.0f, 1.0f) * value;
    };
    return aui::Color(channel(0.0f), channel(4.0f), channel(2.0f));
}

// A still hint of each effect on a 10 x 3 grid of keys, drawn from its name; not a frame of the firmware.
inline constexpr int hintCols = 10;
inline constexpr int hintRows = 3;

inline aui::Color effectHint(int mode, int col, int row, std::uint32_t rgb) {
    using aui::Color;
    const float x = (col + 0.5f) / hintCols, y = (row + 0.5f) / hintRows;
    const float dx = (x - 0.5f) * 2.0f, dy = (y - 0.5f) * 0.8f;
    const float dist = std::hypot(dx, dy), angle = std::atan2(dy, dx) / 6.2832f;
    const Color off(0.20f, 0.21f, 0.25f);
    const int cell = (col * 7 + row * 13) % 11;
    switch (mode) {
    case staticEffect: return rgb == rainbowColor ? hueColor(x * 2.0f) : rgbColor(rgb);
    case 1:  return hueColor(0.93f);                                    // Saturated Style
    case 2:  return hueColor(y * 0.8f);                                 // Seven-Color Fall
    case 3:  return hueColor(dist * 0.6f + 0.05f);                      // Prosperity
    case 4:  return hueColor(angle * 2.0f);                             // Spinning Windmill
    case 5:  return std::abs(col - 6) <= 1 ? hueColor(0.5f) : off;      // Scanning
    case 6:  return hueColor(x * 0.5f + y * 0.35f);                     // Rainbow Dream
    case 7:  return hueColor(angle);                                    // Rainbow Wheel
    case 8:  return hueColor(0.58f, 0.6f);                              // Breathing Rhythm
    case 9:  return hueColor(std::floor(x * 5.0f) / 5.0f);              // Rainbow Cluster
    case 10: return hueColor(x);                                        // Horizontal Cycle
    case 11: return std::fabs(std::sin(x * 9.0f) * 0.4f + 0.5f - y) < 0.3f ? hueColor(x) : off; // Sine Wave
    case 12: return hueColor(x + std::sin(y * 5.0f) * 0.12f);           // Wave Motion
    case 13: return std::fabs(angle) < 0.09f || std::fabs(angle) > 0.41f ? hueColor(x) : off; // Rainbow Beacon
    case 14: return cell < 3 ? hueColor(cell * 0.31f) : off;            // Starry
    case 15: return cell < 5 ? hueColor(0.8f + cell * 0.07f) : off;     // Candy Raindrop
    case 16: return cell % 2 ? hueColor(x) : off;                       // Pixel Flow
    case 17: return col == 4 && row == 1 ? Color(1, 1, 1) : off;        // Click Highlight
    case 18: return row == 1 && col >= 2 && col <= 6 ? hueColor(0.55f, 0.3f + (col - 2) * 0.17f) : off; // Shadow Chase
    case 19: return row == 1 ? hueColor(0.14f) : off;                   // Instant Flash
    case 20: return std::fabs(dist - 0.5f) < 0.16f || dist < 0.12f ? hueColor(0.5f) : off; // Key Ripple
    default: return cell < 4 ? hueColor(cell * 0.23f) : off;            // Custom Per-Key
    }
}

inline void keyGridPath(aui::GraphicsContext& ctx, aui::CGSize sz, int col, int row, aui::Color c) {
    using namespace aui;
    constexpr CGFloat gap = 2.0f;
    const CGFloat w = (sz.width - gap * (hintCols - 1)) / hintCols;
    const CGFloat h = (sz.height - gap * (hintRows - 1)) / hintRows;
    ctx.fill(Path::roundedRect({{col * (w + gap), row * (h + gap)}, {w, h}}, 2.0f), c);
}

inline void effectPicture(int mode, std::uint32_t rgb) {
    using namespace aui;
    Canvas([mode, rgb](GraphicsContext& ctx, CGSize sz) {
        for (int row = 0; row < hintRows; ++row)
            for (int col = 0; col < hintCols; ++col)
                keyGridPath(ctx, sz, col, row, effectHint(mode, col, row, rgb));
    }).frame({.width = 104, .height = 32});
}

// The tile of the Actions grid: an equal-width shape with the content laid over it.
template <class Content, class Click>
void lightTile(bool picked, const std::string& help, const Click& click, const Content& content) {
    using namespace aui;
    constexpr float height = lightTileHeight;
    RoundedRectangle{9}
        .fill(picked ? Color::Accent.withOpacity(0.24) : Color(0.14, 0.15, 0.18))
        .frame({.minWidth = 0, .maxWidth = infinity, .minHeight = height, .maxHeight = height})
        .overlay([&content, picked] {
            ZStack([&content, picked] {
                content();
                RoundedRectangle{9}.strokeBorder(picked ? Color::Accent : Color(1, 1, 1, 0.10), picked ? 1.75f : 1.0f);
            });
        })
        .contentShape(RoundedRectangle{9})
        .help(help)
        .onClick(click);
}

// Rows of `cols` equal cells; `cell(i)` draws one, blanks fill the last row.
template <class Cell> void lightGrid(int count, int cols, const Cell& cell) {
    using namespace aui;
    constexpr float height = lightTileHeight;
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 8}, [&] {
        for (int start = 0; start < count; start += cols)
            HStack({.spacing = 8}, [&] {
                for (int i = start; i < start + cols; ++i) {
                    if (i < count)
                        cell(i);
                    else
                        Rectangle().fill(Color::Clear).frame(
                            {.minWidth = 0, .maxWidth = infinity, .minHeight = height, .maxHeight = height});
                }
            });
    });
}

} // namespace

inline std::uint32_t colorRgb(const aui::Color& c) {
    const auto byte = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (byte(c.red) << 16) | (byte(c.green) << 8) | byte(c.blue);
}

struct EffectTileView {
    struct Props {
        Mg75Model* model = nullptr;
        int mode = 0;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const int mode = props.mode;
        const auto l = m->light.get();
        const bool picked = l.on && l.mode == mode;
        const auto rgb = l.color;
        const char* name = ledEffectNames[static_cast<std::size_t>(mode)];
        lightTile(picked, name, [m, mode] { m->pickEffect(mode); }, [&] {
            VStack({.spacing = 8}, [&] {
                effectPicture(mode, rgb);
                Text(name)
                    .font(Font::Caption)
                    .lineLimit(1)
                    .foregroundStyle(picked ? ShapeStyle(Color::White) : ShapeStyle::Primary);
            });
        });
    }
};

struct LookTileView {
    struct Props {
        Mg75Model* model = nullptr;
        int index = 0;
        LightLook look;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const int i = props.index;
        const auto& look = props.look;
        const bool ok = look.error.empty();
        const bool active = m->lookIsActive(look);

        if (m->renamingLook.get() == i) {
            lightTile(true, "Name this light", [] {}, [&] {
                VStack({.spacing = 8}, [&] {
                    TextField("Name", Binding<std::string>(m->lookNameText)).onSubmit([m] { m->commitRenameLook(); });
                    HStack({.spacing = 6}, [&] {
                        Button("Save", [m] { m->commitRenameLook(); });
                        Button("Cancel", [m] { m->renamingLook = -1; });
                    });
                }).padding(Edge::Set::Horizontal, 10);
            });
            return;
        }

        const std::string detail = !ok ? look.error
            : !look.light.on           ? std::string("Off")
                                       : std::string(ledEffectNames[static_cast<std::size_t>(look.light.mode)]);
        const std::string help = ok ? std::format("Show {}", look.name) : look.error;
        lightTile(active, help, [m, i] { m->applyLook(i); }, [&] {
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 8}, [&] {
                lookPicture(look);
                HStack({.spacing = 4}, [&] {
                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
                        Text(look.name).font(Font::Callout).lineLimit(1);
                        Text(detail)
                            .font(Font::Caption2)
                            .lineLimit(1)
                            .foregroundStyle(ok ? ShapeStyle::Secondary : ShapeStyle(Color::Red));
                    });
                    Spacer();
                    Menu("More", {.systemImage = "ellipsis"}, [m, i, ok] {
                        if (ok) {
                            Button("Rename", [m, i] { m->beginRenameLook(i); });
                            Button("Update to Current Light", [m, i] { m->updateLook(i); });
                            Divider();
                        }
                        Button("Delete…", ButtonRole::Destructive, [m, i] { m->askDeleteLook(i); });
                    }).labelStyle(LabelStyle::IconOnly).fixedSize();
                });
            }).padding(Edge::Set::Horizontal, 10);
        });
    }

    // Painted looks show their own key colours, laid out as on the keyboard.
    static void lookPicture(const LightLook& look) {
        using namespace aui;
        if (!look.light.on || !look.error.empty()) {
            effectPicture(staticEffect, 0x33363F);
            return;
        }
        if (look.light.mode != perKeyEffect || !look.keys) {
            effectPicture(look.light.mode, look.light.color);
            return;
        }
        ZStack({.alignment = Alignment::TopLeading}, [&] {
            constexpr CGFloat scale = 104.0f / keyboardDesignW;
            constexpr CGFloat tall = 32.0f / keyboardDesignH;
            Rectangle().fill(Color::Clear).frame({.width = 104, .height = 32});
            for (std::size_t k = 0; k < keyCount; ++k) {
                const auto rgb = (*look.keys)[k];
                Rectangle()
                    .fill(rgb ? rgbColor(rgb) : Color(0.20, 0.21, 0.25))
                    .frame({.width = keymap[k].w * scale, .height = keymap[k].h * tall})
                    .offset(keymap[k].x * scale, keymap[k].y * tall);
            }
        }).frame({.width = 104, .height = 32});
    }
};

// Only the settings the current effect uses. Every change is written at once.
struct LightControlsView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    template <class Control> static void row(const char* title, const Control& control) {
        using namespace aui;
        HStack({.spacing = 10}, [&] {
            Text(title).frame({.width = 130, .alignment = Alignment::Leading});
            control();
            Spacer();
        }).frame({.minHeight = 28});
    }

    static void rainbowSwatch(Mg75Model* m, bool picked) {
        using namespace aui;
        Canvas([](GraphicsContext& ctx, CGSize sz) {
            constexpr int stripes = 11;
            for (int i = 0; i < stripes; ++i)
                ctx.fill(Path::rect({{sz.width * i / stripes, 0}, {sz.width / stripes, sz.height}}),
                    hueColor(float(i) / stripes));
        })
            .frame({.width = 22, .height = 22})
            .clipShape(Circle{})
            .overlay([picked] {
                Circle().strokeBorder(picked ? Color::White : Color(1, 1, 1, 0.18), picked ? 2.5f : 1.0f);
            })
            .contentShape(Circle{})
            .help("Rainbow")
            .onClick([m] { m->setShownColor(rainbowColor); });
    }

    void colorRow(Mg75Model* m) {
        using namespace aui;
        const auto rgb = m->shownColor();
        const bool painting = m->light.get().mode == perKeyEffect;
        row(painting ? "Brush colour" : "Colour", [&] {
            if (!painting)
                rainbowSwatch(m, rgb == rainbowColor);
            // While rainbow is on no colour is selected: clear matches none of the palette.
            const Binding<Color> color([m] { return m->shownColor() == rainbowColor ? Color::Clear : rgbColor(m->shownColor()); },
                [m](const Color& c) { m->setShownColor(colorRgb(c)); });
            ColorPicker("Other colour",
                Binding<Color>([m] { return rgbColor(m->shownColor() == rainbowColor ? 0xFFFFFFu : m->shownColor()); },
                    [m](const Color& c) { m->setShownColor(colorRgb(c)); }),
                {.supportsOpacity = false})
                .labelsHidden();
            ColorSwatchPicker(color,
                Binding<ColorPalette>(
                    [m] {
                        ColorPalette p;
                        for (const auto c : m->settings.get().palette)
                            p.add(rgbColor(c));
                        return p;
                    },
                    [m](const ColorPalette& p) {
                        std::vector<std::uint32_t> colors;
                        for (const Color& c : p)
                            if (c.opacity > 0)
                                colors.push_back(colorRgb(c));
                        m->setPalette(std::move(colors));
                    }));
        });
    }

    void level(Mg75Model* m, const char* title, int LightSettings::*field) {
        using namespace aui;
        row(title, [&] {
            Picker(title,
                Binding<int>([m, field] { return m->light.get().*field; },
                    [m, field](int v) { m->changeLight([field, v](LightSettings& l) { l.*field = v; }); }),
                [] {
                    for (int i = 0; i <= 4; ++i)
                        Text(std::format("{}", i)).tag(i);
                })
                .pickerStyle(PickerStyle::Segmented)
                .labelsHidden()
                .fixedSize();
        });
    }

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto l = m->light.get();
        const auto name = ledEffectNames[static_cast<std::size_t>(l.mode)];
        const bool still = m->superResponsive.get() && l.mode != staticEffect && l.mode != perKeyEffect;
        profileCard(
            m, "Backlight",
            std::format("{} on {} · changes apply at once", l.on ? name : "Off", m->slotTitle(m->profileIndex.get())),
            [&] {
                Toggle("Backlight",
                    Binding<bool>([m] { return m->light.get().on; },
                        [m](bool on) { m->changeLight([on](LightSettings& s) { s.on = on; }); }))
                    .toggleStyle(ToggleStyle::Switch)
                    .labelsHidden();
            },
            [&] {
                if (l.on && still)
                    HStack({.spacing = 10}, [&] {
                        Text("Super-Responsive Mode is on, so this effect is a still picture.")
                            .font(Font::Callout)
                            .foregroundStyle(Color::Orange);
                        Button("Device…", [m] { m->setTab(SectionDevice); });
                    });
                if (l.on && l.mode != perKeyEffect && !m->keyColorsKnown.get())
                    HStack({.spacing = 10}, [&] {
                        Text("Keys painted by another app cover the effects.")
                            .font(Font::Callout)
                            .foregroundStyle(ShapeStyle::Secondary);
                        Button("Clear Painted Keys", [m] { m->clearPaintedKeys(); })
                            .disabled(!m->lightsReady())
                            .help("Turns every painted key on this slot black. Those colours can't be read, so this can't be undone.");
                    });
                if (effectUsesColor(l.mode) || l.mode == perKeyEffect)
                    colorRow(m);
                level(m, "Brightness", &LightSettings::brightness);
                if (effectUsesSpeed(l.mode))
                    level(m, "Speed", &LightSettings::speed);
                if (effectUsesDirection(l.mode))
                    row("Reverse direction", [&] {
                        Toggle("Reverse direction",
                            Binding<bool>([m] { return m->light.get().direction; },
                                [m](bool on) { m->changeLight([on](LightSettings& s) { s.direction = on; }); }))
                            .toggleStyle(ToggleStyle::Switch)
                            .labelsHidden();
                    });
            },
            Doc::Lighting);
    }
};

struct LightsSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto l = m->light.get();
        const auto looks = m->lightLooks.get();

        View<LightControlsView>({m});
        if (l.on && l.mode == perKeyEffect)
            View<KeyboardView>({.model = m, .painting = true});

        profileCard(
            m, "My Lights", "Saved on this PC. Click one to show it on the active slot",
            [&] {
                Button("Save Current", [m] { m->saveCurrentLook(); })
                    .buttonStyle(PrimitiveButtonStyle::BorderedProminent);
            },
            [&] {
                if (looks.empty())
                    Text("Nothing saved yet.").font(Font::Callout).foregroundStyle(ShapeStyle::Secondary);
                lightGrid(int(looks.size()), 5,
                    [&](int i) { View<LookTileView>({m, i, looks[static_cast<std::size_t>(i)]}); });
            },
            Doc::Lighting);

        // Solid and typing effects first: they are the ones that stay out of the way.
        static constexpr std::array<int, 6> calm = {staticEffect, perKeyEffect, 17, 18, 19, 20};
        profileCard(
            m, "Effects", "Built into the keyboard. The pictures are only a hint", [] {},
            [&] {
                Text("Solid and typing").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                lightGrid(int(calm.size()), 6,
                    [&](int i) { View<EffectTileView>({m, calm[static_cast<std::size_t>(i)]}); });
                Text("Moving colours")
                    .font(Font::Caption)
                    .foregroundStyle(ShapeStyle::Secondary)
                    .padding(EdgeInsets{.top = 6});
                lightGrid(16, 6, [&](int i) { View<EffectTileView>({m, i + 1}); });
            },
            Doc::Lighting);
    }
};

} // namespace mg75::ui
