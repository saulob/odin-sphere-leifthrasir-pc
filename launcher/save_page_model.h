// What the Saves page shows and does, as plain data and functions. No window needed.
#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "save_backup.h"
#include "save_data.h"
#include "save_discovery.h"
#include "save_error.h"
#include "save_import.h"

namespace osl {

// "CUSA05083 / SAVEDATA00 (USA)", the region in the launcher's language.
std::string SaveIdentity(const DiscoveredSave& save);

struct SaveGuards {
    bool game_active = false; // the game is starting, or another copy of the program is running
};
enum class SaveAction { kBackup, kExport, kImport, kRestore };

struct ActionState {
    bool enabled = false;
    const char* reason = ""; // English; empty when enabled
};
ActionState ActionStateFor(SaveAction action, const DiscoveredSave* save, const SaveGuards& guards);

struct SaveOpResult {
    SaveError error = SaveError::kNone;
    std::optional<BackupInfo> backup;

    bool ok() const { return error == SaveError::kNone; }
    bool stale() const { return error == SaveError::kDestinationChanged; } // reload before trying again
};

SaveOpResult BackupSave(const DiscoveredSave& save, const std::filesystem::path& backup_folder, const SaveGuards& guards);

struct ExportPlan {
    std::filesystem::path destination;
    bool exists = false;       // replacing it needs the player's confirmation
    const char* refused = "";  // English; empty when it can be exported there
};
// A destination inside the savedata folder is refused: it would replace a save without its backup.
ExportPlan PlanExport(const DiscoveredSave& save, const std::filesystem::path& folder, const std::filesystem::path& user_dir);
SaveOpResult ExportSave(const DiscoveredSave& save, const ExportPlan& plan, const SaveGuards& guards);

enum class ImportMode { kSave, kBackup };

struct ImportPlan {
    ImportMode mode = ImportMode::kSave;
    ImportResult inspected;
    std::filesystem::path destination;
    std::string destination_identity;
    bool replaces = false;     // false when the destination has no save yet
    bool other_region = false; // the source names another Title ID than the destination
    std::optional<BackupInfo> backup;
    const char* refused = "";  // English; empty when it can be imported
};
// Nothing is written.
ImportPlan PlanImport(const std::filesystem::path& source, const DiscoveredSave& destination, ImportMode mode);
ImportPlan PlanBackupImport(const BackupInfo& backup, const DiscoveredSave& destination);

// The destination is backed up, then replaced; it must still be as the page loaded it. Only the save file is written:
// the destination keeps its own metadata, and nothing beside the source is copied.
SaveOpResult CommitImportPlan(const ImportPlan& plan, const DiscoveredSave& destination,
                              const std::filesystem::path& backup_folder, const SaveGuards& guards);
// Only a backup of this very save, still in the backup folder. Any other one goes through PlanBackupImport.
SaveOpResult RestoreToSave(const BackupInfo& backup, const DiscoveredSave& destination,
                           const std::filesystem::path& backup_folder, const SaveGuards& guards);

// One line for the launcher's log: outcomes only, never paths or save data.
std::string DescribeImportAttempt(const ImportPlan& plan);

// Chooser filters as (English name, patterns), the first one the default. Windows matches without regard to case,
// zenity and kdialog do not.
enum class ChooserPlatform { kWindows, kLinux };
std::vector<std::pair<std::string, std::string>> ImportChooserFilters(ImportMode mode, ChooserPlatform platform);
std::vector<std::string> ImportChooserExtensions(ImportMode mode);

struct BackupRow {
    BackupInfo info;
    std::string when; // "(2)", "(3)"... when repeated
    std::string size;
    std::string region; // "" when unknown
    bool of_save = false; // of the selected save: restored; any other is imported
};
enum class BackupFilter { kAllRegions, kCurrentSave, kUsa, kJapan, kEurope, kAsia, kUnknownRegion };
const char* BackupFilterText(BackupFilter filter); // English; drawn through Tr
std::string BackupRegion(const BackupInfo& backup);
std::string BackupTimeText(const BackupInfo& backup); // "" when unknown
// All regions and Current save, then the regions some backup has.
std::vector<BackupFilter> BackupFilterChoices(std::span<const BackupInfo> backups);

struct BackupListing {
    std::vector<BackupRow> shown;
    size_t total = 0;
};
BackupListing ListBackupRows(std::span<const BackupInfo> backups, const DiscoveredSave& save, BackupFilter filter);

} // namespace osl
