#include "save_page_model.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <system_error>

#include "file_browser.h"
#include "localization/ui_text.h"
#include "save_file_io.h"

namespace fs = std::filesystem;

namespace osl {
namespace {

constexpr BackupFilter kRegionFilters[] = {BackupFilter::kUsa, BackupFilter::kJapan, BackupFilter::kEurope, BackupFilter::kAsia};

bool SameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::exists(a, ec) && fs::exists(b, ec) && fs::equivalent(a, b, ec);
}

bool Inside(const fs::path& path, const fs::path& folder) {
    std::error_code ec;
    const fs::path child = fs::weakly_canonical(path, ec);
    if (ec) return true;
    const fs::path parent = fs::weakly_canonical(folder, ec);
    if (ec) return true;
    for (fs::path at = child; !at.empty(); at = at.parent_path()) {
        if (at == parent || SameFile(at, parent)) return true;
        if (at == at.parent_path()) break;
    }
    return false;
}

bool BelongsTo(const BackupInfo& backup, const DiscoveredSave& save) {
    return BackupBelongsTo(backup, save.title_id, save.dir_name);
}

// The destination must be exactly what the page loaded, a save or none.
SaveError DestinationProblem(const DiscoveredSave& destination) {
    std::error_code ec;
    if (!destination.exists) {
        return fs::exists(fs::symlink_status(destination.file, ec)) ? SaveError::kDestinationChanged : SaveError::kNone;
    }
    if (!destination.model.valid()) return SaveError::kDestinationInvalid;
    std::vector<uint8_t> now;
    if (ReadFileLimited(destination.file, kMaxSaveRead, now) != FileRead::kOk ||
        !std::ranges::equal(now, destination.model.bytes())) {
        return SaveError::kDestinationChanged;
    }
    return SaveError::kNone;
}

// Creates the folders a new save needs and takes the ones it made away again unless the save was written: the game
// takes an empty savedata folder for a save.
class NewFolders {
public:
    explicit NewFolders(const fs::path& folder) {
        std::error_code ec;
        for (fs::path at = folder; !at.empty() && !fs::exists(at, ec) && at != at.parent_path(); at = at.parent_path()) made_.push_back(at);
        fs::create_directories(folder, ec);
    }
    ~NewFolders() {
        std::error_code ec;
        if (!keep_) {
            for (const fs::path& folder : made_) fs::remove(folder, ec);
        }
    }
    NewFolders(const NewFolders&) = delete;
    NewFolders& operator=(const NewFolders&) = delete;
    void Keep() { keep_ = true; }

private:
    std::vector<fs::path> made_; // the deepest first
    bool keep_ = false;
};

SaveError WriteSave(const fs::path& target, std::span<const uint8_t> bytes) {
    switch (ReplaceFileContents(target, bytes)) {
    case FileReplace::kOk: return SaveError::kNone;
    case FileReplace::kWriteFailed: return SaveError::kWriteFailed;
    case FileReplace::kReplaceFailed: return SaveError::kReplaceFailed;
    }
    return SaveError::kWriteFailed;
}

SaveOpResult ReplaceSave(const DiscoveredSave& destination, std::span<const uint8_t> bytes, const fs::path& backup_folder) {
    SaveOpResult result;
    if (!ValidateSave(bytes)) {
        result.error = SaveError::kSourceRefused;
        return result;
    }
    if (result.error = DestinationProblem(destination); !result.ok()) return result;
    if (destination.exists) {
        result.backup = CreateBackup(backup_folder, destination.model.bytes(), destination.file, destination.title_id, destination.dir_name);
        if (!result.backup) {
            result.error = SaveError::kBackupFailed;
            return result;
        }
    }
    NewFolders folders(destination.folder);
    if (result.error = WriteSave(destination.file, bytes); !result.ok()) return result;
    folders.Keep();
    if (std::ranges::equal(SaveModel::FromFile(destination.file).bytes(), bytes)) return result;
    if (destination.exists) WriteSave(destination.file, destination.model.bytes());
    result.error = SaveError::kWriteFailed;
    return result;
}

const char* PlatformKey(SavePlatform platform) {
    switch (platform) {
    case SavePlatform::kPs4: return "ps4";
    case SavePlatform::kVita: return "vita";
    case SavePlatform::kPs3: return "ps3";
    case SavePlatform::kUnknown: break;
    }
    return "unknown";
}

const char* SourceKey(ImportSource source) {
    switch (source) {
    case ImportSource::kSaveFile: return "file";
    case ImportSource::kFolder: return "folder";
    case ImportSource::kZip: return "zip";
    case ImportSource::kRar: return "rar";
    }
    return "unknown";
}

} // namespace

const char* SaveErrorText(SaveError error) {
    switch (error) {
    case SaveError::kNone: return "";
    case SaveError::kGameActive: return "the game is starting, or another copy of it is open";
    case SaveError::kSaveInvalid: return "the save is no longer valid";
    case SaveError::kDestinationInvalid: return "the selected save is not valid";
    case SaveError::kDestinationChanged: return "the selected save changed on disk since it was loaded";
    case SaveError::kWrongDestination: return "the import was planned for another save";
    case SaveError::kSourceRefused: return "the source did not pass the checks";
    case SaveError::kBackupFailed: return "the selected save could not be backed up, so it was not replaced";
    case SaveError::kWriteFailed: return "the new file could not be written";
    case SaveError::kReplaceFailed: return "the file is in use or write protected";
    case SaveError::kExportRefused: return "the export destination was refused";
    case SaveError::kExportExists: return "the chosen folder now has a save";
    case SaveError::kBackupNotValid: return "the backup is not a valid save";
    case SaveError::kBackupOfOtherSave: return "this backup belongs to another save; import it instead";
    case SaveError::kBackupMissing: return "the backup is no longer in the backup folder";
    case SaveError::kBackupChanged: return "this backup changed since it was listed";
    case SaveError::kBackupIsLink: return "this backup is a link, not a file";
    case SaveError::kNotABackup: return "this is not a backup in the backup folder";
    case SaveError::kDeleteFailed: return "the backup file could not be deleted";
    case SaveError::kDeleteInfoFailed: return "the backup was deleted but its information file was not";
    }
    return "";
}

std::string SaveIdentity(const DiscoveredSave& save) {
    return save.title_id + " / " + save.dir_name + " (" + Tr(save.region) + ")";
}

ActionState ActionStateFor(SaveAction action, const DiscoveredSave* save, const SaveGuards& guards) {
    if (!save) return {false, "No save is selected."};
    if (guards.game_active) return {false, "The game is starting, or another copy of it is open. Close it before you change saves."};
    if (!save->exists) {
        const bool reads = action == SaveAction::kBackup || action == SaveAction::kExport;
        return {!reads, reads ? "There is no save here yet." : ""};
    }
    if (!save->model.valid()) {
        return {false, "This save is not valid, so it cannot be backed up, exported or replaced from here. "
                       "To import over it, move the file out of its save folder first."};
    }
    return {true, ""};
}

SaveOpResult BackupSave(const DiscoveredSave& save, const fs::path& backup_folder, const SaveGuards& guards) {
    SaveOpResult result;
    if (guards.game_active) {
        result.error = SaveError::kGameActive;
        return result;
    }
    const SaveModel now = SaveModel::FromFile(save.file);
    if (!now.valid()) {
        result.error = SaveError::kSaveInvalid;
        return result;
    }
    result.backup = CreateBackup(backup_folder, now.bytes(), save.file, save.title_id, save.dir_name);
    if (!result.backup) result.error = SaveError::kWriteFailed;
    return result;
}

ExportPlan PlanExport(const DiscoveredSave& save, const fs::path& folder, const fs::path& user_dir) {
    ExportPlan plan;
    std::error_code ec;
    if (folder.empty() || !fs::is_directory(folder, ec)) {
        plan.refused = "Choose an existing folder.";
        return plan;
    }
    plan.destination = folder / kSaveFileName;
    if (SameFile(plan.destination, save.file)) {
        plan.refused = "That is the selected save itself. Choose another folder.";
    } else if (Inside(folder, user_dir / kSavedataFolder)) {
        plan.refused = "Exporting into the launcher's savedata folder would replace a save without a backup. Use Import instead.";
    } else if (fs::is_directory(plan.destination, ec)) {
        plan.refused = "That folder holds a folder named OS2SAVEFILE00.DAT. Choose another folder.";
    }
    plan.exists = fs::exists(plan.destination, ec);
    return plan;
}

SaveOpResult ExportSave(const DiscoveredSave& save, const ExportPlan& plan, const SaveGuards& guards) {
    SaveOpResult result;
    std::error_code ec;
    const SaveModel now = SaveModel::FromFile(save.file);
    if (guards.game_active) result.error = SaveError::kGameActive;
    else if (*plan.refused || plan.destination.empty()) result.error = SaveError::kExportRefused;
    else if (!plan.exists && fs::exists(plan.destination, ec)) result.error = SaveError::kExportExists;
    else if (!now.valid()) result.error = SaveError::kSaveInvalid;
    else result.error = WriteSave(plan.destination, now.bytes());
    return result;
}

ImportPlan PlanImport(const fs::path& source, const DiscoveredSave& destination, ImportMode mode) {
    ImportPlan plan;
    plan.mode = mode;
    plan.inspected = InspectImport(source);
    plan.destination = destination.file;
    plan.destination_identity = SaveIdentity(destination);
    plan.replaces = destination.exists;
    plan.other_region = !plan.inspected.region.empty() && plan.inspected.region != destination.region;
    if (mode == ImportMode::kBackup && plan.inspected.source == ImportSource::kSaveFile) plan.backup = DescribeBackupFile(source);
    if (plan.inspected.block != ImportBlock::kNone) {
        plan.refused = ImportBlockText(plan.inspected.block);
    } else if (SameFile(plan.inspected.file, destination.file)) {
        plan.refused = "The source is the selected save itself.";
    } else if (destination.exists && std::ranges::equal(plan.inspected.bytes, destination.model.bytes())) {
        plan.refused = "The source is identical to the selected save.";
    }
    return plan;
}

ImportPlan PlanBackupImport(const BackupInfo& backup, const DiscoveredSave& destination) {
    ImportPlan plan = PlanImport(backup.file, destination, ImportMode::kBackup);
    plan.backup = backup;
    return plan;
}

SaveOpResult CommitImportPlan(const ImportPlan& plan, const DiscoveredSave& destination, const fs::path& backup_folder,
                              const SaveGuards& guards) {
    SaveOpResult result;
    if (guards.game_active) result.error = SaveError::kGameActive;
    else if (*plan.refused || !plan.inspected.valid()) result.error = SaveError::kSourceRefused;
    else if (plan.destination != destination.file) result.error = SaveError::kWrongDestination;
    if (!result.ok()) return result;
    return ReplaceSave(destination, plan.inspected.bytes, backup_folder);
}

SaveOpResult RestoreToSave(const BackupInfo& backup, const DiscoveredSave& destination, const fs::path& backup_folder,
                           const SaveGuards& guards) {
    SaveOpResult result;
    if (guards.game_active) {
        result.error = SaveError::kGameActive;
        return result;
    }
    if (!BelongsTo(backup, destination)) {
        result.error = SaveError::kBackupOfOtherSave;
        return result;
    }
    const std::vector<BackupInfo> listed = ListBackups(backup_folder);
    const bool still_listed = std::any_of(listed.begin(), listed.end(), [&](const BackupInfo& info) {
        return SameFile(info.file, backup.file) && BelongsTo(info, destination) && info.timestamp == backup.timestamp;
    });
    if (!still_listed) {
        result.error = SaveError::kBackupMissing;
        return result;
    }
    const SaveModel restored = SaveModel::FromFile(backup.file);
    if (!restored.valid()) {
        result.error = SaveError::kBackupNotValid;
        return result;
    }
    return ReplaceSave(destination, restored.bytes(), backup_folder);
}

std::string DescribeImportAttempt(const ImportPlan& plan) {
    const ImportResult& found = plan.inspected;
    std::string line = std::string("preview mode=") + (plan.mode == ImportMode::kBackup ? "backup" : "save");
    line += std::string(" source=") + SourceKey(found.source) + " candidates=" + std::to_string(found.candidates);
    line += std::string(" platform=") + PlatformKey(found.platform);
    line += " title_id=" + (found.title_id.empty() ? std::string("unknown") : found.title_id);
    line += " size=" + (found.size ? std::to_string(*found.size) : std::string("unknown"));
    line += std::string(" param_sfo=") + (found.has_param_sfo ? "present" : "absent");
    line += std::string(" destination=") + (plan.replaces ? "existing" : "new") + (plan.other_region ? " other_region" : "");
    if (*plan.refused) return line + " result=refused reason=" + plan.refused;
    line += " refined_slots=" + std::to_string(found.contents.refined_slots) + " classic_slots=" + std::to_string(found.contents.classic_slots);
    return line + " result=ready";
}

std::vector<std::pair<std::string, std::string>> ImportChooserFilters(ImportMode mode, ChooserPlatform platform) {
    const bool windows = platform == ChooserPlatform::kWindows;
    const std::string dat = windows ? "*.dat" : "*.[dD][aA][tT]";
    const std::string zip = windows ? "*.zip" : "*.[zZ][iI][pP]";
    if (mode == ImportMode::kBackup) return {{"Save backup (.DAT)", dat}};
    return {{"Odin Sphere Leifthrasir save (.DAT, ZIP)", dat + (windows ? ";" : " ") + zip}};
}

std::vector<std::string> ImportChooserExtensions(ImportMode mode) {
    if (mode == ImportMode::kBackup) return {".dat"};
    return {".dat", ".zip"};
}

const char* BackupFilterText(BackupFilter filter) {
    switch (filter) {
    case BackupFilter::kAllRegions: return "All regions";
    case BackupFilter::kCurrentSave: return "Current save";
    case BackupFilter::kUsa: return "USA";
    case BackupFilter::kJapan: return "Japan";
    case BackupFilter::kEurope: return "Europe";
    case BackupFilter::kAsia: return "Asia/Hong Kong";
    case BackupFilter::kUnknownRegion: return "Unknown region";
    }
    return "All regions";
}

std::string BackupRegion(const BackupInfo& backup) {
    const SaveTitle* title = FindSaveTitle(backup.title_id);
    return title ? std::string(title->region) : std::string();
}

std::string BackupTimeText(const BackupInfo& backup) {
    const std::string& t = backup.timestamp;
    if (t.size() < 15) return backup.modified;
    return t.substr(0, 4) + "-" + t.substr(4, 2) + "-" + t.substr(6, 2) + " " + t.substr(9, 2) + ":" + t.substr(11, 2) + ":" + t.substr(13, 2);
}

namespace {

bool Matches(const BackupInfo& backup, BackupFilter filter, const DiscoveredSave& save) {
    switch (filter) {
    case BackupFilter::kAllRegions: return true;
    case BackupFilter::kCurrentSave: return BelongsTo(backup, save);
    case BackupFilter::kUnknownRegion: return BackupRegion(backup).empty();
    default: return BackupRegion(backup) == BackupFilterText(filter);
    }
}

} // namespace

std::vector<BackupFilter> BackupFilterChoices(std::span<const BackupInfo> backups) {
    std::vector<BackupFilter> choices = {BackupFilter::kAllRegions, BackupFilter::kCurrentSave};
    const auto offer = [&](BackupFilter filter, std::string_view region) {
        const bool used = std::any_of(backups.begin(), backups.end(), [&](const BackupInfo& backup) { return BackupRegion(backup) == region; });
        if (used) choices.push_back(filter);
    };
    for (const BackupFilter filter : kRegionFilters) offer(filter, BackupFilterText(filter));
    offer(BackupFilter::kUnknownRegion, "");
    return choices;
}

BackupListing ListBackupRows(std::span<const BackupInfo> backups, const DiscoveredSave& save, BackupFilter filter) {
    BackupListing listing;
    listing.total = backups.size();
    std::map<std::string, int> seen;
    for (const BackupInfo& backup : backups) {
        if (!Matches(backup, filter, save)) continue;
        BackupRow row{backup, BackupTimeText(backup), FormatSize(backup.size), BackupRegion(backup), BelongsTo(backup, save)};
        if (row.when.empty()) row.when = Tr("Unknown");
        if (const int count = ++seen[row.when]; count > 1) row.when += " (" + std::to_string(count) + ")";
        listing.shown.push_back(std::move(row));
    }
    return listing;
}

} // namespace osl
