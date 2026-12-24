#include "save_backup.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <map>
#include <sstream>
#include <system_error>

#include "save_discovery.h"
#include "save_file_io.h"
#include "utf8.h"

namespace fs = std::filesystem;

namespace osl {
namespace {

constexpr std::string_view kNamePrefix = "OS2SAVEFILE00_";
constexpr size_t kStampLength = 19;
constexpr size_t kTitleLength = 9;
constexpr size_t kMaxNameField = 32;
constexpr size_t kMaxMetaBytes = 4096;
constexpr int kMaxNameAttempts = 100;

std::string LocalStamp(std::time_t time, int milliseconds) {
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &time);
#else
    localtime_r(&time, &tm);
#endif
    char seconds[24], stamp[32];
    std::strftime(seconds, sizeof(seconds), "%Y%m%d-%H%M%S", &tm);
    std::snprintf(stamp, sizeof(stamp), "%s-%03d", seconds, milliseconds);
    return stamp;
}

std::string StampNow() {
    const auto now = std::chrono::system_clock::now();
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    return LocalStamp(std::chrono::system_clock::to_time_t(now), int(milliseconds));
}

std::string StampOf(fs::file_time_type time) {
    // The two clocks are read one after the other; rounding hides the difference.
    const auto age = std::chrono::round<std::chrono::milliseconds>(fs::file_time_type::clock::now() - time);
    const auto system = std::chrono::round<std::chrono::milliseconds>(std::chrono::system_clock::now()) - age;
    return LocalStamp(std::chrono::system_clock::to_time_t(system), 0);
}

bool Digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
}

bool IsStamp(std::string_view text) {
    return text.size() == kStampLength && Digits(text.substr(0, 8)) && text[8] == '-' && Digits(text.substr(9, 6)) &&
           text[15] == '-' && Digits(text.substr(16, 3));
}

std::string StampText(std::string_view stamp) {
    if (!IsStamp(stamp.substr(0, kStampLength))) return {};
    const auto part = [&](size_t at, size_t length) { return std::string(stamp.substr(at, length)); };
    return part(0, 4) + "-" + part(4, 2) + "-" + part(6, 2) + " " + part(9, 2) + ":" + part(11, 2) + ":" + part(13, 2);
}

// Title ids and savedata folder names become part of a file name.
std::string NameToken(std::string_view text) {
    std::string token;
    for (const char ch : text.substr(0, kMaxNameField)) {
        const bool plain = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
        token += plain ? ch : '_';
    }
    return token.empty() ? std::string("unknown") : token;
}

bool IsNameToken(const std::string& text) { return !text.empty() && NameToken(text) == text; }

std::string Lower(std::string text) {
    for (char& ch : text) ch = ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch;
    return text;
}

bool HasExtension(const fs::path& path, std::string_view extension) { return Lower(Utf8(path.extension())) == extension; }
std::string LowerStem(const fs::path& path) { return Lower(Utf8(path.stem())); }

bool SamePath(const fs::path& a, const fs::path& b) {
    std::error_code first, second;
    const fs::path left = fs::weakly_canonical(a, first), right = fs::weakly_canonical(b, second);
    return !first && !second && left == right;
}

bool IsLink(const fs::path& path) {
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(path, ec));
}

struct NameParts {
    std::string timestamp, title_id, dir_name;
};

// What a file named by CreateBackup says; nothing for any other name.
std::optional<NameParts> ParseBackupName(const std::string& stem) {
    if (!stem.starts_with(kNamePrefix)) return std::nullopt;
    std::string_view rest = std::string_view(stem).substr(kNamePrefix.size());
    if (!IsStamp(rest.substr(0, kStampLength))) return std::nullopt;
    NameParts parts;
    parts.timestamp = rest.substr(0, kStampLength);
    rest.remove_prefix(kStampLength);
    if (const size_t next = rest.find('_', 1); next != std::string_view::npos && Digits(rest.substr(1, next - 1))) {
        parts.timestamp += rest.substr(0, next);
        rest.remove_prefix(next);
    }
    if (rest.size() < kTitleLength + 3 || rest[0] != '_' || rest[kTitleLength + 1] != '_') return std::nullopt;
    parts.title_id = rest.substr(1, kTitleLength);
    parts.dir_name = rest.substr(kTitleLength + 2);
    if (!FindSaveTitle(parts.title_id) || !IsNameToken(parts.dir_name)) return std::nullopt;
    return parts;
}

BackupMeta ReadMeta(const fs::path& meta, BackupInfo& info) {
    std::vector<uint8_t> bytes;
    if (IsLink(meta) || ReadFileLimited(meta, kMaxMetaBytes, bytes) != FileRead::kOk) return BackupMeta::kInvalid;
    std::istringstream lines(std::string(bytes.begin(), bytes.end()));
    for (std::string line; std::getline(lines, line);) {
        if (line.ends_with('\r')) line.pop_back();
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        if (key == "title_id") info.title_id = value;
        if (key == "data_slot") info.dir_name = value;
        if (key == "original_path") info.original_path = value;
        if (key == "timestamp" && value.size() <= kMaxNameField) info.timestamp = value;
    }
    return IsNameToken(info.title_id) && IsNameToken(info.dir_name) ? BackupMeta::kValid : BackupMeta::kInvalid;
}

std::string MetaText(const BackupInfo& info) {
    return "timestamp=" + info.timestamp + "\ntitle_id=" + info.title_id + "\ndata_slot=" + info.dir_name +
           "\noriginal_path=" + info.original_path + "\n";
}

BackupInfo Describe(const fs::path& dat, const fs::path& meta) {
    BackupInfo info;
    info.file = dat;
    info.meta = meta;
    info.meta_state = meta.empty() ? BackupMeta::kMissing : ReadMeta(meta, info);
    if (info.meta_state != BackupMeta::kValid) {
        const NameParts parts = ParseBackupName(Utf8(dat.stem())).value_or(NameParts{});
        info.title_id = parts.title_id;
        info.dir_name = parts.dir_name;
        info.timestamp = parts.timestamp;
        info.original_path.clear();
    }
    std::error_code ec;
    info.size = fs::file_size(dat, ec);
    if (ec) info.size = 0;
    const fs::file_time_type time = fs::last_write_time(dat, ec);
    const std::string stamp = ec ? std::string() : StampOf(time);
    info.modified = StampText(stamp);
    info.sort_key = info.timestamp.empty() ? stamp : info.timestamp;
    return info;
}

// The .meta files of a folder by exact and by lower-case stem, for a copy whose names changed case.
struct MetaFiles {
    std::map<std::string, fs::path> exact, folded;

    void Add(const fs::path& path) {
        exact.emplace(Utf8(path.stem()), path);
        folded.emplace(LowerStem(path), path);
    }
    fs::path Of(const fs::path& dat) const {
        if (const auto found = exact.find(Utf8(dat.stem())); found != exact.end()) return found->second;
        const auto found = folded.find(LowerStem(dat));
        return found == folded.end() ? fs::path() : found->second;
    }
};

} // namespace

std::string FileTimeText(fs::file_time_type time) { return StampText(StampOf(time)); }

std::optional<BackupInfo> DescribeBackupFile(const fs::path& dat) {
    std::error_code ec;
    if (IsLink(dat) || !fs::is_regular_file(dat, ec)) return std::nullopt;
    MetaFiles metas;
    for (fs::directory_iterator it(dat.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        if (HasExtension(it->path(), ".meta")) metas.Add(it->path());
    }
    return Describe(dat, metas.Of(dat));
}

bool BackupBelongsTo(const BackupInfo& backup, std::string_view title_id, std::string_view dir_name) {
    return backup.meta_state == BackupMeta::kValid && backup.title_id == title_id && backup.dir_name == dir_name;
}

std::optional<BackupInfo> CreateBackup(const fs::path& backup_folder, std::span<const uint8_t> bytes, const fs::path& original,
                                       std::string_view title_id, std::string_view dir_name) {
    std::error_code ec;
    fs::create_directories(backup_folder, ec);
    BackupInfo info;
    info.title_id = NameToken(title_id);
    info.dir_name = NameToken(dir_name);
    info.original_path = Utf8(original);
    info.size = bytes.size();
    const std::string stamp = StampNow();
    for (int attempt = 0; attempt < kMaxNameAttempts; ++attempt) {
        info.timestamp = attempt == 0 ? stamp : stamp + "_" + std::to_string(attempt);
        const std::string name = std::string(kNamePrefix) + info.timestamp + "_" + info.title_id + "_" + info.dir_name;
        info.file = backup_folder / (name + ".DAT");
        info.meta = backup_folder / (name + ".meta");
        if (fs::exists(info.file, ec) || fs::exists(info.meta, ec)) continue;
        if (!WriteNewFile(info.file, bytes)) return std::nullopt;
        const std::string meta = MetaText(info);
        if (!WriteNewFile(info.meta, {reinterpret_cast<const uint8_t*>(meta.data()), meta.size()})) {
            fs::remove(info.file, ec);
            return std::nullopt;
        }
        info.sort_key = info.timestamp;
        info.modified = StampText(info.timestamp);
        return info;
    }
    return std::nullopt;
}

std::vector<BackupInfo> ListBackups(const fs::path& backup_folder) {
    std::vector<fs::path> dats;
    MetaFiles metas;
    std::error_code ec;
    for (fs::directory_iterator it(backup_folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code type_ec;
        if (it->is_symlink(type_ec) || !it->is_regular_file(type_ec)) continue;
        if (HasExtension(it->path(), ".meta")) metas.Add(it->path());
        if (HasExtension(it->path(), ".dat")) dats.push_back(it->path());
    }
    std::vector<BackupInfo> backups;
    backups.reserve(dats.size());
    for (const fs::path& dat : dats) backups.push_back(Describe(dat, metas.Of(dat)));
    std::sort(backups.begin(), backups.end(), [](const BackupInfo& a, const BackupInfo& b) {
        return a.sort_key != b.sort_key ? a.sort_key > b.sort_key : a.file.filename() > b.file.filename();
    });
    return backups;
}

SaveError DeleteListedBackup(const BackupInfo& backup, const fs::path& backup_folder) {
    const bool has_meta = !backup.meta.empty();
    if (!HasExtension(backup.file, ".dat") || !SamePath(backup.file.parent_path(), backup_folder)) return SaveError::kNotABackup;
    if (has_meta && (!HasExtension(backup.meta, ".meta") || LowerStem(backup.meta) != LowerStem(backup.file) ||
                     !SamePath(backup.meta.parent_path(), backup_folder))) {
        return SaveError::kNotABackup;
    }
    if (IsLink(backup.file) || (has_meta && IsLink(backup.meta))) return SaveError::kBackupIsLink;
    for (const BackupInfo& listed : ListBackups(backup_folder)) {
        if (!SamePath(listed.file, backup.file)) continue;
        if (listed.title_id != backup.title_id || listed.dir_name != backup.dir_name || listed.timestamp != backup.timestamp ||
            listed.meta_state != backup.meta_state || listed.size != backup.size || listed.meta.empty() == has_meta) {
            return SaveError::kBackupChanged;
        }
        std::error_code ec;
        if (!fs::remove(listed.file, ec) || ec) return SaveError::kDeleteFailed;
        if (has_meta) fs::remove(listed.meta, ec);
        return ec ? SaveError::kDeleteInfoFailed : SaveError::kNone;
    }
    return SaveError::kBackupMissing;
}

} // namespace osl
