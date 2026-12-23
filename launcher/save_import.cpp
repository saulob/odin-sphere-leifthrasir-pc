#include "save_import.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <system_error>

#include "save_backup.h"
#include "save_discovery.h"
#include "save_file_io.h"
#include "save_sfo.h"
#include "utf8.h"

namespace fs = std::filesystem;

namespace osl {
namespace {

constexpr size_t kMaxSfoBytes = 64u << 10;
constexpr size_t kMaxFolderVisits = 5000;
constexpr int kMaxFolderDepth = 4;
constexpr size_t kTitleIdLength = 9;
constexpr double kEncryptedEntropy = 7.5; // bits per byte; a decrypted save stays far below
constexpr std::string_view kVitaUsaTitle = "PCSE00899";

struct Candidate {
    fs::path file;
    std::string entry;
    std::string title_from_sfo;
    std::string title_from_path;
    bool has_sfo = false;
    bool has_vita_files = false;
    bool has_pfd = false;
    std::vector<uint8_t> bytes;
};

std::string Lower(std::string_view text) {
    std::string result(text);
    for (char& ch : result) ch = ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch;
    return result;
}

std::string LowerName(const fs::path& path) { return Lower(Utf8(path.filename())); }
const std::string& WantedName() {
    static const std::string name = Lower(kSaveFileName);
    return name;
}

// The Title ID a folder or file name starts with ("PCSE00899_SLOT0").
std::string TitleOfName(std::string_view name) {
    const std::string_view head = name.substr(0, kTitleIdLength);
    if (PlatformOfTitle(head) == SavePlatform::kUnknown) return {};
    const char next = name.size() > kTitleIdLength ? name[kTitleIdLength] : '\0';
    const bool longer = (next >= '0' && next <= '9') || (next >= 'A' && next <= 'Z') || (next >= 'a' && next <= 'z');
    return longer ? std::string() : std::string(head);
}

std::string TitleOfFolders(const fs::path& file) {
    fs::path folder = file.parent_path();
    for (int level = 0; level < kMaxFolderDepth && folder.has_filename(); ++level, folder = folder.parent_path()) {
        if (std::string title = TitleOfName(Utf8(folder.filename())); !title.empty()) return title;
    }
    return {};
}

// What the files kept beside a save say about where it comes from. `name` is lower-case.
void NoteSibling(Candidate& candidate, const std::string& name, const std::function<std::vector<uint8_t>()>& read) {
    if (name == "sealedkey" || name == "sdslot.dat") candidate.has_vita_files = true;
    if (name == "param.pfd") candidate.has_pfd = true;
    if (name != "param.sfo") return;
    candidate.has_sfo = true;
    const std::optional<SfoInfo> sfo = ParseParamSfo(read());
    if (sfo && candidate.title_from_sfo.empty()) candidate.title_from_sfo = TitleIdOfSfo(*sfo);
}

ImportBlock CollectFile(const fs::path& file, std::vector<Candidate>& found) {
    Candidate candidate;
    candidate.file = file;
    switch (ReadFileLimited(file, kMaxSaveRead, candidate.bytes)) {
    case FileRead::kUnreadable: return ImportBlock::kUnreadable;
    case FileRead::kTooLarge: return ImportBlock::kTooLarge;
    case FileRead::kOk: break;
    }
    candidate.title_from_path = TitleOfFolders(file);
    const fs::path folder = file.parent_path();
    for (const fs::path& place : {folder, folder / "sce_sys"}) {
        std::error_code ec;
        for (fs::directory_iterator it(place, ec), end; !ec && it != end; it.increment(ec)) {
            NoteSibling(candidate, LowerName(it->path()), [&] {
                std::vector<uint8_t> bytes;
                ReadFileLimited(it->path(), kMaxSfoBytes, bytes);
                return bytes;
            });
        }
    }
    found.push_back(std::move(candidate));
    return ImportBlock::kNone;
}

ImportBlock CollectFolder(const fs::path& folder, std::vector<Candidate>& found, int& candidates) {
    std::vector<fs::path> files;
    std::error_code ec;
    size_t visited = 0;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (++visited > kMaxFolderVisits) return ImportBlock::kArchiveLimits;
        std::error_code type_ec;
        if (it.depth() >= kMaxFolderDepth) it.disable_recursion_pending();
        if (it->is_regular_file(type_ec) && LowerName(it->path()) == WantedName()) files.push_back(it->path());
    }
    if (files.empty()) {
        // A renamed save or a backup, when it is the only .DAT directly in the folder.
        ec.clear();
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code type_ec;
            if (it->is_regular_file(type_ec) && Lower(Utf8(it->path().extension())) == ".dat") files.push_back(it->path());
        }
        if (files.size() > 1) {
            candidates = int(files.size());
            return ImportBlock::kSeveralSaveFiles;
        }
    }
    candidates = int(files.size());
    for (const fs::path& file : files) {
        if (const ImportBlock block = CollectFile(file, found); block != ImportBlock::kNone) return block;
        if (found.size() < 2) continue;
        if (found.back().bytes != found.front().bytes) return ImportBlock::kAmbiguous;
        found.pop_back();
    }
    return ImportBlock::kNone;
}

ImportBlock BlockOfZip(ZipError error) {
    switch (error) {
    case ZipError::kNone: return ImportBlock::kNone;
    case ZipError::kUnsafePath: return ImportBlock::kArchiveUnsafe;
    case ZipError::kDuplicateName: return ImportBlock::kArchiveDuplicate;
    case ZipError::kTooLarge:
    case ZipError::kTooManyEntries: return ImportBlock::kArchiveLimits;
    case ZipError::kEncrypted: return ImportBlock::kArchiveEncrypted;
    default: return ImportBlock::kArchiveInvalid;
    }
}

ImportBlock CollectZip(const fs::path& archive, const ZipLimits& limits, std::vector<Candidate>& found, int& candidates) {
    std::vector<uint8_t> bytes;
    switch (ReadFileLimited(archive, limits.max_archive, bytes)) {
    case FileRead::kUnreadable: return ImportBlock::kUnreadable;
    case FileRead::kTooLarge: return ImportBlock::kArchiveLimits;
    case FileRead::kOk: break;
    }
    ZipReader zip(bytes, limits);
    if (const ZipError error = zip.Open(); error != ZipError::kNone) return BlockOfZip(error);

    const std::vector<ZipEntry>& entries = zip.entries();
    std::vector<size_t> saves, other_dats;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].directory) continue;
        const std::string name = Lower(entries[i].name.substr(entries[i].name.rfind('/') + 1));
        if (name == WantedName()) saves.push_back(i);
        else if (name.ends_with(".dat")) other_dats.push_back(i);
    }
    const bool renamed = saves.empty();
    if (renamed) saves = other_dats;
    candidates = int(saves.size());
    if (saves.empty()) return ImportBlock::kNoSave;
    const ZipEntry& chosen = entries[saves.front()];
    if (renamed && saves.size() > 1) return ImportBlock::kSeveralSaveFiles;
    for (const size_t index : saves) {
        if (entries[index].size != chosen.size || entries[index].crc != chosen.crc) return ImportBlock::kAmbiguous;
    }

    Candidate candidate;
    candidate.file = archive;
    candidate.entry = chosen.name;
    if (const ZipError error = zip.Extract(saves.front(), candidate.bytes); error != ZipError::kNone) return BlockOfZip(error);
    const std::string folder = Lower(chosen.name.substr(0, chosen.name.rfind('/') + 1));
    for (size_t i = 0; i < entries.size(); ++i) {
        const std::string path = Lower(entries[i].name);
        const std::string place = path.substr(0, path.rfind('/') + 1);
        if (entries[i].directory || (place != folder && place != folder + "sce_sys/")) continue;
        NoteSibling(candidate, path.substr(place.size()), [&] {
            std::vector<uint8_t> sfo;
            if (entries[i].size <= kMaxSfoBytes) zip.Extract(i, sfo);
            return sfo;
        });
    }
    for (size_t at = 0, slash; candidate.title_from_path.empty() && (slash = chosen.name.find('/', at)) != std::string::npos; at = slash + 1) {
        candidate.title_from_path = TitleOfName(std::string_view(chosen.name).substr(at, slash - at));
    }
    if (candidate.title_from_path.empty()) candidate.title_from_path = TitleOfName(Utf8(archive.stem()));
    found.push_back(std::move(candidate));
    return ImportBlock::kNone;
}

double Entropy(std::span<const uint8_t> bytes) {
    std::array<size_t, 256> counts{};
    for (const uint8_t byte : bytes) ++counts[byte];
    double entropy = 0.0;
    for (const size_t count : counts) {
        if (count == 0) continue;
        const double p = double(count) / double(bytes.size());
        entropy -= p * std::log2(p);
    }
    return entropy;
}

ImportBlock BlockOfStatus(SaveFileStatus status, std::span<const uint8_t> bytes) {
    switch (status) {
    case SaveFileStatus::kValid: return ImportBlock::kNone;
    case SaveFileStatus::kUnreadable: return ImportBlock::kUnreadable;
    case SaveFileStatus::kNotOdin: return Entropy(bytes) > kEncryptedEntropy ? ImportBlock::kEncrypted : ImportBlock::kNotOdin;
    case SaveFileStatus::kForeignByteOrder: return ImportBlock::kForeignByteOrder;
    case SaveFileStatus::kWrongSize: return ImportBlock::kWrongSize;
    case SaveFileStatus::kUnsupportedVersion: return ImportBlock::kUnsupportedVersion;
    case SaveFileStatus::kBadStructure: return ImportBlock::kBadStructure;
    case SaveFileStatus::kBadCrc: return ImportBlock::kBadCrc;
    }
    return ImportBlock::kNotOdin;
}

std::string RegionOfTitle(std::string_view title_id) {
    if (const SaveTitle* title = FindSaveTitle(title_id)) return std::string(title->region);
    return title_id == kVitaUsaTitle ? "USA" : "";
}

void Judge(ImportResult& result, Candidate& candidate, const SaveConverter& ps3) {
    result.file = candidate.file;
    result.entry = candidate.entry;
    result.has_param_sfo = candidate.has_sfo;
    result.size = candidate.bytes.size();
    result.title_id = !candidate.title_from_sfo.empty() ? candidate.title_from_sfo : candidate.title_from_path;
    if (result.title_id.empty() && result.source == ImportSource::kSaveFile) {
        if (const std::optional<BackupInfo> backup = DescribeBackupFile(candidate.file)) result.title_id = backup->title_id;
    }
    result.platform = PlatformOfTitle(result.title_id);
    if (result.platform == SavePlatform::kUnknown && candidate.has_pfd) result.platform = SavePlatform::kPs3;
    if (result.platform == SavePlatform::kUnknown && candidate.has_vita_files) result.platform = SavePlatform::kVita;
    result.region = RegionOfTitle(result.title_id);

    std::vector<uint8_t> bytes = std::move(candidate.bytes);
    if (result.platform == SavePlatform::kPs3) {
        std::optional<std::vector<uint8_t>> converted = ps3 ? ps3(bytes) : std::nullopt;
        if (!converted) {
            result.block = ImportBlock::kPs3NotSupported;
            return;
        }
        bytes = std::move(*converted);
        result.converted = true;
    }
    result.block = BlockOfStatus(InspectSave(bytes), bytes);
    if (result.block != ImportBlock::kNone) return;
    result.contents = DescribeContents(bytes);
    result.bytes = std::move(bytes);
}

ImportSource SourceOfFile(const fs::path& file) {
    constexpr std::string_view kRar("Rar!\x1a\x07", 6), kZip("PK\x03\x04", 4), kEmptyZip("PK\x05\x06", 4);
    char head[8] = {};
    std::FILE* in = nullptr;
#ifdef _WIN32
    in = _wfopen(file.c_str(), L"rb");
#else
    in = std::fopen(file.c_str(), "rb");
#endif
    if (!in) return ImportSource::kSaveFile;
    const std::string_view start(head, std::fread(head, 1, sizeof(head), in));
    std::fclose(in);
    if (start.starts_with(kRar)) return ImportSource::kRar;
    return start.starts_with(kZip) || start.starts_with(kEmptyZip) ? ImportSource::kZip : ImportSource::kSaveFile;
}

} // namespace

SavePlatform PlatformOfTitle(std::string_view title_id) {
    if (title_id.size() != kTitleIdLength) return SavePlatform::kUnknown;
    for (size_t i = 0; i < kTitleIdLength; ++i) {
        const bool fits = i < 4 ? title_id[i] >= 'A' && title_id[i] <= 'Z' : title_id[i] >= '0' && title_id[i] <= '9';
        if (!fits) return SavePlatform::kUnknown;
    }
    if (title_id.starts_with("CUSA")) return SavePlatform::kPs4;
    if (title_id.starts_with("PCS")) return SavePlatform::kVita;
    for (const std::string_view prefix : {"BL", "BC", "NP"}) {
        if (title_id.starts_with(prefix)) return SavePlatform::kPs3;
    }
    return SavePlatform::kUnknown;
}

const char* ImportBlockText(ImportBlock block) {
    switch (block) {
    case ImportBlock::kNone: return "";
    case ImportBlock::kUnreadable: return "The source could not be read.";
    case ImportBlock::kTooLarge: return "The file is too large to be an Odin Sphere Leifthrasir save.";
    case ImportBlock::kNoSave: return "No OS2SAVEFILE00.DAT was found. A PS4 or PS Vita save has to be decrypted before it can be imported.";
    case ImportBlock::kAmbiguous:
        return "More than one different OS2SAVEFILE00.DAT was found. Choose the folder or archive of a single save.";
    case ImportBlock::kSeveralSaveFiles:
        return "There is no OS2SAVEFILE00.DAT here, but there are several .DAT files. Choose the one file to import instead.";
    case ImportBlock::kRarArchive:
        return "RAR archives are not opened by the launcher. Extract it first, then import the extracted folder.";
    case ImportBlock::kArchiveInvalid: return "The archive could not be read as a ZIP file.";
    case ImportBlock::kArchiveUnsafe: return "The archive has an unsafe file path and was not opened.";
    case ImportBlock::kArchiveDuplicate: return "The archive names the same file more than once and was not opened.";
    case ImportBlock::kArchiveLimits: return "The archive or folder is too large, or holds too many files, to be a single save.";
    case ImportBlock::kArchiveEncrypted: return "The archive is password protected.";
    case ImportBlock::kPs3NotSupported:
        return "This is a PS3 save. PS3 and RPCS3 saves cannot be imported yet because their format has not been validated.";
    case ImportBlock::kEncrypted: return "This save is still encrypted. Export a decrypted OS2SAVEFILE00.DAT first.";
    case ImportBlock::kNotOdin: return "This is not an Odin Sphere Leifthrasir save.";
    case ImportBlock::kForeignByteOrder:
        return "This save uses another console's byte order, like the PS3. PS3 and RPCS3 saves cannot be imported yet because their "
               "format has not been validated.";
    case ImportBlock::kWrongSize: return "The save has the wrong size. It may be cut short or from an unsupported version of the game.";
    case ImportBlock::kUnsupportedVersion: return "This save version is not supported.";
    case ImportBlock::kBadStructure: return "The Classic mode data of this save is missing or of an unsupported version.";
    case ImportBlock::kBadCrc: return "The save is corrupt: its checksum does not match its contents.";
    }
    return "";
}

ImportResult InspectImport(const fs::path& source, const ImportOptions& options) {
    ImportResult result;
    result.file = source;
    std::vector<Candidate> found;
    std::error_code ec;
    if (fs::is_directory(source, ec)) {
        result.source = ImportSource::kFolder;
        result.block = CollectFolder(source, found, result.candidates);
    } else {
        result.source = SourceOfFile(source);
        switch (result.source) {
        case ImportSource::kRar: result.block = ImportBlock::kRarArchive; break;
        case ImportSource::kZip: result.block = CollectZip(source, options.zip, found, result.candidates); break;
        default:
            result.block = CollectFile(source, found);
            result.candidates = int(found.size());
        }
    }
    if (result.block != ImportBlock::kNone) return result;
    if (found.empty()) {
        result.block = ImportBlock::kNoSave;
        return result;
    }
    Judge(result, found.front(), options.ps3);
    return result;
}

} // namespace osl
