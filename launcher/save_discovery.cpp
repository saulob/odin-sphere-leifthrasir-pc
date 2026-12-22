#include "save_discovery.h"

#include <algorithm>
#include <system_error>

#include "save_backup.h"
#include "utf8.h"

namespace fs = std::filesystem;

namespace osl {
namespace {

constexpr SaveTitle kTitles[] = {
    {"CUSA05083", "USA"},
    {"CUSA01290", "Japan"},
    {"CUSA05262", "Europe"},
    {"CUSA03873", "Asia/Hong Kong"},
};

constexpr std::string_view kDefaultUser = "1"; // the user src/runtime_services.c signs in
constexpr std::string_view kDefaultFolder = "SAVEDATA00";

std::vector<fs::path> Folders(const fs::path& parent) {
    std::vector<fs::path> folders;
    std::error_code ec;
    for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code type_ec;
        if (it->is_directory(type_ec)) folders.push_back(it->path());
    }
    std::sort(folders.begin(), folders.end());
    return folders;
}

DiscoveredSave PlaceOf(const SaveTitle& title, const fs::path& folder, std::string_view installed_title) {
    DiscoveredSave save;
    save.folder = folder;
    save.file = folder / kSaveFileName;
    save.title_id = title.title_id;
    save.dir_name = Utf8(folder.filename());
    save.region = title.region;
    save.current = title.title_id == installed_title;
    return save;
}

} // namespace

std::span<const SaveTitle> SaveTitles() { return kTitles; }

const SaveTitle* FindSaveTitle(std::string_view title_id) {
    for (const SaveTitle& title : kTitles) {
        if (title.title_id == title_id) return &title;
    }
    return nullptr;
}

std::vector<DiscoveredSave> DiscoverSaves(const fs::path& user_dir, std::string_view installed_title) {
    const fs::path root = user_dir / kSavedataFolder;
    const std::vector<fs::path> users = Folders(root);
    std::vector<DiscoveredSave> saves;
    for (const SaveTitle& title : kTitles) {
        const size_t before = saves.size();
        for (const fs::path& user : users) {
            for (const fs::path& folder : Folders(user / title.title_id)) {
                std::error_code ec;
                if (!fs::is_regular_file(folder / kSaveFileName, ec)) continue;
                DiscoveredSave save = PlaceOf(title, folder, installed_title);
                save.exists = true;
                save.size = fs::file_size(save.file, ec);
                const fs::file_time_type time = fs::last_write_time(save.file, ec);
                if (!ec) save.modified = FileTimeText(time);
                save.model = SaveModel::FromFile(save.file);
                saves.push_back(std::move(save));
            }
        }
        if (saves.size() == before) {
            saves.push_back(PlaceOf(title, root / kDefaultUser / title.title_id / kDefaultFolder, installed_title));
        }
    }
    std::stable_partition(saves.begin(), saves.end(), [](const DiscoveredSave& save) { return save.current; });
    return saves;
}

int ChooseSave(std::span<const DiscoveredSave> saves, const fs::path& preferred) {
    const auto first = [&](const auto& matches) {
        const auto found = std::find_if(saves.begin(), saves.end(), matches);
        return found == saves.end() ? -1 : int(found - saves.begin());
    };
    if (!preferred.empty()) {
        if (const int at = first([&](const DiscoveredSave& save) { return save.file == preferred; }); at >= 0) return at;
    }
    if (const int at = first([](const DiscoveredSave& save) { return save.current && save.model.valid(); }); at >= 0) return at;
    if (const int at = first([](const DiscoveredSave& save) { return save.current; }); at >= 0) return at;
    if (const int at = first([](const DiscoveredSave& save) { return save.model.valid(); }); at >= 0) return at;
    return saves.empty() ? -1 : 0;
}

fs::path BackupFolder(const fs::path& user_dir) { return user_dir / "save_backups"; }

} // namespace osl
