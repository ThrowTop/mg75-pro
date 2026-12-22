#pragma once

#include "app_model.h"
#include "aui.h"
#include "aui_syntax.h"
#include "keycodes.h"
#include "macro_dsl.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace mg75::ui {

namespace {

inline const char* macroModeLabel(const MacroHeader& h) {
    switch (h.loopMode) {
    case MacroLoopMode::FixedRepeat: return h.repeatCount <= 1 ? "Once" : "Repeat";
    case MacroLoopMode::Toggle:      return "Toggle";
    case MacroLoopMode::HoldStop:    return "Hold";
    case MacroLoopMode::HoldFinish:  return "Hold+End";
    }
    return "Once";
}

// SyntaxHighlighting's line tokenizer for the macro DSL (classifyMacroLine).
inline std::uint32_t macroSyntaxLine(aui::Str line, std::uint32_t, aui::SyntaxLineWriter& out) {
    classifyMacroLine({line.data, line.size}, [&](std::size_t start, std::size_t end, MacroTokenKind kind) {
        using aui::SyntaxToken;
        SyntaxToken token = SyntaxToken::Plain;
        switch (kind) {
        case MacroTokenKind::Comment:   token = SyntaxToken::Comment; break;
        case MacroTokenKind::Command:   token = SyntaxToken::Keyword; break;
        case MacroTokenKind::Directive: token = SyntaxToken::Preprocessor; break;
        case MacroTokenKind::Key:       token = SyntaxToken::Type; break;
        case MacroTokenKind::Number:    token = SyntaxToken::Number; break;
        case MacroTokenKind::String:    token = SyntaxToken::String; break;
        case MacroTokenKind::Option:    token = SyntaxToken::Constant; break;
        case MacroTokenKind::Operator:  token = SyntaxToken::Operator; break;
        }
        out.mark(static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(end), token);
    });
    return 0; // no construct spans lines
}

inline aui::SyntaxTheme macroSyntaxTheme() {
    using namespace aui;
    SyntaxTheme theme = SyntaxTheme::automatic();
    theme[SyntaxToken::Preprocessor] = Color::Orange;
    theme[SyntaxToken::String] = Color::Green; // red is the compile error's
    theme[SyntaxToken::Operator] = Color::Secondary;
    return theme;
}

} // namespace

// Left rail: local .macro library + onboard bound keys (N / 8 or 16 persistent flash slots)
struct MacroLibraryRail {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto files = m->macroFiles.get();
        const int selIdx = m->selectedMacroIdx.get();
        const bool dirty = m->macroDirty.get();
        const auto bindings = m->macroBindings.get();
        const bool busy = m->busy.get();
        const bool v119 = m->fwV119.get();
        const std::size_t slotLimit = persistentMacroSlots(v119);

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 12}, [&] {
            // Library header
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
                HStack({.spacing = 8}, [&] {
                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [] {
                        Text("Macro Library").font(Font::Headline);
                        Text("Local .macro scripts").font(Font::Caption2).foregroundStyle(ShapeStyle::Secondary);
                    });
                    Spacer();
                    Button("New", [m] { m->newMacroFile(); });
                }).padding(EdgeInsets{.top = 12, .leading = 14, .bottom = 10, .trailing = 14});

                Divider().padding(Edge::Set::Horizontal, 14);

                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 4}, [&] {
                    if (files.empty()) {
                        Text("No saved macros yet").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                    } else {
                        for (int i = 0; i < int(files.size()); ++i) {
                            const bool active = (i == selIdx);
                            const auto& f = files[static_cast<std::size_t>(i)];
                            const std::string title = (active && dirty) ? (f.name + " •") : f.name;
                            HStack({.spacing = 8}, [&] {
                                Image({.systemName = "bolt.fill"})
                                    .font(Font::Caption)
                                    .foregroundStyle(active ? ShapeStyle(Color::Orange) : ShapeStyle::Tertiary);
                                Text(title)
                                    .font(Font::Callout)
                                    .lineLimit(1)
                                    .foregroundStyle(active ? ShapeStyle(Color::White) : ShapeStyle::Primary);
                                Spacer();
                            })
                                .padding(EdgeInsets{.top = 7, .leading = 10, .bottom = 7, .trailing = 10})
                                .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                                .background(active ? Color::Accent.withOpacity(0.24) : Color(0.14, 0.15, 0.18),
                                    RoundedRectangle{7})
                                .overlay([active] {
                                    RoundedRectangle{7}.strokeBorder(
                                        active ? Color::Accent : Color(1, 1, 1, 0.08), active ? 1.5f : 1.0f);
                                })
                                .contentShape(RoundedRectangle{7})
                                .onClick([m, i] { m->selectMacroFile(i); });
                        }
                    }
                }).padding(EdgeInsets{.top = 10, .leading = 12, .bottom = 12, .trailing = 12});
            })
                .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
                .background(ShapeStyle::Quinary, RoundedRectangle{12});

            // Onboard bound macro keys (slots / 8 or 16 persistent)
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
                HStack({.spacing = 8}, [&] {
                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                        Text(std::format("Onboard Macros ({}/{})", bindings.size(), slotLimit))
                            .font(Font::Headline);
                        Text(v119 ? "8 KB flash · 16 persistent slots · 4 play at once"
                                  : "4 KB flash · 8 persistent slots")
                            .font(Font::Caption2)
                            .foregroundStyle(ShapeStyle::Secondary);
                    });
                    Spacer();
                }).padding(EdgeInsets{.top = 12, .leading = 14, .bottom = 10, .trailing = 14});

                Divider().padding(Edge::Set::Horizontal, 14);

                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 6}, [&] {
                    if (bindings.empty()) {
                        Text("No keys have onboard macros in this profile.")
                            .font(Font::Caption)
                            .foregroundStyle(ShapeStyle::Secondary);
                    } else {
                        for (const auto& b : bindings) {
                            const std::uint8_t h = b.hid;
                            const std::string modeStr =
                                (b.header.loopMode == MacroLoopMode::FixedRepeat && b.header.repeatCount > 1)
                                    ? std::format("×{}", b.header.repeatCount)
                                    : std::string(macroModeLabel(b.header));
                            HStack({.spacing = 6}, [&] {
                                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                                    Text(std::format("Key {}", keyNameByHid(h))).font(Font::Callout).bold();
                                    Text(std::format("{} evt · {}{}{}", b.eventCount, modeStr,
                                             b.header.intervalTicks > 0
                                                 ? " · " + formatMacroTicks(b.header.intervalTicks)
                                                 : std::string(),
                                             b.header.exclusive ? " · excl" : ""))
                                        .font(Font::Caption2)
                                        .monospacedDigit()
                                        .foregroundStyle(ShapeStyle::Secondary);
                                });
                                Spacer();
                                Button("", {.systemImage = "trash"}, [m, h] { m->clearMacroOnKey(h); })
                                    .disabled(busy)
                                    .help(std::format("Clear macro on {}", keyNameByHid(h)));
                            })
                                .padding(EdgeInsets{.top = 6, .leading = 10, .bottom = 6, .trailing = 8})
                                .frame({.maxWidth = infinity})
                                .background(Color(0.14, 0.15, 0.18), RoundedRectangle{7})
                                .overlay([] { RoundedRectangle{7}.strokeBorder(Color(1, 1, 1, 0.08), 1.0f); });
                        }
                    }
                }).padding(EdgeInsets{.top = 10, .leading = 12, .bottom = 12, .trailing = 12});
            })
                .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
                .background(ShapeStyle::Quinary, RoundedRectangle{12});
        }).frame({.width = 244, .alignment = Alignment::TopLeading});
    }
};

// Right main pane: integrated Macro DSL IDE + live diagnostics + compiled bytecode table
struct MacroEditorPane {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const bool conn = m->connected.get();
        const bool busy = m->busy.get();
        const bool dirty = m->macroDirty.get();
        const int uiMode = m->macroUiMode.get();
        const bool showHelp = m->macroShowHelp.get();
        const auto compiled = m->macroCompile.get();
        const std::size_t evCount = compiled.events.size();
        const bool v119 = m->macroTargetsV119();
        const bool exclusive = m->macroExclusive.get();
        const auto msText = [](std::uint64_t ticks) {
            return formatMacroTicks(static_cast<std::uint32_t>(std::min<std::uint64_t>(ticks, 0xFFFFFFFFu)));
        };
        const std::string totalText = compiled.totalMaxTicks > compiled.totalMinTicks
            ? std::format("{}–{} total", msText(compiled.totalMinTicks), msText(compiled.totalMaxTicks))
            : std::format("{} total", msText(compiled.totalMinTicks));

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 12}, [&] {
            // Main editor card
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
                // Header: Name + Save/Delete + Trigger Key + Flash to Key
                HStack({.spacing = 8}, [&] {
                    TextField("Macro name", Binding<std::string>(m->macroName))
                        .frame({.width = 165});
                    Button(dirty ? "Save *" : "Save", [m] { m->saveCurrentMacro(); })
                        .help("Save script to %APPDATA%\\mg75-pro\\macros\\");
                    Button("", {.systemImage = "trash"}, [m] { m->deleteCurrentMacro(); })
                        .help("Delete this local macro file");

                    Spacer();

                    Text("Bind Key").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                    Picker("Trigger Key", m->macroTargetKeyIdx, [] {
                        for (int i = 0; i < int(keyCount); ++i)
                            if (keymap[i].configurable)
                                Text(keymap[i].name).tag(i);
                    })
                        .pickerStyle(PickerStyle::Menu)
                        .labelsHidden()
                        .fixedSize();

                    Button("Write to Key", {.systemImage = "bolt.fill"}, [m] { m->writeMacroToTargetKey(); })
                        .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                        .tint(Color::Orange)
                        .disabled(!conn || busy || !compiled.ok);
                }).padding(EdgeInsets{.top = 12, .leading = 16, .bottom = 12, .trailing = 16});

                Divider().padding(Edge::Set::Horizontal, 16);

                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 10}, [&] {
                    // Playback mode + repeat + interval controls
                    HStack({.spacing = 10}, [&] {
                        Picker("Playback",
                            Binding<int>([m] { return m->macroUiMode.get(); }, [m](int v) { m->setMacroUiMode(v); }),
                            [] {
                                Text("Once").tag(0);
                                Text("Repeat").tag(1);
                                Text("Toggle").tag(2);
                                Text("Hold").tag(3);
                                Text("Hold+End").tag(4);
                            })
                            .pickerStyle(PickerStyle::Segmented)
                            .labelsHidden()
                            .fixedSize();

                        if (uiMode == 1) {
                            HStack({.spacing = 4}, [&] {
                                Text("×").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                                TextField("2",
                                    Binding<std::string>([m] { return m->macroRepeatText.get(); },
                                        [m](const std::string& t) { m->applyMacroRepeatText(t); }))
                                    .monospacedDigit()
                                    .frame({.width = 52});
                            });
                        }

                        Spacer();

                        HStack({.spacing = 5}, [&] {
                            Text("Loop gap").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                            TextField("0",
                                Binding<std::string>([m] { return m->macroIntervalText.get(); },
                                    [m](const std::string& t) { m->applyMacroIntervalText(t); }))
                                .monospacedDigit()
                                .multilineTextAlignment(TextAlignment::Trailing)
                                .frame({.width = 58});
                            Text("ms").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                        });

                        HStack({.spacing = 5}, [&] {
                            Text("Exclusive").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                            Toggle("Exclusive",
                                Binding<bool>([m] { return m->macroExclusive.get(); },
                                    [m](bool on) { m->setMacroExclusive(on); }))
                                .toggleStyle(ToggleStyle::Switch)
                                .labelsHidden()
                                .disabled(!v119 && !exclusive);
                        })
                            .help(v119 ? "Starting this macro stops every other running macro (@exclusive)"
                                       : "Needs App V1.1.9 firmware");
                    });

                    // Quick-insert snippet toolbar
                    HStack({.spacing = 6}, [&] {
                        Text("Insert:").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                        Button("+ tap", [m] { m->appendMacroSnippet("tap A 15ms"); });
                        Button("+ down/up", [m] { m->appendMacroSnippet("down LSHIFT\nwait 15ms\nup LSHIFT"); });
                        Button("+ wait", [m] { m->appendMacroSnippet("wait 20ms"); });
                        if (v119)
                            Button("+ random wait", [m] { m->appendMacroSnippet("wait 15..30ms"); });
                        Button("+ chord", [m] { m->appendMacroSnippet("chord LCTRL+C 20ms"); });
                        Button("+ click", [m] { m->appendMacroSnippet("click left 15ms"); });
                        Button("+ repeat", [m] { m->appendMacroSnippet("repeat 3 {\n    tap A 15ms\n    wait 20ms\n}"); });
                        Spacer();
                        Button(showHelp ? "Hide Syntax" : "Syntax", {.systemImage = "info.circle"},
                            [m, showHelp] { m->macroShowHelp = !showHelp; });
                    });

                    if (showHelp) {
                        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 4}, [] {
                            Text("Macro DSL Reference (compiles 1:1 to JingTai V1 6-byte events)")
                                .font(Font::Caption)
                                .bold();
                            Text("down <KEY> [ms]   · press key (aliases: press, +)     up <KEY> [ms]     · release (aliases: release, -)")
                                .font(Font::Caption)
                                .monospaced()
                                .foregroundStyle(ShapeStyle::Secondary);
                            Text("tap <KEY> [hold] [after] · down, hold (default 15ms), up   wait <time>   · pause before the next event")
                                .font(Font::Caption)
                                .monospaced()
                                .foregroundStyle(ShapeStyle::Secondary);
                            Text("chord K1+K2 [ms]  · press all, hold, release reverse   click [left|right|middle|back|forward] [ms]")
                                .font(Font::Caption)
                                .monospaced()
                                .foregroundStyle(ShapeStyle::Secondary);
                            Text("type \"txt\" [ms]   · ASCII text with auto LSHIFT        repeat N { ... }  · compile-time unrolled loop")
                                .font(Font::Caption)
                                .monospaced()
                                .foregroundStyle(ShapeStyle::Secondary);
                            Text("Times: 20 · 20ms · 1.5s · and on App V1.1.9: 0.5ms · 250us (125 us steps) · 10..30ms random (bell) · 10..30ms:flat")
                                .font(Font::Caption)
                                .monospaced()
                                .foregroundStyle(ShapeStyle::Secondary);
                            Text("@mode once|repeat N|toggle|hold|hold_finish   @interval <time> · loop gap   @exclusive · stop other macros (V1.1.9)")
                                .font(Font::Caption)
                                .monospaced()
                                .foregroundStyle(ShapeStyle::Secondary);
                            Text("Keys: A-Z, 0-9, F1-F12, LSHIFT/CTRL/ALT/WIN, SPACE, ENTER, LMB/RMB/MMB/MB4/MB5, WHEEL_UP/DOWN, PLAY/VOL+/MUTE, P1-P4, 0xXXXX")
                                .font(Font::Caption2)
                                .foregroundStyle(ShapeStyle::Secondary);
                        })
                            .padding(10)
                            .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                            .background(Color(0.11, 0.12, 0.15), RoundedRectangle{8})
                            .overlay([] { RoundedRectangle{8}.strokeBorder(Color(1, 1, 1, 0.08), 1.0f); });
                    }

                    // Code editor: DSL colours, and a red underline under the compile error
                    const std::string source = m->macroSource.get();
                    std::vector<SyntaxSpan> errorSpans;
                    if (const auto range = macroErrorRange(source, compiled))
                        errorSpans.push_back({static_cast<std::uint32_t>(range->first),
                            static_cast<std::uint32_t>(range->second), SyntaxToken::Plain, SyntaxToken::Error});
                    TextEditor(Binding<std::string>(
                                   [m] { return m->macroSource.get(); },
                                   [m](const std::string& next) { m->setMacroSource(next, true); }))
                        .font(Font::Callout)
                        .monospaced()
                        .textEditorLineNumbers()
                        .textDecoration(SyntaxHighlighting(&macroSyntaxLine).theme(macroSyntaxTheme()))
                        .textDecoration(SyntaxSpans(errorSpans, 0, Str(source)))
                        .padding(8)
                        .frame({.minHeight = 250, .maxHeight = 320})
                        .background(Color(0.08, 0.09, 0.11), RoundedRectangle{9})
                        .overlay([ok = compiled.ok] {
                            RoundedRectangle{9}.strokeBorder(
                                ok ? Color(1, 1, 1, 0.12) : Color::Red.withOpacity(0.60), 1.0f);
                        });

                    // Live compiler status + 84-event hardware budget meter
                    HStack({.spacing = 10}, [&] {
                        if (compiled.ok) {
                            Image({.systemName = "checkmark.circle.fill"})
                                .font(Font::Callout)
                                .foregroundStyle(Color::Green);
                            Text(std::format("Ready · {}/{} events · {}", evCount, maxMacroEvents, totalText))
                                .font(Font::Callout)
                                .monospacedDigit()
                                .foregroundStyle(Color::Green);
                        } else {
                            Text(std::format("Line {}: {}", compiled.errorLine, compiled.error))
                                .font(Font::Callout)
                                .foregroundStyle(Color::Red);
                        }
                        Spacer();
                        Canvas([evCount](GraphicsContext& ctx, CGSize sz) {
                            ctx.fill(Path::rect({{0, 0}, sz}), ShapeStyle::Quaternary);
                            const CGFloat frac = std::clamp<CGFloat>(
                                static_cast<CGFloat>(evCount) / static_cast<CGFloat>(maxMacroEvents), 0.0f, 1.0f);
                            const Color bar = evCount >= maxMacroEvents ? Color::Red
                                            : evCount >= 64             ? Color::Orange
                                                                        : Color::Green;
                            if (frac > 0)
                                ctx.fill(Path::rect({{0, 0}, {sz.width * frac, sz.height}}), bar);
                        })
                            .clipShape(Capsule{})
                            .frame({.width = 120, .height = 7});
                    });

                    for (const auto& w : compiled.warnings) {
                        Text(std::format("Warning: {}", w))
                            .font(Font::Caption)
                            .foregroundStyle(Color::Orange);
                    }
                }).padding(EdgeInsets{.top = 14, .leading = 16, .bottom = 16, .trailing = 16});
            })
                .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
                .background(ShapeStyle::Quinary, RoundedRectangle{12});

            // Compiled bytecode / timeline inspector
            if (compiled.ok && !compiled.events.empty()) {
                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
                    HStack({.spacing = 8}, [&] {
                        Text("Compiled Bytecode").font(Font::Headline);
                        Text(std::format("{} × 6 B = {} B (cmd 0x20 / 0x21)", evCount, evCount * 6))
                            .font(Font::Caption)
                            .monospacedDigit()
                            .foregroundStyle(ShapeStyle::Secondary);
                        Spacer();
                        Text(std::format("Mode: {} · Gap: {}{}", macroModeLabel(compiled.header),
                                 formatMacroTicks(compiled.header.intervalTicks),
                                 compiled.header.exclusive ? " · Exclusive" : ""))
                            .font(Font::Caption)
                            .monospacedDigit()
                            .foregroundStyle(ShapeStyle::Secondary);
                    }).padding(EdgeInsets{.top = 10, .leading = 16, .bottom = 10, .trailing = 16});

                    Divider().padding(Edge::Set::Horizontal, 16);

                    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 3}, [&] {
                        const std::size_t previewMax = std::min<std::size_t>(compiled.events.size(), 24);
                        for (std::size_t i = 0; i < previewMax; ++i) {
                            const auto& ev = compiled.events[i];
                            HStack({.spacing = 10}, [&] {
                                Text(std::format("#{:02d}", i + 1))
                                    .font(Font::Caption)
                                    .monospaced()
                                    .foregroundStyle(ShapeStyle::Tertiary)
                                    .frame({.width = 28, .alignment = Alignment::Leading});
                                Text(ev.delay.isZero() ? std::string("—") : "wait " + formatMacroDelay(ev.delay))
                                    .font(Font::Caption)
                                    .monospaced()
                                    .foregroundStyle(ev.delay.isRandom() ? ShapeStyle(Color::Purple)
                                                                         : ShapeStyle::Secondary)
                                    .frame({.width = 150, .alignment = Alignment::Leading});
                                Text(ev.down ? "DOWN" : "UP")
                                    .font(Font::Caption2)
                                    .monospaced()
                                    .foregroundStyle(ev.down ? Color::Green : Color::Cyan)
                                    .frame({.width = 40, .alignment = Alignment::Leading});
                                Text(macroKeyTokenName(ev.keycode))
                                    .font(Font::Caption)
                                    .monospaced()
                                    .frame({.width = 110, .alignment = Alignment::Leading});
                                Spacer();
                                Text(std::format("{:04X} {:08X}", ev.keycode, ev.packedWord()))
                                    .font(Font::Caption2)
                                    .monospaced()
                                    .foregroundStyle(ShapeStyle::Tertiary);
                            });
                        }
                        if (compiled.events.size() > previewMax) {
                            Text(std::format("… +{} more event(s)", compiled.events.size() - previewMax))
                                .font(Font::Caption)
                                .foregroundStyle(ShapeStyle::Secondary);
                        }
                    }).padding(EdgeInsets{.top = 10, .leading = 16, .bottom = 12, .trailing = 16});
                })
                    .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
                    .background(ShapeStyle::Quinary, RoundedRectangle{12});
            }
        }).frame({.maxWidth = infinity, .alignment = Alignment::TopLeading});
    }
};

struct MacrosSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        HStack({.alignment = VerticalAlignment::Top, .spacing = 14}, [m] {
            View<MacroLibraryRail>({.model = m});
            View<MacroEditorPane>({.model = m});
        }).frame({.maxWidth = infinity, .alignment = Alignment::TopLeading});
    }
};

} // namespace mg75::ui
