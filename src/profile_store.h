#pragma once

// Local profiles: %APPDATA%\mg75-pro\profiles\<name>.json, automatic backups in profiles\backups,
// and the app-side names of the four onboard slots in %APPDATA%\mg75-pro\profile-slots.txt
// (the firmware stores no names). Strings are UTF-8; functions return "" or an error to show.

#include "profile.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace mg75 {

struct StoredProfile {
    std::string name;
    bool backup = false;
    std::string savedAt;
    ProfileData data;
    std::string error; // set when the file could not be read; `data` is then meaningless
};

std::string profileFolder(); // created if missing

std::vector<StoredProfile> loadStoredProfiles(); // by name; backups newest first
std::string cleanProfileName(const std::string& raw);
// `wanted`, or "wanted 2", "wanted 3"... when a profile (or backup) already has that name.
std::string freeProfileName(const std::string& wanted, bool backup = false);

std::string saveStoredProfile(const std::string& name, bool backup, const ProfileData& data);
std::string renameStoredProfile(const std::string& from, bool fromBackup, const std::string& to);
std::string deleteStoredProfile(const std::string& name, bool backup);

// Saves a slot's contents before it is overwritten. Skips the file when a stored profile already
// holds exactly the same settings; `nameOut` is the one that does.
std::string backUpSlot(int slot, const ProfileData& data, std::string& nameOut);

std::string importProfileFile(const std::string& path, std::string& nameOut);
std::string exportProfileFile(const std::string& path, const ProfileData& data);

// What each slot held when it was last read, in profiles\slots: reading another slot switches the
// keyboard to it, so the app shows this copy instead. Empty = never read.
using SlotCopies = std::array<std::optional<ProfileData>, slotCount>;
SlotCopies loadSlotCopies();
std::string saveSlotCopy(int slot, const ProfileData& data);

using SlotNames = std::array<std::string, slotCount>;
SlotNames loadSlotNames();
void saveSlotNames(const SlotNames& names);

} // namespace mg75
