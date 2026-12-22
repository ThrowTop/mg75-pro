#pragma once

#include "app_model.h"
#include "aui.h"
#include "guide_view.h"

#include <format>
#include <string>

namespace mg75::ui {

namespace {

inline constexpr std::array<const char*, slotCount> slotSymbols = {
    "1.square.fill", "2.square.fill", "3.square.fill", "4.square.fill"};

template <class Trailing, class Body>
void profileCard(Mg75Model* m, const char* title, const std::string& subtitle, const Trailing& trailing, const Body& body,
    Doc doc = Doc::Profiles) {
    using namespace aui;
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
        HStack({.spacing = 8}, [&] {
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                HStack({.spacing = 4}, [&] {
                    Text(title).font(Font::Headline);
                    infoButton(m->guideLink(), doc);
                });
                Text(subtitle).font(Font::Caption).foregroundStyle(ShapeStyle::Secondary);
            });
            Spacer();
            trailing();
        }).padding(EdgeInsets{.top = 12, .leading = 16, .bottom = 12, .trailing = 16});
        Divider().padding(Edge::Set::Horizontal, 16);
        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 6}, [&] { body(); })
            .padding(EdgeInsets{.top = 12, .leading = 14, .bottom = 14, .trailing = 14});
    })
        .frame({.maxWidth = infinity, .alignment = Alignment::TopLeading})
        .background(ShapeStyle::Quinary, RoundedRectangle{12});
}

template <class Body> void profileRow(bool active, const Body& body) {
    using namespace aui;
    HStack({.spacing = 10}, [&] { body(); })
        .padding(EdgeInsets{.top = 8, .leading = 12, .bottom = 8, .trailing = 10})
        .frame({.maxWidth = infinity, .minHeight = 48})
        .background(active ? Color::Accent.withOpacity(0.18) : Color(0.14, 0.15, 0.18), RoundedRectangle{8})
        .overlay([active] {
            RoundedRectangle{8}.strokeBorder(active ? Color::Accent : Color(1, 1, 1, 0.08), active ? 1.5f : 1.0f);
        });
}

inline void renameField(Mg75Model* m) {
    using namespace aui;
    TextField("Name", Binding<std::string>(m->renameText))
        .frame({.minWidth = 160, .maxWidth = 320})
        .onSubmit([m] { m->commitRename(); });
    Button("Save", [m] { m->commitRename(); });
    Button("Cancel", [m] { m->renaming = RenameTarget{}; });
}

} // namespace

struct SlotRowView {
    struct Props {
        Mg75Model* model = nullptr;
        int slot = 0;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const int slot = props.slot;
        const bool active = m->profileIndex.get() == slot;
        const bool idle = m->profilesIdle();
        const auto name = m->slotNames.get()[static_cast<std::size_t>(slot)];
        const bool editing = m->renaming.get() == RenameTarget{RenameTarget::Slot, slot};
        const auto info = m->slotInfo[static_cast<std::size_t>(slot)].get();
        const bool empty = info.known && info.summary.empty();
        const std::string holds = !info.known ? "Not checked yet" : empty ? "Empty (factory settings)" : info.summary;

        profileRow(active, [&] {
            Image({.systemName = slotSymbols[static_cast<std::size_t>(slot)]})
                .font(Font::Title3)
                .foregroundStyle(active ? ShapeStyle(Color::Accent) : empty ? ShapeStyle::Tertiary : ShapeStyle::Secondary);
            if (editing) {
                renameField(m);
                Spacer();
                return;
            }
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                Text(name.empty() ? std::format("Profile {}", slot + 1) : name).lineLimit(1);
                Text(active ? "Active · " + holds : holds)
                    .font(Font::Caption)
                    .lineLimit(1)
                    .foregroundStyle(ShapeStyle::Secondary);
            });
            Spacer();
            if (!active)
                Button("Switch", [m, slot] { m->switchToSlot(slot); })
                    .disabled(!idle)
                    .help(std::format("Make P{} the active slot", slot + 1));
            Button("Save", [m, slot] { m->saveSlotAsProfile(slot); })
                .disabled(!idle)
                .help(std::format("Save P{} as a profile on this PC", slot + 1));
            Menu("Copy To", [m, slot] {
                for (int t = 0; t < slotCount; ++t)
                    if (t != slot)
                        Button(std::format("P{}", t + 1), [m, slot, t] { m->previewSlotCopy(slot, t); });
            }).disabled(!idle).fixedSize();
            Button("Rename", [m, slot] { m->beginRename({RenameTarget::Slot, slot}); });
        });
    }
};

// Fn+F1..F4 on every slot, so a new profile can always be switched away from.
struct ProfileKeysView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const bool on = m->settings.get().profileKeys;
        const bool idle = m->profilesIdle();
        std::string missing;
        for (int s = 0; s < slotCount; ++s)
            if (m->slotInfo[static_cast<std::size_t>(s)].get().missingKeys > 0)
                missing += std::format("{}P{}", missing.empty() ? "" : ", ", s + 1);
        const bool add = on && !missing.empty();
        HStack({.spacing = 10}, [&] {
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                Text("Fn+F1–F4 switch to P1–P4 in every profile");
                Text(add  ? "Not on " + missing + " yet"
                     : on ? std::string("Also added to profiles you create or apply. Keys with another Fn action are left alone")
                          : std::string("Adds them to all four slots and to new profiles. Keys with another Fn action are left alone"))
                    .font(Font::Caption)
                    .foregroundStyle(add ? ShapeStyle(Color::Orange) : ShapeStyle::Secondary);
            });
            Spacer();
            if (add)
                Button("Add Now", [m] { m->checkSlots(true); }).disabled(!idle);
            Toggle("Profile keys", Binding<bool>([m] { return m->settings.get().profileKeys; }, [m](bool v) { m->setProfileKeys(v); }))
                .toggleStyle(ToggleStyle::Switch)
                .labelsHidden()
                .disabled(!idle);
        }).padding(EdgeInsets{.top = 8, .leading = 12, .bottom = 2, .trailing = 10});
    }
};

struct StoredProfileRowView {
    struct Props {
        Mg75Model* model = nullptr;
        int index = 0;
        ProfileRow row;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const int i = props.index;
        const auto& row = props.row;
        const bool idle = m->profilesIdle();
        const bool ok = row.error.empty();
        const bool editing = m->renaming.get() == RenameTarget{RenameTarget::Stored, i};

        profileRow(false, [&] {
            Image({.systemName = row.backup ? Str("arrow.counterclockwise") : Str("bookmark.fill")})
                .foregroundStyle(ok ? ShapeStyle::Secondary : ShapeStyle(Color::Red));
            if (editing) {
                renameField(m);
                Spacer();
                return;
            }
            VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                Text(row.name).lineLimit(1);
                Text(ok ? row.summary : row.error)
                    .font(Font::Caption)
                    .lineLimit(1)
                    .foregroundStyle(ok ? ShapeStyle::Secondary : ShapeStyle(Color::Red));
            });
            Spacer();
            Menu(row.backup ? "Restore To" : "Apply To", [m, i] {
                for (int t = 0; t < slotCount; ++t)
                    Button(std::format("P{}", t + 1), [m, i, t] { m->previewStored(i, t); });
            }).disabled(!idle || !ok).fixedSize();
            const bool backup = row.backup;
            Menu("More", {.systemImage = "ellipsis"}, [m, i, backup, ok] {
                if (backup)
                    Button("Keep as Profile", [m, i] { m->keepBackup(i); });
                else
                    Button("Rename", [m, i] { m->beginRename({RenameTarget::Stored, i}); });
                if (ok) {
                    Button("Duplicate", [m, i] { m->duplicateProfile(i); });
                    Button("Export…", [m, i] { m->exportProfile(i); });
                }
                Divider();
                Button("Delete…", ButtonRole::Destructive, [m, i] { m->askDeleteProfile(i); });
            }).labelStyle(LabelStyle::IconOnly).fixedSize();
        });
    }
};

struct ProfilesSection {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto rows = m->profileRows.get();
        const bool idle = m->profilesIdle();
        int backups = 0;
        for (const auto& r : rows)
            backups += r.backup;

        profileCard(m, "On the Keyboard", "Four slots, stored in the keyboard and usable without this app",
            [&] {
                Button("Check Slots", [m] { m->checkSlots(false); })
                    .disabled(!idle)
                    .help("Reads what all four slots hold. The keyboard uses each one for about a second.");
            },
            [&] {
                for (int s = 0; s < slotCount; ++s)
                    View<SlotRowView>({m, s});
                View<ProfileKeysView>({m});
            });

        profileCard(
            m, "On This PC", "Applying one shows every change first and backs up the slot it replaces",
            [&] {
                Button("Import…", [m] { m->importingProfile = true; });
                Button("New", [m] { m->newDefaultProfile(); }).help(m->settings.get().profileKeys ? "New profile with factory settings and the Fn+F1–F4 profile keys"
                                                       : "New profile with factory settings");
                Button("Save Active Slot", [m] { m->saveSlotAsProfile(m->profileIndex.get()); })
                    .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                    .disabled(!idle);
            },
            [&] {
                if (backups == int(rows.size()))
                    Text("No profiles yet. Save the active slot to keep a copy of your setup.")
                        .font(Font::Callout)
                        .foregroundStyle(ShapeStyle::Secondary);
                for (int i = 0; i < int(rows.size()); ++i)
                    if (!rows[static_cast<std::size_t>(i)].backup)
                        View<StoredProfileRowView>({m, i, rows[static_cast<std::size_t>(i)]});
            });

        if (backups > 0)
            profileCard(m, "Backups", "Made automatically before a slot is overwritten, newest first", [] {}, [&] {
                for (int i = 0; i < int(rows.size()); ++i)
                    if (rows[static_cast<std::size_t>(i)].backup)
                        View<StoredProfileRowView>({m, i, rows[static_cast<std::size_t>(i)]});
            });
    }
};

// What applying will change, before anything is written.
struct ApplyPreviewSheet {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto p = m->applyPreview.get();
        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 12}, [&] {
            Text(std::format("Apply {} to P{}?", p.source, p.slot + 1)).font(Font::Title3).bold();
            Text(p.target).font(Font::Callout).foregroundStyle(ShapeStyle::Secondary);
            for (const auto& w : p.warnings)
                Text(w).font(Font::Callout).foregroundStyle(Color::Orange);
            Divider();
            ScrollView([&] {
                VStack({.alignment = HorizontalAlignment::Leading, .spacing = 8}, [&] {
                    for (const auto& c : p.changes)
                        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 1}, [&] {
                            Text(c.what).bold();
                            Text(c.detail).font(Font::Callout).foregroundStyle(ShapeStyle::Secondary);
                        }).frame({.maxWidth = infinity, .alignment = Alignment::Leading});
                }).padding(EdgeInsets{.trailing = 12});
            }).frame({.height = std::min(360.0f, 24.0f + 46.0f * float(p.changes.size()))});
            Divider();
            HStack({.spacing = 10}, [&] {
                Text("The slot is backed up first. Takes about 10 seconds.")
                    .font(Font::Caption)
                    .foregroundStyle(ShapeStyle::Secondary);
                Spacer();
                Button("Cancel", ButtonRole::Cancel, [m] { m->showingApplyPreview = false; });
                Button("Apply", [m] { m->applyPreviewed(); })
                    .buttonStyle(PrimitiveButtonStyle::BorderedProminent)
                    .keyboardShortcut(KeyboardShortcut::DefaultAction);
            });
        })
            .padding(20)
            .frame({.width = 580});
    }
};

} // namespace mg75::ui
