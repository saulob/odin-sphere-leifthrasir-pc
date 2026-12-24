// The launcher's save backups: OS2SAVEFILE00_<time>_<title id>_<folder>.DAT with a small .meta file beside each one.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "save_error.h"

namespace osl {

// A backup is listed by its .DAT, so a missing or unreadable .meta never hides it.
enum class BackupMeta { kValid, kMissing, kInvalid };

struct BackupInfo {
    std::filesystem::path file;
    std::filesystem::path meta;  // empty when there is none
    std::string title_id;        // from a valid .meta, else from the launcher's own file name, else empty
    std::string dir_name;        // the same, for the savedata folder
    std::string original_path;
    std::string timestamp;       // "20261122-101010-123[_n]"; empty when unknown
    std::string modified;        // the file's own time, "2026-11-22 10:10:10"
    std::string sort_key;
    uintmax_t size = 0;
    BackupMeta meta_state = BackupMeta::kValid;
};

// The backup .DAT at `dat` and the .meta beside it, wherever it is; empty when it is not a regular file.
std::optional<BackupInfo> DescribeBackupFile(const std::filesystem::path& dat);

// Writes `bytes` as a new backup, read back before it counts. Never replaces a file.
std::optional<BackupInfo> CreateBackup(const std::filesystem::path& backup_folder, std::span<const uint8_t> bytes,
                                       const std::filesystem::path& original, std::string_view title_id,
                                       std::string_view dir_name);

// Every .DAT in the folder, newest first; no save is opened. Links are skipped.
std::vector<BackupInfo> ListBackups(const std::filesystem::path& backup_folder);

// True when the backup's valid .meta names this save.
bool BackupBelongsTo(const BackupInfo& backup, std::string_view title_id, std::string_view dir_name);

// Deletes the one backup chosen from the list, if it is still listed exactly as it was shown.
SaveError DeleteListedBackup(const BackupInfo& backup, const std::filesystem::path& backup_folder);

// "2026-11-22 10:10:10" for a file time.
std::string FileTimeText(std::filesystem::file_time_type time);

} // namespace osl
