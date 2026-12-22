#pragma once

#include "app_model.h"
#include "aui.h"
#include "guide_view.h"
#include "keycodes.h"

#include <algorithm>
#include <format>
#include <vector>

namespace mg75::ui {

struct ActionsSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    // Library macros as actions: Save puts the macro in a free onboard slot and maps the key
    // on the active layer to it (0xF600|slot, App V1.1.10+), e.g. FN+F4 plays "Buy Script".
    static void macroTiles(Mg75Model* m, bool v1110, const std::string& pendingMacro) {
        using namespace aui;
        if (!v1110) {
            Text(m->connected.get() ? "Macros as key actions need App V1.1.10 firmware."
                                    : "Connect the keyboard (App V1.1.10 firmware) to use macros as key actions.")
                .font(Font::Callout)
                .foregroundStyle(ShapeStyle::Secondary);
            return;
        }
        const auto files = m->macroFiles.get();
        if (files.empty()) {
            Text("The macro library is empty. Write one in the Macros tab first.")
                .font(Font::Callout)
                .foregroundStyle(ShapeStyle::Secondary);
            return;
        }
        constexpr std::size_t cols = 4;
        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 8}, [&] {
            for (std::size_t rowStart = 0; rowStart < files.size(); rowStart += cols) {
                HStack({.spacing = 8}, [&] {
                    for (std::size_t c = 0; c < cols; ++c) {
                        const std::size_t idx = rowStart + c;
                        if (idx >= files.size()) {
                            Rectangle().fill(Color::Clear).frame(
                                {.minWidth = 0, .maxWidth = infinity, .minHeight = 44, .maxHeight = 44});
                            continue;
                        }
                        const std::string name = files[idx].name;
                        const bool picked = pendingMacro == name;
                        RoundedRectangle{9}
                            .fill(picked ? Color::Accent.withOpacity(0.24) : Color(0.14, 0.15, 0.18))
                            .frame({.minWidth = 0, .maxWidth = infinity, .minHeight = 44, .maxHeight = 44})
                            .overlay([name, picked] {
                                ZStack([name, picked] {
                                    HStack({.spacing = 6}, [name, picked] {
                                        Image({.systemName = "bolt.fill"})
                                            .font(Font::Callout)
                                            .foregroundStyle(picked ? Color::White : Color::Accent);
                                        Text(name)
                                            .font(Font::Callout)
                                            .lineLimit(1)
                                            .foregroundStyle(picked ? ShapeStyle(Color::White) : ShapeStyle::Primary);
                                    })
                                        .padding(Edge::Set::Horizontal, 10);
                                    RoundedRectangle{9}.strokeBorder(
                                        picked ? Color::Accent : Color(1, 1, 1, 0.10), picked ? 1.75f : 1.0f);
                                });
                            })
                            .contentShape(RoundedRectangle{9})
                            .help(std::format("Play macro '{}' from this key on the active layer", name))
                            .onClick([m, name] { m->pickMacroAction(name); });
                    }
                });
            }
            Text("Save writes the macro to a free onboard slot (16 per profile) and maps the key on the active "
                 "layer to it. Its @mode (once, repeat, toggle, hold) applies. Edit macros in the Macros tab; "
                 "save again here to update the key.")
                .font(Font::Caption)
                .foregroundStyle(ShapeStyle::Secondary);
        });
    }

    // Off / Pass: one click away whichever category is open.
    static void unbindTile(Mg75Model* m, const ActionDef& def, bool picked, bool isCur) {
        using namespace aui;
        const std::uint16_t code = def.code;
        HStack({.spacing = 5}, [&] {
            Image({.systemName = def.symbol})
                .font(Font::Caption)
                .foregroundStyle(picked ? ShapeStyle(Color::White) : ShapeStyle::Secondary);
            Text(def.shortLabel)
                .font(Font::system(11.5, Font::Weight::Medium))
                .lineLimit(1)
                .foregroundStyle(picked ? ShapeStyle(Color::White) : ShapeStyle::Primary);
        })
            .frame({.width = 72, .height = 28})
            .background(picked ? Color::Accent.withOpacity(0.24)
                      : isCur  ? Color::Cyan.withOpacity(0.16)
                               : Color(0.14, 0.15, 0.18),
                RoundedRectangle{7})
            .overlay([picked, isCur] {
                RoundedRectangle{7}.strokeBorder(picked  ? Color::Accent
                                                 : isCur ? Color::Cyan.withOpacity(0.75)
                                                         : Color(1, 1, 1, 0.10),
                    picked ? 1.75f : 1.0f);
            })
            .contentShape(RoundedRectangle{7})
            .help(std::format("{} (0x{:04X})", def.name, code))
            .onClick([m, code] { m->pickAction(code); });
    }

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const int nSel = m->selectedCount.get();
        const bool busy = m->busy.get();
        const int layer = m->actionLayer.get();
        const int grp = m->actionGroup.get();
        const auto pending = m->pendingActionCode.get();
        const std::size_t focus = m->primaryKey.get();
        const KeyConfig fkc = m->keyConfig[focus].get();
        const std::uint16_t curCode = layer == 1 ? fkc.mapFn : fkc.mapStd;

        const std::string pendingMacro = m->pendingMacroName.get();
        const bool hasPick = pending.has_value() || !pendingMacro.empty();
        const bool v1110 = m->fwV1110.get();

        const std::string selLabel = nSel == 0 ? "Unselected" : std::string(keymap[focus].name);
        const std::string actionLabel = !pendingMacro.empty() ? std::format("Macro: {}", pendingMacro)
            : pending                                         ? formatKeycodeName(*pending)
            : nSel == 1 ? std::format("{} (current)", m->actionDisplayName(curCode))
                        : std::string("Pick an action below");
        const char* actionSym = !pendingMacro.empty() ? "bolt.fill"
                              : pending               ? formatKeycodeSymbol(*pending)
                              : (nSel == 1 ? formatKeycodeSymbol(curCode) : nullptr);

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
            // Header bar: Selected key -> Mapping action | Standard/FN | Reset Key | Save
            HStack({.spacing = 12}, [&] {
                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 2}, [&] {
                    Text("SELECTED KEY").font(Font::Caption2).foregroundStyle(ShapeStyle::Secondary);
                    Text(selLabel).font(Font::Headline).lineLimit(1);
                }).frame({.minWidth = 96, .alignment = Alignment::Leading});

                Text("→").foregroundStyle(ShapeStyle::Secondary);

                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 2}, [&] {
                    Text("MAPPING ACTION").font(Font::Caption2).foregroundStyle(ShapeStyle::Secondary);
                    HStack({.spacing = 6}, [&] {
                        if (actionSym) {
                            Image({.systemName = actionSym})
                                .font(Font::Callout)
                                .foregroundStyle(hasPick ? ShapeStyle(Color::Accent) : ShapeStyle::Secondary);
                        }
                        Text(actionLabel)
                            .font(Font::Headline)
                            .lineLimit(1)
                            .foregroundStyle(hasPick ? ShapeStyle(Color::Accent) : ShapeStyle::Secondary);
                    });
                }).frame({.minWidth = 170, .alignment = Alignment::Leading});

                Spacer();

                HStack({.spacing = 6}, [&] {
                    Text("Layer").font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
                    Picker("Layer", m->actionLayer, [] {
                        Text("Standard").tag(0);
                        Text("FN").tag(1);
                    })
                        .pickerStyle(PickerStyle::Segmented)
                        .labelsHidden()
                        .fixedSize();
                });

                Button("Macro…", {.systemImage = "bolt.fill"}, [m, focus] {
                    m->macroTargetKeyIdx = int(focus);
                    m->setTab(SectionMacros);
                })
                    .disabled(nSel == 0)
                    .help("Open Macro IDE targeting the selected key");

                Button("Reset Key", {.systemImage = "arrow.counterclockwise"},
                    [m] { m->resetSelectedMapping(); })
                    .disabled(busy || nSel == 0)
                    .help("Restore the factory default mapping of the selected key on the active layer");

                Button("Save", [m] { m->applySelectedMapping(); })
                    .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                    .tint(Color::Accent)
                    .disabled(busy || nSel == 0 || !hasPick);
            }).padding(EdgeInsets{.top = 12, .leading = 16, .bottom = 12, .trailing = 16});

            Divider().padding(Edge::Set::Horizontal, 16);

            // Category picker + pixel-aligned uniform tile grid
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 12}, [&] {
                HStack({.spacing = 10}, [&] {
                    Picker("Category", m->actionGroup, [] {
                        Text("Base Char").tag(int(ActionGroup::BaseChar));
                        Text("Spec Char").tag(int(ActionGroup::SpecChar));
                        Text("Mouse").tag(int(ActionGroup::Mouse));
                        Text("Multimedia").tag(int(ActionGroup::Multimedia));
                        Text("Device Function").tag(int(ActionGroup::DeviceFn));
                        Text("Macro").tag(int(ActionGroup::Macro));
                    })
                        .pickerStyle(PickerStyle::Segmented)
                        .labelsHidden()
                        .fixedSize();
                    for (const auto& def : actionDefs) {
                        if (def.group == ActionGroup::Unbind)
                            unbindTile(m, def, pendingMacro.empty() && pending == def.code,
                                !hasPick && nSel == 1 && curCode == def.code);
                    }
                    Spacer();
                    Text(layer == 1 ? "FN layer · Pass falls through · Profiles P1–P4 switch on-device"
                                    : "Standard layer (cmd 0x23 sel 0)")
                        .font(Font::Caption)
                        .foregroundStyle(ShapeStyle::Secondary);
                });

                if (grp == int(ActionGroup::Macro)) {
                    macroTiles(m, v1110, pendingMacro);
                    return;
                }

                std::vector<const ActionDef*> items;
                items.reserve(64);
                for (const auto& def : actionDefs) {
                    if (int(def.group) == grp)
                        items.push_back(&def);
                }

                const bool compactTile = (grp == int(ActionGroup::BaseChar) || grp == int(ActionGroup::SpecChar));
                const std::size_t cols = compactTile ? 12 : 6;
                const CGFloat gap = compactTile ? 6.0f : 8.0f;
                const CGFloat tileH = compactTile ? 38.0f : 72.0f;
                const CGFloat rad = compactTile ? 7.0f : 9.0f;

                VStack({.alignment = HorizontalAlignment::Leading, .spacing = gap}, [&] {
                    for (std::size_t rowStart = 0; rowStart < items.size(); rowStart += cols) {
                        HStack({.spacing = gap}, [&] {
                            for (std::size_t c = 0; c < cols; ++c) {
                                const std::size_t idx = rowStart + c;
                                if (idx >= items.size()) {
                                    // Identical base geometry guarantees pixel-exact column widths on partial last row.
                                    Rectangle()
                                        .fill(Color::Clear)
                                        .frame({.minWidth = 0, .maxWidth = infinity, .minHeight = tileH, .maxHeight = tileH});
                                    continue;
                                }

                                const ActionDef* def = items[idx];
                                const std::uint16_t code = def->code;
                                const bool picked = pendingMacro.empty() && pending.has_value() && *pending == code;
                                const bool isCur = !hasPick && nSel == 1 && curCode == code;

                                const Color tileFill = picked ? Color::Accent.withOpacity(0.24)
                                                     : isCur  ? Color::Cyan.withOpacity(0.16)
                                                              : Color(0.14, 0.15, 0.18);
                                const Color tileBorder = picked ? Color::Accent
                                                       : isCur  ? Color::Cyan.withOpacity(0.75)
                                                                : Color(1, 1, 1, 0.10);

                                // Base shape sets identical flexibility for every cell; overlay renders content without
                                // biasing column width.
                                RoundedRectangle{rad}
                                    .fill(tileFill)
                                    .frame({.minWidth = 0, .maxWidth = infinity, .minHeight = tileH, .maxHeight = tileH})
                                    .overlay([compactTile, def, picked, isCur, rad, tileBorder] {
                                        ZStack([compactTile, def, picked, isCur, rad, tileBorder] {
                                            if (compactTile) {
                                                HStack({.spacing = 4}, [def, picked] {
                                                    if (def->symbol) {
                                                        Image({.systemName = def->symbol})
                                                            .font(Font::Caption)
                                                            .foregroundStyle(picked ? ShapeStyle(Color::White)
                                                                                    : ShapeStyle::Secondary);
                                                    }
                                                    Text(def->shortLabel)
                                                        .font(Font::system(11.5, Font::Weight::Medium))
                                                        .lineLimit(1)
                                                        .foregroundStyle(picked ? ShapeStyle(Color::White)
                                                                                : ShapeStyle::Primary);
                                                });
                                            } else {
                                                VStack({.alignment = HorizontalAlignment::Center, .spacing = 6},
                                                    [def, picked, isCur] {
                                                        ZStack([def, picked, isCur] {
                                                            if (def->symbol) {
                                                                Image({.systemName = def->symbol})
                                                                    .font(Font::Title3)
                                                                    .foregroundStyle(picked ? Color::White
                                                                                   : isCur  ? Color::Cyan
                                                                                            : Color::Accent);
                                                            } else {
                                                                Text(def->shortLabel)
                                                                    .font(Font::system(11.0, Font::Weight::Semibold))
                                                                    .foregroundStyle(picked ? Color::White : Color::Accent);
                                                            }
                                                        })
                                                            .frame({.width = 30, .height = 30})
                                                            .background(picked ? Color::Accent.withOpacity(0.45)
                                                                      : isCur  ? Color::Cyan.withOpacity(0.18)
                                                                               : Color(1, 1, 1, 0.06),
                                                                RoundedRectangle{8});

                                                        Text(def->name)
                                                            .font(Font::Caption)
                                                            .lineLimit(1)
                                                            .foregroundStyle(picked ? ShapeStyle(Color::White)
                                                                                    : ShapeStyle::Primary);
                                                    })
                                                    .padding(EdgeInsets{.top = 6, .leading = 6, .bottom = 6, .trailing = 6});
                                            }
                                            RoundedRectangle{rad}.strokeBorder(tileBorder, picked ? 1.75f : 1.0f);
                                        });
                                    })
                                    .contentShape(RoundedRectangle{rad})
                                    .help(std::format("{} (0x{:04X})", def->name, code))
                                    .onClick([m, code] { m->pickAction(code); });
                            }
                        });
                    }
                });
            }).padding(EdgeInsets{.top = 14, .leading = 16, .bottom = 16, .trailing = 16});
        })
            .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
            .background(ShapeStyle::Quinary, RoundedRectangle{12});
    }
};

} // namespace mg75::ui
