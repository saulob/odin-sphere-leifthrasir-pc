// The saves of the supported builds under <user>/savedata/<user id>/<title id>/<folder>/, the layout of
// src/runtime_savedata.c, and the places a supported build without a save yet would keep one.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "save_data.h"

namespace osl {

inline constexpr std::string_view kSavedataFolder = "savedata";

struct SaveTitle {
    std::string_view title_id;
    std::string_view region;
};
// One entry for each Title ID of SupportedBuilds; builds that share a Title ID share its saves.
std::span<const SaveTitle> SaveTitles();
const SaveTitle* FindSaveTitle(std::string_view title_id); // nullptr for any other title

struct DiscoveredSave {
    std::filesystem::path file;
    std::filesystem::path folder;
    std::string title_id;
    std::string dir_name;
    std::string region;
    bool exists = false; // false for a place that has no save file yet
    bool current = false; // of the installed build's title
    std::string modified; // "2026-11-22 10:10:10"
    uintmax_t size = 0;
    SaveModel model;
};

// Every save of a supported title, then one empty place for each supported title without any. The installed build's
// title comes first, then the order of SaveTitles.
std::vector<DiscoveredSave> DiscoverSaves(const std::filesystem::path& user_dir, std::string_view installed_title);

// Where to start: `preferred` when it is listed, else the installed title's first valid save, its first entry, or 0.
int ChooseSave(std::span<const DiscoveredSave> saves, const std::filesystem::path& preferred);

std::filesystem::path BackupFolder(const std::filesystem::path& user_dir);

} // namespace osl
