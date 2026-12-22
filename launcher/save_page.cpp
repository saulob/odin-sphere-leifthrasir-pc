#include "save_page.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <system_error>
#include <utility>

#include <imgui.h>

#include "file_browser.h"
#include "localization/ui_text.h"
#include "page_margin.h"
#include "trg/launcher.h"
#include "utf8.h"

namespace osl {
namespace {

constexpr const char* kMiddleDot = " \xC2\xB7 ";
constexpr double kStatusSeconds = 8.0;
constexpr double kOtherCopyCheckSeconds = 2.0;

constexpr char kImportSaveHelp[] =
    "Brings a decrypted OS2SAVEFILE00.DAT of any region into the selected save: a PS4 save, a save of this port or a decrypted "
    "PS Vita save. Choose the file, a ZIP of it or its folder. You confirm before anything is replaced, and the selected save is "
    "backed up first.";
constexpr char kImportPs3Help[] =
    "Not available yet. The format of PS3 and RPCS3 saves has not been validated, so the launcher does not convert them.";
constexpr char kVitaNote[] =
    "The Classic mode data of PS Vita saves uses the layout of this version. Refined mode progress of a PS Vita save has not been "
    "verified.";
constexpr char kOtherRegionNote[] =
    "This save comes from another region. Only the save file is imported; the selected region keeps its own save information.";

std::string OrUnknown(const std::string& text) { return text.empty() ? std::string(Tr("Unknown")) : std::string(Tr(text)); }

void WarnText(trg::Ui& ui, const std::string& text) {
    ui.EndRows();
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

const char* PlatformText(SavePlatform platform) {
    switch (platform) {
    case SavePlatform::kPs4: return "PS4 or this port";
    case SavePlatform::kVita: return "PS Vita";
    case SavePlatform::kPs3: return "PS3";
    case SavePlatform::kUnknown: break;
    }
    return "Unknown origin";
}

const char* SourceTypeText(const ImportPlan& plan) {
    switch (plan.inspected.source) {
    case ImportSource::kSaveFile: return plan.mode == ImportMode::kBackup ? "Backup file" : "Save file";
    case ImportSource::kFolder: return "Folder";
    case ImportSource::kZip: return "ZIP archive";
    case ImportSource::kRar: return "RAR archive";
    }
    return "Save file";
}

std::string SourceName(const ImportPlan& plan) {
    const std::filesystem::path& file = plan.inspected.file;
    const bool named_by_folder = plan.mode == ImportMode::kSave && file.filename() == kSaveFileName && file.parent_path().has_filename();
    return Utf8(named_by_folder ? file.parent_path().filename() / file.filename() : file.filename());
}

// "Europe · CUSA05262", as far as anything says where a save came from.
std::string OriginText(const std::string& region, const std::string& title_id) {
    if (region.empty() && title_id.empty()) return Tr("Unknown origin");
    std::string text = region.empty() ? Tr("Unknown region") : Tr(region.c_str());
    if (!title_id.empty()) text += kMiddleDot + title_id;
    return text;
}

std::string BackupOrigin(const BackupRow& row) {
    std::string text = OriginText(row.region, row.info.title_id);
    if (row.of_save) text += kMiddleDot + std::string(Tr("This save"));
    if (row.info.meta_state == BackupMeta::kMissing) text += kMiddleDot + std::string(Tr("No backup information"));
    if (row.info.meta_state == BackupMeta::kInvalid) text += kMiddleDot + std::string(Tr("Unreadable backup information"));
    return text;
}

std::string SlotText(const SaveContents& contents) {
    return TrValue("Refined " + std::to_string(contents.refined_slots) + " of " + std::to_string(kRefinedSlotCount) + ", Classic " +
                   std::to_string(contents.classic_slots) + " of " + std::to_string(kClassicSlotCount));
}

std::string WithDetail(const char* message, SaveError error) {
    return std::string(Tr(message)) + " (" + Tr(SaveErrorText(error)) + ")";
}

std::string SaveChoiceText(const DiscoveredSave& save) {
    std::string text = SaveIdentity(save);
    if (!save.exists) text += kMiddleDot + std::string(Tr("No save yet"));
    else if (!save.model.valid()) text += kMiddleDot + std::string(Tr("Invalid"));
    return text;
}

enum class BackupClick { kNone, kUse, kDelete };

// Two lines of one height for every row, so the list can be clipped to the rows in view.
BackupClick DrawBackupRow(const BackupRow& row, int index, bool can_use, float button, float spacing) {
    BackupClick click = BackupClick::kNone;
    ImGui::PushID(index);
    const float start = ImGui::GetCursorPosX(), top = ImGui::GetCursorPosY();
    const float buttons = start + ImGui::GetContentRegionAvail().x - button - button - spacing;
    ImGui::BeginGroup();
    ImGui::TextUnformatted(row.when.c_str());
    ImGui::SameLine(std::max(start, buttons - spacing - ImGui::CalcTextSize(row.size.c_str()).x));
    ImGui::TextUnformatted(row.size.c_str());
    ImGui::TextDisabled("%s", BackupOrigin(row).c_str());
    ImGui::EndGroup();
    const float height = ImGui::GetItemRectSize().y;
    ImGui::SameLine(buttons);
    ImGui::SetCursorPosY(top + std::max(0.0f, std::floor((height - ImGui::GetFrameHeight()) / 2)));
    ImGui::BeginDisabled(!can_use);
    if (ImGui::Button(Tr(row.of_save ? "Restore..." : "Import..."), ImVec2(button, 0))) click = BackupClick::kUse;
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, spacing);
    if (ImGui::Button(Tr("Delete..."), ImVec2(button, 0))) click = BackupClick::kDelete;
    ImGui::PopID();
    return click;
}

void DrawDivider(ImU32 color) {
    const ImVec2 next = ImGui::GetCursorScreenPos();
    const float y = std::floor(next.y - (ImGui::GetFrameHeightWithSpacing() - ImGui::GetFrameHeight()) / 2);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(next.x, y), ImVec2(next.x + ImGui::GetContentRegionAvail().x, y + 1.0f), color);
}

// Outlines everything drawn while it lives.
class PreviewOutline {
public:
    explicit PreviewOutline(trg::Ui& ui) : ui_(ui) {
        ui_.EndRows();
        ImGui::BeginGroup();
    }
    ~PreviewOutline() {
        ui_.EndRows();
        ImGui::EndGroup();
        const float pad = 4.0f * ui_.scale();
        ImGui::GetWindowDrawList()->AddRect(ImVec2(ImGui::GetItemRectMin().x - pad, ImGui::GetItemRectMin().y - pad),
                                            ImVec2(ImGui::GetItemRectMax().x + pad, ImGui::GetItemRectMax().y + pad),
                                            trg::Col(ui_.theme().accent), 4.0f * ui_.scale(), 0, 2.0f * ui_.scale());
    }
    PreviewOutline(const PreviewOutline&) = delete;
    PreviewOutline& operator=(const PreviewOutline&) = delete;

private:
    trg::Ui& ui_;
};

} // namespace

SavePage::SavePage(std::filesystem::path user_dir, SavePageHooks hooks) : user_dir_(std::move(user_dir)), hooks_(std::move(hooks)) {}

void SavePage::Refresh() {
    saves_ = DiscoverSaves(user_dir_, hooks_.installed_title());
    backups_ = ListBackups(BackupFolder(user_dir_));
    filter_choices_ = BackupFilterChoices(backups_);
    Select(ChooseSave(saves_, chosen_file_));
}

void SavePage::ReloadBackups() {
    backups_ = ListBackups(BackupFolder(user_dir_));
    filter_choices_ = BackupFilterChoices(backups_);
    RebuildBackups();
}

void SavePage::RebuildBackups() {
    if (std::find(filter_choices_.begin(), filter_choices_.end(), filter_) == filter_choices_.end()) filter_ = BackupFilter::kAllRegions;
    const DiscoveredSave* save = Selected();
    listing_ = save ? ListBackupRows(backups_, *save, filter_) : BackupListing{};
}

void SavePage::Select(int index) {
    selected_ = index;
    pending_export_.reset();
    pending_import_.reset();
    pending_backup_.reset();
    const DiscoveredSave* save = Selected();
    contents_ = save && save->model.valid() ? DescribeContents(save->model.bytes()) : SaveContents{};
    RebuildBackups();
}

const DiscoveredSave* SavePage::Selected() const {
    return selected_ >= 0 && selected_ < int(saves_.size()) ? &saves_[size_t(selected_)] : nullptr;
}

SaveGuards SavePage::Guards() {
    if (const double now = ImGui::GetTime(); other_copy_checked_ < 0.0 || now - other_copy_checked_ >= kOtherCopyCheckSeconds) {
        other_copy_ = hooks_.other_copy_running();
        other_copy_checked_ = now;
    }
    return {hooks_.play_starting() || other_copy_};
}

SaveGuards SavePage::FreshGuards() {
    other_copy_checked_ = -1.0;
    return Guards();
}

void SavePage::PreviewImport(ImportPlan plan) {
    pending_export_.reset();
    pending_import_ = std::move(plan);
    scroll_to_preview_ = true;
    hooks_.log(DescribeImportAttempt(*pending_import_));
}

// After an operation that may have replaced the save. The page is read again on the next frame: this one still draws
// from the lists.
void SavePage::Finish(trg::Ui& ui, const SaveOpResult& result, const char* done, const char* failed) {
    pending_import_.reset();
    reload_ = true;
    ui.SetStatus(result.ok() ? std::string(Tr(done)) : WithDetail(failed, result.error), kStatusSeconds);
}

void SavePage::Draw(trg::Ui& ui) {
    const bool entered = activation_.Entered(ImGui::GetFrameCount());
    if (std::exchange(reload_, false) || entered) Refresh();
    if (!pending_status_.empty()) ui.SetStatus(std::exchange(pending_status_, std::string()), kStatusSeconds);
    DrawSelector(ui);
    const DiscoveredSave* save = Selected();
    if (!save) return;
    DrawOverview(ui, *save);
    DrawManagement(ui, *save);
    DrawBackups(ui, *save);
    ui.Heading("Details");
    ui.Info("File", Utf8(save->file).c_str());
    ui.Info("Backup folder", Utf8(BackupFolder(user_dir_)).c_str());
    ui.EndRows();
}

void SavePage::DrawSelector(trg::Ui& ui) {
    ui.Row("Selected save", "The saves of every supported region. Import and restore write to the one selected here; choosing one never changes it.");
    const DiscoveredSave* current = Selected();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##save_choice", current ? SaveChoiceText(*current).c_str() : "")) {
        for (int i = 0; i < int(saves_.size()); ++i) {
            ImGui::PushID(i);
            const bool chosen = i == selected_;
            if (ImGui::Selectable(SaveChoiceText(saves_[size_t(i)]).c_str(), chosen) && !chosen) {
                chosen_file_ = saves_[size_t(i)].file;
                Select(i);
            }
            if (chosen) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
}

void SavePage::DrawOverview(trg::Ui& ui, const DiscoveredSave& save) {
    const std::string identity = SaveIdentity(save);
    const char* owner = save.current ? "This is the save of the installed game." : "This is not the save of the installed game.";
    if (!save.exists) {
        ui.StatusCard(trg::Status::kAttention, (std::string(Tr("No save yet")) + kMiddleDot + identity).c_str(),
                      Tr("Play this version and save, or import a save below."));
        return;
    }
    const bool valid = save.model.valid();
    ui.StatusCard(valid ? trg::Status::kReady : trg::Status::kAttention,
                  (std::string(Tr(valid ? "Valid save" : "This save cannot be used")) + kMiddleDot + identity).c_str(),
                  Tr(valid ? owner : "It is shown for reference only: nothing on this page will back it up or replace it."));
    ui.Heading("Overview");
    ui.InfoGrid({{"Region", Tr(save.region)},
                 {"Title ID", save.title_id},
                 {"Save folder", save.dir_name},
                 {"Status", Tr(SaveStatusText(save.model.status()))},
                 {"CRC", Tr(CrcStatusText(save.model.status()))},
                 {"Slots in use", valid ? SlotText(contents_) : std::string(Tr("Unknown"))},
                 {"Modified", save.modified},
                 {"File size", FormatSize(save.size)}});
}

void SavePage::DrawManagement(trg::Ui& ui, const DiscoveredSave& save) {
    const SaveGuards guards = Guards();
    const ActionState backup = ActionStateFor(SaveAction::kBackup, &save, guards);
    const ActionState exporting = ActionStateFor(SaveAction::kExport, &save, guards);
    const ActionState importing = ActionStateFor(SaveAction::kImport, &save, guards);
    ui.Heading("Save Management");
    ImGui::BeginDisabled(!backup.enabled);
    if (ui.ButtonRow("Create backup", "Copies this save into the backup folder. The save is not changed.", "Create backup")) {
        const SaveOpResult result = BackupSave(save, BackupFolder(user_dir_), FreshGuards());
        ReloadBackups();
        ui.SetStatus(result.ok() ? std::string(Tr("Backup created.")) : WithDetail("Could not create the backup.", result.error), kStatusSeconds);
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!exporting.enabled);
    if (ui.ButtonRow("Export PS4 save", "Copies this OS2SAVEFILE00.DAT, byte for byte, into a folder you choose.", "Export PS4 save...")) {
        hooks_.choose(SavePick::kExportFolder);
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!importing.enabled);
    DrawImportMenu(ui, ui.ButtonRow("Import PS4 save", kImportSaveHelp, "Import PS4 save..."));
    ImGui::EndDisabled();
    ImGui::BeginDisabled();
    ui.ButtonRow("Import PS3 save", kImportPs3Help, "Not available yet");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!importing.enabled);
    if (ui.ButtonRow("Import backup", "Imports a backup file of any supported region, from the backup folder or anywhere else.", "Import backup...")) {
        hooks_.choose(SavePick::kImportBackup);
    }
    ImGui::EndDisabled();
    if (ui.ButtonRow("Backups", "Where the backups of every save are kept.", "Open backup folder")) {
        std::error_code ec;
        std::filesystem::create_directories(BackupFolder(user_dir_), ec);
        hooks_.open_folder(BackupFolder(user_dir_));
    }
    if (save.exists) {
        if (ui.ButtonRow("Save files", "The folder of the selected save.", "Open save folder")) hooks_.open_folder(save.folder);
    }
    if (*importing.reason) WarnText(ui, Tr(importing.reason));
    DrawExportConfirm(ui, save);
    DrawImportPreview(ui, save);
}

void SavePage::DrawImportMenu(trg::Ui& ui, bool open) {
    constexpr char kPopup[] = "save_import_source";
    const ImVec2 button_min = ImGui::GetItemRectMin(), button_max = ImGui::GetItemRectMax();
    if (open) ImGui::OpenPopup(kPopup);
    ImGui::SetNextWindowPos(ImVec2(button_min.x, button_max.y + 4.0f * ui.scale()), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(button_max.x - button_min.x, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::BeginPopup(kPopup)) return;
    std::optional<SavePick> chosen;
    if (ImGui::Selectable(Tr("Save file or ZIP archive..."))) chosen = SavePick::kImportFile;
    ImGui::SetItemDefaultFocus();
    if (ImGui::Selectable(Tr("Folder of a save..."))) chosen = SavePick::kImportFolder;
    ImGui::EndPopup();
    if (chosen) hooks_.choose(*chosen);
}

void SavePage::Picked(SavePick pick, const std::filesystem::path& path) {
    const DiscoveredSave* save = Selected();
    if (path.empty() || !save) return;
    const SaveAction action = pick == SavePick::kExportFolder ? SaveAction::kExport : SaveAction::kImport;
    const SaveGuards guards = FreshGuards();
    if (const ActionState state = ActionStateFor(action, save, guards); !state.enabled) {
        pending_status_ = Tr(state.reason);
        return;
    }
    if (pick != SavePick::kExportFolder) {
        PreviewImport(PlanImport(path, *save, pick == SavePick::kImportBackup ? ImportMode::kBackup : ImportMode::kSave));
        return;
    }
    pending_import_.reset();
    const ExportPlan plan = PlanExport(*save, path, user_dir_);
    if (*plan.refused) {
        pending_status_ = Tr(plan.refused);
    } else if (plan.exists) {
        pending_export_ = plan;
    } else {
        const SaveOpResult result = ExportSave(*save, plan, guards);
        pending_status_ = result.ok() ? std::string(Tr("Save exported.")) : WithDetail("Could not export the save.", result.error);
    }
}

void SavePage::DrawExportConfirm(trg::Ui& ui, const DiscoveredSave& save) {
    if (!pending_export_) return;
    ui.Heading("Export PS4 save");
    const std::string question = std::string(Tr("The chosen folder already has an OS2SAVEFILE00.DAT. Replace it with a copy of this save?")) +
                                 "\n\n" + Utf8(pending_export_->destination);
    if (ui.ConfirmRow("Replace existing file", "The file in the chosen folder is replaced; the selected save is not changed.",
                      "Replace file...", question.c_str(), "Replace", "Cancel")) {
        const SaveOpResult result = ExportSave(save, *pending_export_, FreshGuards());
        pending_export_.reset();
        ui.SetStatus(result.ok() ? std::string(Tr("Save exported.")) : WithDetail("Could not export the save.", result.error), kStatusSeconds);
        return;
    }
    if (ui.ButtonRow("Cancel export", nullptr, "Cancel")) pending_export_.reset();
}

void SavePage::DrawImportPreview(trg::Ui& ui, const DiscoveredSave& save) {
    if (!pending_import_) return;
    const PreviewOutline outline(ui);
    const ImportPlan& plan = *pending_import_;
    const ImportResult& found = plan.inspected;
    const bool backup = plan.mode == ImportMode::kBackup;
    const bool blocked = *plan.refused;
    ui.Heading(backup ? "Import backup" : "Import PS4 save");
    if (std::exchange(scroll_to_preview_, false)) ImGui::SetScrollHereY(0.0f);

    const std::string source = SourceName(plan);
    const std::string origin = OriginText(found.region, found.title_id);
    std::vector<std::pair<std::string, std::string>> rows = {
        {"Source", source}, {"Source type", Tr(SourceTypeText(plan))}, {"Platform", Tr(PlatformText(found.platform))}, {"Origin", origin}};
    if (plan.backup) rows.push_back({"Backup time", OrUnknown(BackupTimeText(*plan.backup))});
    if (found.valid()) {
        rows.push_back({"Save status", Tr("Supported")});
        rows.push_back({"Slots in use", SlotText(found.contents)});
    }
    rows.push_back({"Destination", plan.destination_identity});
    rows.push_back({"Current save", Tr(plan.replaces ? "Replaced after a backup" : "None; a new save is created")});
    ui.InfoGrid(rows);
    if (blocked) {
        WarnText(ui, Tr(plan.refused));
        ui.Help("The selected save was left unchanged.");
        if (ui.ButtonRow("Dismiss", nullptr, "Dismiss")) pending_import_.reset();
        return;
    }
    if (found.platform == SavePlatform::kVita) WarnText(ui, Tr(kVitaNote));
    if (plan.other_region) WarnText(ui, Tr(kOtherRegionNote));

    const std::string question = std::string(Tr(plan.replaces ? "Replace the selected save?" : "Create a save from this source?")) + "\n\n" +
                                 Tr("Source") + ": " + source + "\n" + Tr("Origin") + ": " + origin + "\n" + Tr("Destination") + ": " +
                                 plan.destination_identity +
                                 (plan.replaces ? "\n\n" + std::string(Tr("The selected save is backed up first.")) : std::string());
    ImGui::BeginDisabled(!ActionStateFor(SaveAction::kImport, &save, Guards()).enabled);
    const bool confirmed =
        plan.replaces ? ui.ConfirmRow("Replace the selected save", "Your current save is backed up before it is replaced.",
                                      "Import and replace...", question.c_str(), "Import", "Cancel")
                      : ui.ConfirmRow("Create the save", "This region has no save yet, so nothing is replaced.", "Import...",
                                      question.c_str(), "Import", "Cancel");
    ImGui::EndDisabled();
    if (confirmed) {
        const bool replaced = plan.replaces;
        const SaveOpResult result = CommitImportPlan(plan, save, BackupFolder(user_dir_), FreshGuards());
        hooks_.log(result.ok() ? std::string("commit result=imported") : std::string("commit result=failed reason=") + SaveErrorText(result.error));
        Finish(ui, result, replaced ? "Save imported. The previous save was backed up." : "Save imported.", "Import failed.");
        return;
    }
    if (ui.ButtonRow("Cancel import", nullptr, "Cancel")) pending_import_.reset();
}

void SavePage::DrawBackups(trg::Ui& ui, const DiscoveredSave& save) {
    ui.Heading("Backup list");
    if (listing_.total == 0) {
        ui.Help("No backups yet. The launcher also makes one before it replaces a save.");
        return;
    }
    const std::string count = TrValue("Showing " + std::to_string(listing_.shown.size()) + " of " + std::to_string(listing_.total) + " backups");
    ui.Row("Show", count.c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##backup_filter", Tr(BackupFilterText(filter_)))) {
        for (const BackupFilter choice : filter_choices_) {
            const bool chosen = choice == filter_;
            if (ImGui::Selectable(Tr(BackupFilterText(choice)), chosen) && !chosen) {
                filter_ = choice;
                RebuildBackups();
            }
            if (chosen) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ui.EndRows();
    if (listing_.shown.empty()) {
        ui.Help("No backups match this filter.");
        return;
    }

    constexpr float kVisibleRows = 4.5f;
    const float scale = ui.scale();
    const float gap = ImGui::GetFrameHeightWithSpacing() - ImGui::GetFrameHeight();
    const float row_height = 2 * ImGui::GetTextLineHeight() + 2 * gap;
    const float height = std::min(float(listing_.shown.size()), kVisibleRows) * row_height + 12.0f * scale;
    const bool allowed = ActionStateFor(SaveAction::kRestore, &save, Guards()).enabled;
    std::optional<PendingBackup> clicked;
    if (ImGui::BeginChild("##backup_list", ImVec2(-std::floor(trg::layout::kContentPadding * scale), height), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_AlwaysVerticalScrollbar)) {
        KeepClearOfScrollbar(std::floor(trg::layout::kContentPadding * scale));
        ImGuiListClipper clipper;
        clipper.Begin(int(listing_.shown.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const BackupRow& row = listing_.shown[size_t(i)];
                if (i > 0) DrawDivider(trg::Col(ui.theme().border_row));
                const BackupClick click = DrawBackupRow(row, i, allowed, 104.0f * scale, 8.0f * scale);
                if (click != BackupClick::kNone) clicked = PendingBackup{row, click == BackupClick::kDelete};
            }
        }
    }
    ImGui::EndChild();
    if (clicked && !clicked->remove && !clicked->row.of_save) {
        PreviewImport(PlanBackupImport(clicked->row.info, save));
    } else if (clicked) {
        pending_backup_ = std::move(clicked);
        open_backup_popup_ = true;
    }
    DrawBackupConfirm(ui, save);
}

void SavePage::DrawBackupConfirm(trg::Ui& ui, const DiscoveredSave& save) {
    constexpr char kPopup[] = "##backup_confirm";
    if (std::exchange(open_backup_popup_, false)) ImGui::OpenPopup(kPopup);
    if (!pending_backup_) return;
    if (!ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings)) {
        pending_backup_.reset();
        return;
    }
    const PendingBackup& pending = *pending_backup_;
    const std::string origin = OriginText(pending.row.region, pending.row.info.title_id);
    const std::string question =
        pending.remove
            ? std::string(Tr("Delete this backup permanently?")) + "\n\n" + pending.row.when + "\n" + origin
            : std::string(Tr("Restore this backup?")) + "\n\n" + Tr("Backup") + ": " + pending.row.when + "\n" + Tr("Origin") + ": " + origin +
                  "\n" + Tr("Destination") + ": " + SaveIdentity(save) +
                  (save.exists ? "\n\n" + std::string(Tr("The selected save is backed up first.")) : std::string());
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    ImGui::TextUnformatted(question.c_str());
    ImGui::PopFont();
    const ImVec2 button(150.0f * ui.scale(), 0.0f);
    ImGui::Dummy(ImVec2(320.0f * ui.scale(), 6.0f * ui.scale()));
    const bool confirmed = ui.AccentButton(pending.remove ? "Delete backup" : "Restore", button);
    ImGui::SameLine();
    const bool cancelled = ImGui::Button(Tr("Cancel"), button) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (confirmed || cancelled) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (!confirmed) {
        if (cancelled) pending_backup_.reset();
        return;
    }
    const PendingBackup done = *std::exchange(pending_backup_, std::nullopt);
    if (done.remove) {
        const SaveError error = DeleteListedBackup(done.row.info, BackupFolder(user_dir_));
        ReloadBackups();
        ui.SetStatus(error == SaveError::kNone ? std::string(Tr("Backup deleted.")) : WithDetail("Could not delete the backup.", error), kStatusSeconds);
        return;
    }
    const bool replaced = save.exists;
    const SaveOpResult result = RestoreToSave(done.row.info, save, BackupFolder(user_dir_), FreshGuards());
    hooks_.log(result.ok() ? std::string("restore result=restored") : std::string("restore result=failed reason=") + SaveErrorText(result.error));
    Finish(ui, result, replaced ? "Backup restored. The previous save was backed up." : "Backup restored.", "Restore failed.");
}

} // namespace osl
