// The launcher's Saves page: the saves of every supported build, their backups, export, import and restore. Selecting
// never writes; every replacement is confirmed and backs the save up first.
#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "page_activation.h"
#include "save_page_model.h"

namespace trg {
class Ui;
}

namespace osl {

enum class SavePick { kImportFile, kImportFolder, kImportBackup, kExportFolder };

struct SavePageHooks {
    // Opens a chooser; the chosen path comes back through SavePage::Picked, now or on a later frame.
    std::function<void(SavePick)> choose;
    std::function<void(const std::filesystem::path&)> open_folder;
    std::function<bool()> play_starting;
    std::function<bool()> other_copy_running;
    std::function<std::string()> installed_title;
    std::function<void(const std::string&)> log;
};

class SavePage {
public:
    SavePage(std::filesystem::path user_dir, SavePageHooks hooks);

    void Draw(trg::Ui& ui);
    void Picked(SavePick pick, const std::filesystem::path& path);

private:
    struct PendingBackup {
        BackupRow row;
        bool remove = false;
    };

    void Refresh();
    void ReloadBackups();
    void RebuildBackups();
    void Select(int index);
    const DiscoveredSave* Selected() const;
    SaveGuards Guards();
    SaveGuards FreshGuards();
    void PreviewImport(ImportPlan plan);
    void Finish(trg::Ui& ui, const SaveOpResult& result, const char* done, const char* failed);

    void DrawSelector(trg::Ui& ui);
    void DrawOverview(trg::Ui& ui, const DiscoveredSave& save);
    void DrawManagement(trg::Ui& ui, const DiscoveredSave& save);
    void DrawImportMenu(trg::Ui& ui, bool open);
    void DrawExportConfirm(trg::Ui& ui, const DiscoveredSave& save);
    void DrawImportPreview(trg::Ui& ui, const DiscoveredSave& save);
    void DrawBackups(trg::Ui& ui, const DiscoveredSave& save);
    void DrawBackupConfirm(trg::Ui& ui, const DiscoveredSave& save);

    std::filesystem::path user_dir_;
    SavePageHooks hooks_;
    PageActivation activation_;
    bool reload_ = false;
    std::filesystem::path chosen_file_;
    std::vector<DiscoveredSave> saves_;
    int selected_ = -1;
    SaveContents contents_;
    std::vector<BackupInfo> backups_;
    BackupFilter filter_ = BackupFilter::kAllRegions;
    std::vector<BackupFilter> filter_choices_;
    BackupListing listing_;
    bool other_copy_ = false;
    double other_copy_checked_ = -1.0;
    std::optional<ExportPlan> pending_export_;
    std::optional<ImportPlan> pending_import_;
    std::optional<PendingBackup> pending_backup_;
    bool open_backup_popup_ = false;
    bool scroll_to_preview_ = false;
    std::string pending_status_;
};

} // namespace osl
