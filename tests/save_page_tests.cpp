// The Saves page's logic: discovery, checks, import, export, backups and restore, on synthetic saves in a temporary
// folder. Real saves are only read through temporary copies: OSL_SAVE_CORPUS (folders separated by ;), and the ones this
// checkout's own user folder has. No window, no game.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <zlib.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "file_browser.h"
#include "game_profile.h"
#include "options.h"
#include "save_page_model.h"
#include "save_file_io.h"
#include "save_sfo.h"
#include "save_zip.h"
#include "utf8.h"

namespace fs = std::filesystem;
using namespace osl;
using Bytes = std::vector<uint8_t>;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(condition)) {                                                    \
            ++g_failures;                                                      \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                      \
    } while (0)

constexpr const char* kUsa = "CUSA05083";
constexpr const char* kJapan = "CUSA01290";
constexpr const char* kEurope = "CUSA05262";
constexpr const char* kAsia = "CUSA03873";

void Put16(Bytes& out, size_t at, uint32_t value) {
    if (out.size() < at + 2) out.resize(at + 2);
    out[at] = uint8_t(value);
    out[at + 1] = uint8_t(value >> 8);
}

void Put32(Bytes& out, size_t at, uint32_t value) {
    Put16(out, at, value);
    Put16(out, at + 2, value >> 16);
}

void PutText(Bytes& out, size_t at, std::string_view text) {
    if (out.size() < at + text.size()) out.resize(at + text.size());
    std::copy(text.begin(), text.end(), out.begin() + ptrdiff_t(at));
}

// Not zlib's: the launcher's own checksum is checked against this one.
uint32_t ReferenceCrc(std::span<const uint8_t> bytes) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> made{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t value = i;
            for (int bit = 0; bit < 8; ++bit) value = value >> 1 ^ (value & 1 ? 0xEDB88320u : 0u);
            made[i] = value;
        }
        return made;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (const uint8_t byte : bytes) crc = crc >> 8 ^ table[(crc ^ byte) & 0xFF];
    return ~crc;
}

void Seal(Bytes& save) { Put32(save, 0, ReferenceCrc(std::span<const uint8_t>(save).subspan(4))); }

// A save with progress in the given number of slots; `seed` makes its contents its own.
Bytes MakeSave(uint8_t seed, int refined = 1, int classic = 1) {
    Bytes save(0x11A400);
    PutText(save, 0x04, "OSSD");
    Put32(save, 0x08, 43);
    PutText(save, 0x20404, "OSD2");
    Put32(save, 0x20408, 15);
    for (int slot = 0; slot < refined; ++slot) save[0x408 + size_t(slot) * 0x4914 + 0x100] = seed;
    for (int slot = 0; slot < 10; ++slot) {
        const size_t at = 0x20410 + size_t(slot) * 0x18610;
        std::fill_n(save.begin() + ptrdiff_t(at + 0x1000), 32, uint8_t(0xCC)); // the game leaves such bytes in empty slots
        if (slot < classic) save[at + 0x20] = seed;
    }
    save[0x30000] = seed;
    Seal(save);
    return save;
}

void WriteBytes(const fs::path& path, const Bytes& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

void WriteText(const fs::path& path, std::string_view text) { WriteBytes(path, Bytes(text.begin(), text.end())); }

Bytes ReadBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    Bytes bytes(in ? size_t(in.tellg()) : 0);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
    return bytes;
}

std::string ReadText(const fs::path& path) {
    const Bytes bytes = ReadBytes(path);
    std::string text(bytes.begin(), bytes.end());
    std::erase(text, '\r');
    return text;
}

fs::path SaveFolder(const fs::path& user, const char* title, const char* dir = "SAVEDATA00") {
    return user / "savedata" / "1" / title / dir;
}
fs::path SavePath(const fs::path& user, const char* title, const char* dir = "SAVEDATA00") {
    return SaveFolder(user, title, dir) / "OS2SAVEFILE00.DAT";
}

// Every file under a folder with its contents: two equal snapshots mean nothing changed.
std::map<std::string, Bytes> Snapshot(const fs::path& folder) {
    std::map<std::string, Bytes> files;
    if (!fs::exists(folder)) return files;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
        files[Utf8(entry.path().lexically_relative(folder)) + (entry.is_directory() ? "/" : "")] =
            entry.is_directory() ? Bytes{} : ReadBytes(entry.path());
    }
    return files;
}

DiscoveredSave Find(const fs::path& user, const char* title, const char* dir = "SAVEDATA00") {
    for (DiscoveredSave& save : DiscoverSaves(user, "")) {
        if (save.title_id == title && save.dir_name == dir) return save;
    }
    ++g_failures;
    std::printf("FAILED: no entry for %s\n", title);
    return {};
}

fs::path Fresh(const fs::path& base, const char* name) {
    const fs::path folder = base / name;
    fs::remove_all(folder);
    fs::create_directories(folder);
    return folder;
}

struct ZipItem {
    std::string name;
    Bytes data;
    bool deflate = true;
    uint16_t flags = 0;
    uint32_t claimed_size = 0; // 0: the real one
};

Bytes MakeZip(const std::vector<ZipItem>& items) {
    Bytes out, directory;
    for (const ZipItem& item : items) {
        const uint32_t crc = ReferenceCrc(item.data);
        Bytes body = item.data;
        if (item.deflate) {
            z_stream stream{};
            deflateInit2(&stream, Z_BEST_SPEED, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
            body.resize(deflateBound(&stream, uLong(item.data.size())));
            stream.next_in = const_cast<Bytef*>(item.data.data());
            stream.avail_in = uInt(item.data.size());
            stream.next_out = body.data();
            stream.avail_out = uInt(body.size());
            deflate(&stream, Z_FINISH);
            body.resize(stream.total_out);
            deflateEnd(&stream);
        }
        const uint32_t size = item.claimed_size ? item.claimed_size : uint32_t(item.data.size());
        const uint32_t offset = uint32_t(out.size());
        const auto common = [&](Bytes& to, size_t at) {
            Put16(to, at, item.flags);
            Put16(to, at + 2, item.deflate ? 8 : 0);
            Put32(to, at + 8, crc);
            Put32(to, at + 12, uint32_t(body.size()));
            Put32(to, at + 16, size);
            Put16(to, at + 20, uint32_t(item.name.size()));
            Put16(to, at + 22, 0);
        };
        const size_t local = out.size();
        Put32(out, local, 0x04034b50);
        Put16(out, local + 4, 20);
        common(out, local + 6);
        PutText(out, out.size(), item.name);
        out.insert(out.end(), body.begin(), body.end());
        const size_t central = directory.size();
        Put32(directory, central, 0x02014b50);
        Put16(directory, central + 4, 20);
        Put16(directory, central + 6, 20);
        common(directory, central + 8);
        directory.resize(central + 46);
        Put32(directory, central + 42, offset);
        PutText(directory, directory.size(), item.name);
    }
    const size_t start = out.size();
    out.insert(out.end(), directory.begin(), directory.end());
    const size_t end = out.size();
    out.resize(end + 22);
    Put32(out, end, 0x06054b50);
    Put16(out, end + 8, uint32_t(items.size()));
    Put16(out, end + 10, uint32_t(items.size()));
    Put32(out, end + 12, uint32_t(directory.size()));
    Put32(out, end + 16, uint32_t(start));
    return out;
}

Bytes MakeSfo(const std::map<std::string, std::string>& values) {
    Bytes keys, data, out;
    PutText(out, 0, std::string_view("\0PSF", 4));
    Put32(out, 4, 0x101);
    size_t entry = 20;
    for (const auto& [key, value] : values) {
        Put16(out, entry, uint32_t(keys.size()));
        Put16(out, entry + 2, 0x0204);
        Put32(out, entry + 4, uint32_t(value.size() + 1));
        Put32(out, entry + 8, uint32_t(value.size() + 1));
        Put32(out, entry + 12, uint32_t(data.size()));
        entry += 16;
        PutText(keys, keys.size(), key + '\0');
        PutText(data, data.size(), value + '\0');
    }
    Put32(out, 8, uint32_t(entry));
    Put32(out, 12, uint32_t(entry + keys.size()));
    Put32(out, 16, uint32_t(values.size()));
    out.insert(out.end(), keys.begin(), keys.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

void TestValidation() {
    const Bytes good = MakeSave(7, 2, 3);
    CHECK(InspectSave(good) == SaveFileStatus::kValid && ValidateSave(good));
    CHECK(SaveCrc32(good) == ReferenceCrc(std::span<const uint8_t>(good).subspan(4)));
    const SaveContents contents = DescribeContents(good);
    CHECK(contents.refined_slots == 2 && contents.classic_slots == 3);
    CHECK(DescribeContents(MakeSave(1, 0, 0)).refined_slots == 0 && DescribeContents(MakeSave(1, 0, 0)).classic_slots == 0);
    CHECK(DescribeContents(MakeSave(1, 5, 10)).refined_slots == 5 && DescribeContents(MakeSave(1, 5, 10)).classic_slots == 10);

    const auto broken = [&](const std::function<void(Bytes&)>& change, bool seal = true) {
        Bytes save = good;
        change(save);
        if (seal) Seal(save);
        return InspectSave(save);
    };
    CHECK(InspectSave({}) == SaveFileStatus::kUnreadable);
    CHECK(InspectSave(Bytes(8)) == SaveFileStatus::kNotOdin);
    CHECK(broken([](Bytes& s) { PutText(s, 4, "DCSD"); }) == SaveFileStatus::kNotOdin);
    CHECK(broken([](Bytes& s) { s.resize(s.size() - 1); }) == SaveFileStatus::kWrongSize);
    CHECK(broken([](Bytes& s) { s.resize(s.size() / 2); }) == SaveFileStatus::kWrongSize);
    CHECK(broken([](Bytes& s) { s.push_back(0); }) == SaveFileStatus::kWrongSize);
    for (const uint32_t version : {0u, 42u, 44u}) {
        CHECK(broken([&](Bytes& s) { Put32(s, 8, version); }) == SaveFileStatus::kUnsupportedVersion);
    }
    CHECK(broken([](Bytes& s) { PutText(s, 0x20404, "XXXX"); }) == SaveFileStatus::kBadStructure);
    for (const uint32_t version : {0u, 14u, 16u}) {
        CHECK(broken([&](Bytes& s) { Put32(s, 0x20408, version); }) == SaveFileStatus::kBadStructure);
    }
    CHECK(broken([](Bytes& s) { s[0x5000] ^= 1; }, false) == SaveFileStatus::kBadCrc);
    CHECK(broken([](Bytes& s) { s.back() ^= 1; }, false) == SaveFileStatus::kBadCrc);
    CHECK(broken([](Bytes& s) { s[0] ^= 1; }, false) == SaveFileStatus::kBadCrc);
    CHECK(broken([](Bytes& s) { PutText(s, 4, "DSSO"); }) == SaveFileStatus::kForeignByteOrder);
    CHECK(broken([](Bytes& s) { Put32(s, 8, 43u << 24); }) == SaveFileStatus::kForeignByteOrder);
    CHECK(broken([](Bytes& s) { Put32(s, 8, 43u << 24); s.resize(1000); }) == SaveFileStatus::kForeignByteOrder);
    for (int status = 0; status <= int(SaveFileStatus::kBadCrc); ++status) {
        CHECK(*SaveStatusText(SaveFileStatus(status)) && *CrcStatusText(SaveFileStatus(status)));
    }
}

void TestTitles() {
    std::set<std::string_view> supported, listed;
    for (const GameBuild& build : SupportedBuilds()) supported.insert(build.title_id);
    for (const SaveTitle& title : SaveTitles()) {
        listed.insert(title.title_id);
        CHECK(!title.region.empty() && FindSaveTitle(title.title_id) == &title);
    }
    CHECK(SupportedBuilds().size() == 8);
    CHECK(supported == listed);
    CHECK(SaveTitles().size() == supported.size());
    for (const GameBuild& a : SupportedBuilds()) {
        for (const GameBuild& b : SupportedBuilds()) {
            if (std::string_view(a.title_id) != b.title_id || std::string_view(a.region) == b.region) continue;
            CHECK(a.save_region && b.save_region && std::string_view(a.save_region) == b.save_region);
        }
    }
    for (const GameBuild& build : SupportedBuilds()) {
        const SaveTitle* title = FindSaveTitle(build.title_id);
        CHECK(title && (title->region == build.region || (std::string_view(build.title_id) == kAsia && title->region == "Asia/Hong Kong")));
    }
    CHECK(!FindSaveTitle("CUSA10454") && !FindSaveTitle(""));

    CHECK(PlatformOfTitle(kUsa) == SavePlatform::kPs4 && PlatformOfTitle("PCSE00899") == SavePlatform::kVita);
    CHECK(PlatformOfTitle("BLUS12345") == SavePlatform::kPs3 && PlatformOfTitle("NPEB12345") == SavePlatform::kPs3);
    for (const char* other : {"", "SAVEDATA0", "CUSA0508", "CUSA050831", "ABCD12345", "pcse00899"}) {
        CHECK(PlatformOfTitle(other) == SavePlatform::kUnknown);
    }
}

void TestDiscovery(const fs::path& base) {
    const fs::path user = Fresh(base, "discovery");
    std::vector<DiscoveredSave> saves = DiscoverSaves(user, kJapan);
    CHECK(saves.size() == 4 && saves.front().title_id == kJapan && saves.front().current);
    CHECK(std::none_of(saves.begin(), saves.end(), [](const DiscoveredSave& save) { return save.exists; }));
    CHECK(saves.front().file == SavePath(user, kJapan));
    CHECK(Snapshot(user).empty());

    WriteBytes(SavePath(user, kUsa), MakeSave(1));
    WriteBytes(SavePath(user, kUsa, "SAVEDATA01"), Bytes(100, 1));
    WriteBytes(SavePath(user, kEurope), MakeSave(2));
    WriteBytes(SavePath(user, "CUSA99999"), MakeSave(3));
    WriteBytes(SaveFolder(user, kAsia).parent_path() / "SAVEDATA00.sce_sys" / "param.bin", Bytes(1328));
    WriteBytes(SavePath(user, kEurope).string() + ".osl-tmp", MakeSave(9));
    const auto before = Snapshot(user);
    saves = DiscoverSaves(user, kEurope);
    CHECK(Snapshot(user) == before);
    CHECK(saves.size() == 5);
    CHECK(saves[0].title_id == kEurope && saves[0].current && saves[0].model.valid() && saves[0].region == "Europe");
    CHECK(saves[1].title_id == kUsa && saves[1].exists && saves[1].model.valid() && !saves[1].current);
    CHECK(saves[1].size == kSaveFileSize && saves[1].modified.size() == 19);
    CHECK(saves[2].dir_name == "SAVEDATA01" && saves[2].exists && !saves[2].model.valid());
    CHECK(saves[3].title_id == kJapan && !saves[3].exists && saves[4].title_id == kAsia && !saves[4].exists);
    CHECK(SaveIdentity(saves[0]) == "CUSA05262 / SAVEDATA00 (Europe)");
    CHECK(SaveIdentity(saves[4]) == "CUSA03873 / SAVEDATA00 (Asia/Hong Kong)");

    CHECK(ChooseSave(saves, {}) == 0);
    CHECK(ChooseSave(saves, SavePath(user, kJapan)) == 3);
    CHECK(ChooseSave(saves, "gone") == 0);
    CHECK(ChooseSave({}, {}) == -1);
    const std::vector<DiscoveredSave> none_installed = DiscoverSaves(user, "");
    CHECK(ChooseSave(none_installed, {}) == 0 && none_installed[0].title_id == kUsa);

    // A save only in another folder never hides the place the game reads.
    const fs::path other = Fresh(base, "discovery_other");
    WriteBytes(SavePath(other, kUsa, "SAVEDATA00 - Copy"), MakeSave(1));
    saves = DiscoverSaves(other, kUsa);
    CHECK(saves.size() == 5);
    CHECK(std::count_if(saves.begin(), saves.end(), [&](const DiscoveredSave& save) {
              return save.file == SavePath(other, kUsa) && !save.exists;
          }) == 1);
    CHECK(std::count_if(saves.begin(), saves.end(), [](const DiscoveredSave& save) { return save.title_id == kUsa; }) == 2);

    const fs::path crowded = Fresh(base, "crowded_folder");
    for (int index = 0; index <= 5000; ++index) WriteBytes(crowded / std::to_string(index), {});
    CHECK(InspectImport(crowded).block == ImportBlock::kArchiveLimits);
}

void TestGuards(const fs::path& base) {
    const fs::path user = Fresh(base, "guards");
    WriteBytes(SavePath(user, kUsa), MakeSave(1));
    WriteBytes(SavePath(user, kJapan), Bytes(kSaveFileSize));
    const DiscoveredSave valid = Find(user, kUsa), invalid = Find(user, kJapan), missing = Find(user, kEurope);
    constexpr SaveAction kAll[] = {SaveAction::kBackup, SaveAction::kExport, SaveAction::kImport, SaveAction::kRestore};
    for (const SaveAction action : kAll) {
        CHECK(ActionStateFor(action, &valid, {}).enabled && !*ActionStateFor(action, &valid, {}).reason);
        for (const DiscoveredSave* save : {&valid, &invalid, &missing}) {
            const ActionState state = ActionStateFor(action, save, {true});
            CHECK(!state.enabled && *state.reason);
        }
        CHECK(!ActionStateFor(action, &invalid, {}).enabled && !ActionStateFor(action, nullptr, {}).enabled);
        const bool writes = action == SaveAction::kImport || action == SaveAction::kRestore;
        CHECK(ActionStateFor(action, &missing, {}).enabled == writes);
    }

    // Every operation refuses on its own too, whatever the page drew.
    const fs::path backups = BackupFolder(user), source = base / "guards_source" / "OS2SAVEFILE00.DAT";
    WriteBytes(source, MakeSave(2));
    const SaveOpResult made = BackupSave(valid, backups, {});
    CHECK(made.ok() && made.backup);
    const auto before = Snapshot(user);
    const fs::path out = Fresh(base, "guards_out");
    CHECK(BackupSave(valid, backups, {true}).error == SaveError::kGameActive);
    CHECK(ExportSave(valid, PlanExport(valid, out, user), {true}).error == SaveError::kGameActive);
    CHECK(CommitImportPlan(PlanImport(source, valid, ImportMode::kSave), valid, backups, {true}).error == SaveError::kGameActive);
    CHECK(CommitImportPlan(PlanImport(source, missing, ImportMode::kSave), missing, backups, {true}).error == SaveError::kGameActive);
    CHECK(made.backup && RestoreToSave(*made.backup, valid, backups, {true}).error == SaveError::kGameActive);
    CHECK(Snapshot(user) == before && Snapshot(out).empty());
}

void TestImportSources(const fs::path& base) {
    const fs::path sources = Fresh(base, "sources");
    const Bytes save = MakeSave(5, 2, 1);

    const auto accepted = [&](const fs::path& source, ImportSource kind, SavePlatform platform, std::string_view title, std::string_view region) {
        const auto before = Snapshot(sources);
        const ImportResult result = InspectImport(source);
        CHECK(result.valid() && result.bytes == save && result.source == kind);
        CHECK(result.platform == platform && result.title_id == title && result.region == region);
        CHECK(result.contents.refined_slots == 2 && result.contents.classic_slots == 1);
        CHECK(Snapshot(sources) == before);
        return result;
    };
    // The file alone, under any name.
    WriteBytes(sources / "alone" / "OS2SAVEFILE00.DAT", save);
    WriteBytes(sources / "renamed" / "my save.bin", save);
    accepted(sources / "alone" / "OS2SAVEFILE00.DAT", ImportSource::kSaveFile, SavePlatform::kUnknown, "", "");
    accepted(sources / "renamed" / "my save.bin", ImportSource::kSaveFile, SavePlatform::kUnknown, "", "");
    // This port's own layout, chosen at every level.
    WriteBytes(sources / "port" / "savedata" / "1" / kEurope / "SAVEDATA00" / "OS2SAVEFILE00.DAT", save);
    WriteBytes(sources / "port" / "savedata" / "1" / kEurope / "SAVEDATA00.sce_sys" / "param.bin", Bytes(1328));
    for (const char* folder : {"port", "port/savedata", "port/savedata/1/CUSA05262/SAVEDATA00"}) {
        accepted(sources / folder, ImportSource::kFolder, SavePlatform::kPs4, kEurope, "Europe");
    }
    // A decrypted PS4 save with its param.sfo, in any letter case.
    WriteBytes(sources / "ps4" / "os2savefile00.dat", save);
    WriteBytes(sources / "ps4" / "sce_sys" / "param.sfo", MakeSfo({{"SAVEDATA_DIRECTORY", "SAVEDATA00"}, {"TITLE_ID", kJapan}}));
    WriteBytes(sources / "ps4" / "sce_sys" / "keystone", Bytes(96));
    CHECK(accepted(sources / "ps4", ImportSource::kFolder, SavePlatform::kPs4, kJapan, "Japan").has_param_sfo);
    // A decrypted PS Vita save: by its param.sfo, by its folder's name, and by its files alone.
    WriteBytes(sources / "vita_sfo" / "x" / "OS2SAVEFILE00.DAT", save);
    WriteBytes(sources / "vita_sfo" / "x" / "sce_sys" / "PARAM.SFO", MakeSfo({{"PARENT_DIRECTORY", "/PCSE00899"}}));
    accepted(sources / "vita_sfo", ImportSource::kFolder, SavePlatform::kVita, "PCSE00899", "USA");
    WriteBytes(sources / "PCSE00899_SLOT0" / "OS2SAVEFILE00.DAT", save);
    accepted(sources / "PCSE00899_SLOT0" / "OS2SAVEFILE00.DAT", ImportSource::kSaveFile, SavePlatform::kVita, "PCSE00899", "USA");
    WriteBytes(sources / "vita_files" / "OS2SAVEFILE00.DAT", save);
    WriteBytes(sources / "vita_files" / "sce_sys" / "sdslot.dat", Bytes(64));
    accepted(sources / "vita_files", ImportSource::kFolder, SavePlatform::kVita, "", "");
    WriteBytes(sources / "PCSB12345" / "OS2SAVEFILE00.DAT", save);
    accepted(sources / "PCSB12345", ImportSource::kFolder, SavePlatform::kVita, "PCSB12345", "");

    // Candidates.
    WriteBytes(sources / "one_dat" / "backup.dat", save);
    CHECK(InspectImport(sources / "one_dat").valid());
    WriteBytes(sources / "two_dats" / "a.dat", save);
    WriteBytes(sources / "two_dats" / "b.dat", save);
    CHECK(InspectImport(sources / "two_dats").block == ImportBlock::kSeveralSaveFiles && InspectImport(sources / "two_dats").candidates == 2);
    WriteBytes(sources / "same" / "PCSE00899_SLOT0" / "OS2SAVEFILE00.DAT", save);
    WriteBytes(sources / "same" / "PCSE00899_SLOT1" / "OS2SAVEFILE00.DAT", save);
    CHECK(InspectImport(sources / "same").valid() && InspectImport(sources / "same").candidates == 2);
    WriteBytes(sources / "different" / "PCSE00899_SLOT0" / "OS2SAVEFILE00.DAT", save);
    WriteBytes(sources / "different" / "PCSE00899_SLOT1" / "OS2SAVEFILE00.DAT", MakeSave(6));
    CHECK(InspectImport(sources / "different").block == ImportBlock::kAmbiguous && InspectImport(sources / "different").bytes.empty());
    WriteBytes(sources / "one_broken" / "A" / "OS2SAVEFILE00.DAT", save);
    WriteBytes(sources / "one_broken" / "B" / "OS2SAVEFILE00.DAT", Bytes(10));
    CHECK(InspectImport(sources / "one_broken").block == ImportBlock::kAmbiguous);

    // Refusals, each with its own reason.
    const auto refused = [&](const char* name, Bytes bytes, ImportBlock block) {
        const fs::path file = sources / "refused" / name / "OS2SAVEFILE00.DAT";
        WriteBytes(file, bytes);
        for (const fs::path& source : {file, file.parent_path()}) {
            const ImportResult result = InspectImport(source);
            CHECK(result.block == block && !result.valid() && result.bytes.empty());
        }
    };
    Bytes other = save;
    PutText(other, 4, "DCSD");
    Seal(other);
    refused("other_game", other, ImportBlock::kNotOdin);
    refused("empty", {}, ImportBlock::kUnreadable);
    refused("text", Bytes(500, 'a'), ImportBlock::kNotOdin);
    refused("truncated", Bytes(save.begin(), save.begin() + 600000), ImportBlock::kWrongSize);
    Bytes corrupt = save;
    corrupt[0x40000] ^= 0xFF;
    refused("corrupt", corrupt, ImportBlock::kBadCrc);
    Bytes newer = save;
    Put32(newer, 8, 44);
    Seal(newer);
    refused("newer", newer, ImportBlock::kUnsupportedVersion);
    Bytes no_classic = save;
    Put32(no_classic, 0x20404, 0);
    Seal(no_classic);
    refused("no_classic", no_classic, ImportBlock::kBadStructure);
    Bytes noise(kSaveFileSize);
    uint32_t state = 12345;
    for (uint8_t& byte : noise) byte = uint8_t((state = state * 1664525u + 1013904223u) >> 24);
    refused("encrypted", noise, ImportBlock::kEncrypted);
    refused("too_large", Bytes(kMaxSaveRead + 1), ImportBlock::kTooLarge);
    CHECK(InspectImport(sources / "missing").block == ImportBlock::kUnreadable);
    fs::create_directories(sources / "empty_folder");
    CHECK(InspectImport(sources / "empty_folder").block == ImportBlock::kNoSave);
    for (int block = 1; block <= int(kLastImportBlock); ++block) CHECK(*ImportBlockText(ImportBlock(block)));
}

void TestPs3NotSupported(const fs::path& base) {
    const fs::path sources = Fresh(base, "ps3");
    const Bytes save = MakeSave(5);
    Bytes big_endian = save;
    Put32(big_endian, 8, 43u << 24);
    Seal(big_endian);

    WriteBytes(sources / "BLUS12345-SAVE" / "OS2SAVEFILE00.DAT", big_endian);
    WriteBytes(sources / "sfo" / "OS2SAVEFILE00.DAT", big_endian);
    WriteBytes(sources / "sfo" / "PARAM.SFO", MakeSfo({{"SAVEDATA_DIRECTORY", "BLES12345-SAVE"}}));
    WriteBytes(sources / "pfd" / "OS2SAVEFILE00.DAT", big_endian);
    WriteBytes(sources / "pfd" / "PARAM.PFD", Bytes(64));
    for (const char* name : {"BLUS12345-SAVE", "sfo", "pfd"}) {
        const ImportResult result = InspectImport(sources / name);
        CHECK(result.block == ImportBlock::kPs3NotSupported && result.platform == SavePlatform::kPs3 && !result.valid() && !result.converted);
    }
    WriteBytes(sources / "plain" / "OS2SAVEFILE00.DAT", big_endian);
    const ImportResult plain = InspectImport(sources / "plain");
    CHECK(plain.block == ImportBlock::kForeignByteOrder && plain.platform == SavePlatform::kUnknown);
    for (const ImportBlock block : {ImportBlock::kPs3NotSupported, ImportBlock::kForeignByteOrder}) {
        CHECK(std::string(ImportBlockText(block)).find("cannot be imported yet because their format has not been validated") != std::string::npos);
    }

    // The place for a converter: its output passes the same checks as any other save.
    ImportOptions options;
    options.ps3 = [&](std::span<const uint8_t>) { return std::optional<Bytes>(save); };
    const ImportResult converted = InspectImport(sources / "sfo", options);
    CHECK(converted.valid() && converted.converted && converted.bytes == save);
    options.ps3 = [&](std::span<const uint8_t> bytes) { return std::optional<Bytes>(Bytes(bytes.begin(), bytes.end())); };
    CHECK(InspectImport(sources / "sfo", options).block == ImportBlock::kForeignByteOrder);
    options.ps3 = [&](std::span<const uint8_t>) { return std::optional<Bytes>(); };
    CHECK(InspectImport(sources / "sfo", options).block == ImportBlock::kPs3NotSupported);
}

void TestArchives(const fs::path& base) {
    const fs::path folder = Fresh(base, "zip");
    const Bytes save = MakeSave(5);
    int number = 0;
    const auto inspect = [&](const Bytes& zip, const ImportOptions& options = {}) {
        const fs::path file = folder / ("save" + std::to_string(++number) + ".zip");
        WriteBytes(file, zip);
        const auto before = Snapshot(folder);
        ImportResult result = InspectImport(file, options);
        CHECK(Snapshot(folder) == before); // nothing is ever extracted to disk
        CHECK(result.source == ImportSource::kZip);
        return result;
    };
    const std::string name = "OS2SAVEFILE00.DAT";

    CHECK(inspect(MakeZip({{name, save}})).valid());
    CHECK(inspect(MakeZip({{name, save, false}})).bytes == save);
    const ImportResult vita = inspect(MakeZip({{"PCSE00899_SLOT0/" + name, save},
                                               {"PCSE00899_SLOT0/sce_sys/param.sfo", MakeSfo({{"PARENT_DIRECTORY", "/PCSE00899"}})},
                                               {"PCSE00899_SLOT0/sce_sys/sdslot.dat", Bytes(16)}}));
    CHECK(vita.valid() && vita.platform == SavePlatform::kVita && vita.title_id == "PCSE00899" && vita.has_param_sfo);
    CHECK(vita.entry == "PCSE00899_SLOT0/" + name);
    CHECK(inspect(MakeZip({{"savedata/1/CUSA05083/SAVEDATA00/" + name, save}})).title_id == kUsa);
    CHECK(inspect(MakeZip({{"renamed.dat", save}, {"notes.txt", Bytes(5)}})).valid());
    CHECK(inspect(MakeZip({{"BLUS12345-X/" + name, save}})).block == ImportBlock::kPs3NotSupported);

    CHECK(inspect(MakeZip({{"a/" + name, save}, {"b/" + name, save}})).valid());
    CHECK(inspect(MakeZip({{"a/" + name, save}, {"b/" + name, MakeSave(6)}})).block == ImportBlock::kAmbiguous);
    CHECK(inspect(MakeZip({{"a.dat", save}, {"b.dat", save}})).block == ImportBlock::kSeveralSaveFiles);
    CHECK(inspect(MakeZip({{"notes.txt", Bytes(5)}})).block == ImportBlock::kNoSave);
    CHECK(inspect(MakeZip({})).block == ImportBlock::kNoSave);

    for (const char* bad : {"../OS2SAVEFILE00.DAT", "a/../../OS2SAVEFILE00.DAT", "/OS2SAVEFILE00.DAT", "C:/OS2SAVEFILE00.DAT",
                            "..\\OS2SAVEFILE00.DAT", "\\\\host\\OS2SAVEFILE00.DAT", "a\nb"}) {
        CHECK(inspect(MakeZip({{name, save}, {bad, Bytes(4)}})).block == ImportBlock::kArchiveUnsafe);
    }
    for (const char* twin : {"OS2SAVEFILE00.DAT", "os2savefile00.dat", "./OS2SAVEFILE00.DAT"}) {
        CHECK(inspect(MakeZip({{name, save}, {twin, save}})).block == ImportBlock::kArchiveDuplicate);
    }
    CHECK(inspect(MakeZip({{"a/b.txt", Bytes(1)}, {"a//b.txt", Bytes(2)}, {name, save}})).block == ImportBlock::kArchiveDuplicate);

    CHECK(inspect(MakeZip({{name, save, true, 1}})).block == ImportBlock::kArchiveEncrypted);
    CHECK(inspect(MakeZip({{name, Bytes(kMaxSaveRead + 1)}})).block == ImportBlock::kArchiveLimits);
    CHECK(inspect(MakeZip({{name, save, true, 0, 1000}})).block == ImportBlock::kArchiveLimits); // inflates past its declared size
    std::vector<ZipItem> many;
    for (int i = 0; i < 3000; ++i) many.push_back({"f" + std::to_string(i), Bytes(1), false});
    CHECK(inspect(MakeZip(many)).block == ImportBlock::kArchiveLimits);
    ImportOptions tiny;
    tiny.zip.max_archive = 1000;
    CHECK(inspect(MakeZip({{name, save, false}}), tiny).block == ImportBlock::kArchiveLimits);

    Bytes damaged = MakeZip({{name, save, false}});
    damaged[5000] ^= 0xFF;
    CHECK(inspect(damaged).block == ImportBlock::kArchiveInvalid);
    Bytes cut = MakeZip({{name, save}});
    cut.resize(cut.size() - 10);
    CHECK(inspect(cut).block == ImportBlock::kArchiveInvalid);
    WriteText(folder / "save.rar", std::string_view("Rar!\x1a\x07\x01\x00", 8));
    CHECK(InspectImport(folder / "save.rar").block == ImportBlock::kRarArchive);
}

void TestImport(const fs::path& base) {
    const fs::path user = Fresh(base, "import"), source = Fresh(base, "import_source"), backups = BackupFolder(user);
    const Bytes original = MakeSave(1), incoming = MakeSave(2), third = MakeSave(3);
    const fs::path target = SavePath(user, kEurope);
    WriteBytes(target, original);
    WriteBytes(SaveFolder(user, kEurope).parent_path() / "SAVEDATA00.sce_sys" / "param.bin", Bytes(1328, 7));
    WriteBytes(SaveFolder(user, kEurope).parent_path() / "SAVEDATA00.sce_sys" / "icon0.png", Bytes(50, 8));
    WriteBytes(SavePath(user, kEurope, "SAVEDATA01"), MakeSave(4));
    WriteBytes(SavePath(user, kUsa), MakeSave(5));
    WriteBytes(source / "PCSE00899_SLOT0" / "OS2SAVEFILE00.DAT", incoming);
    WriteBytes(source / "PCSE00899_SLOT0" / "sce_sys" / "param.sfo", MakeSfo({{"PARENT_DIRECTORY", "/PCSE00899"}}));
    const auto source_before = Snapshot(source);
    auto expected = Snapshot(user / "savedata");

    // A preview alone, then cancelled, changes nothing.
    DiscoveredSave destination = Find(user, kEurope);
    const ImportPlan plan = PlanImport(source / "PCSE00899_SLOT0", destination, ImportMode::kSave);
    CHECK(!*plan.refused && plan.replaces && plan.other_region && plan.destination_identity == "CUSA05262 / SAVEDATA00 (Europe)");
    CHECK(Snapshot(user / "savedata") == expected && !fs::exists(backups));

    // Over an existing save: only the save file changes, and the old one becomes a backup.
    const SaveOpResult first = CommitImportPlan(plan, destination, backups, {});
    CHECK(first.ok() && first.backup && ReadBytes(first.backup->file) == original);
    expected[Utf8(target.lexically_relative(user / "savedata"))] = incoming;
    CHECK(Snapshot(user / "savedata") == expected && Snapshot(source) == source_before);
    CHECK(ListBackups(backups).size() == 1 && BackupBelongsTo(*first.backup, kEurope, "SAVEDATA00"));

    // The page still holds the old save: it must reload first.
    const SaveOpResult stale = CommitImportPlan(plan, destination, backups, {});
    CHECK(stale.stale() && Snapshot(user / "savedata") == expected && ListBackups(backups).size() == 1);

    // Again, from a new start of the launcher: the first backup stays as it was.
    destination = Find(user, kEurope);
    CHECK(destination.model.valid() && std::ranges::equal(destination.model.bytes(), incoming));
    CHECK(std::string(PlanImport(source / "PCSE00899_SLOT0", destination, ImportMode::kSave).refused).find("identical") != std::string::npos);
    CHECK(std::string(PlanImport(target, destination, ImportMode::kSave).refused).find("itself") != std::string::npos);
    WriteBytes(source / "third.dat", third);
    const SaveOpResult second = CommitImportPlan(PlanImport(source / "third.dat", destination, ImportMode::kSave), destination, backups, {});
    CHECK(second.ok() && second.backup && second.backup->file != first.backup->file);
    CHECK(ReadBytes(first.backup->file) == original && ReadBytes(second.backup->file) == incoming && ReadBytes(target) == third);

    // Every region takes a save of every other one, into the chosen place and nowhere else.
    for (const char* from : {kUsa, kJapan, kEurope, kAsia}) {
        for (const char* to : {kUsa, kJapan, kEurope, kAsia}) {
            const fs::path pair = Fresh(base, "regions");
            for (const char* title : {kUsa, kJapan, kEurope, kAsia}) WriteBytes(SavePath(pair, title), MakeSave(uint8_t(title[8])));
            const fs::path other = Fresh(base, "regions_source");
            WriteBytes(SavePath(other, from), incoming);
            const DiscoveredSave place = Find(pair, to);
            const ImportPlan across = PlanImport(SaveFolder(other, from), place, ImportMode::kSave);
            CHECK(across.other_region == (std::string_view(from) != to) && across.inspected.title_id == from);
            CHECK(CommitImportPlan(across, place, BackupFolder(pair), {}).ok());
            for (const char* title : {kUsa, kJapan, kEurope, kAsia}) {
                CHECK(ReadBytes(SavePath(pair, title)) == (std::string_view(title) == to ? incoming : MakeSave(uint8_t(title[8]))));
            }
        }
    }

    // A refused source and a plan for another save write nothing.
    const auto before = Snapshot(user);
    destination = Find(user, kEurope);
    WriteBytes(source / "bad.dat", Bytes(kSaveFileSize));
    CHECK(CommitImportPlan(PlanImport(source / "bad.dat", destination, ImportMode::kSave), destination, backups, {}).error == SaveError::kSourceRefused);
    WriteBytes(source / "good.dat", original);
    const ImportPlan for_europe = PlanImport(source / "good.dat", destination, ImportMode::kSave);
    CHECK(CommitImportPlan(for_europe, Find(user, kUsa), backups, {}).error == SaveError::kWrongDestination);
    CHECK(Snapshot(user) == before);
    ImportPlan forged = for_europe;
    forged.inspected.bytes[100] ^= 1;
    CHECK(CommitImportPlan(forged, destination, backups, {}).error == SaveError::kSourceRefused);
    CHECK(Snapshot(user) == before);
}

void TestImportWithoutSave(const fs::path& base) {
    const fs::path user = Fresh(base, "new_save"), source = Fresh(base, "new_source"), backups = BackupFolder(user);
    const Bytes incoming = MakeSave(2);
    WriteBytes(source / "OS2SAVEFILE00.DAT", incoming);
    for (const SaveTitle& title : SaveTitles()) {
        const std::string id(title.title_id);
        const DiscoveredSave place = Find(user, id.c_str());
        CHECK(!place.exists);
        const ImportPlan plan = PlanImport(source, place, ImportMode::kSave);
        CHECK(!*plan.refused && !plan.replaces);
        const SaveOpResult result = CommitImportPlan(plan, place, backups, {});
        CHECK(result.ok() && !result.backup && ReadBytes(SavePath(user, id.c_str())) == incoming);
        CHECK(!fs::exists(SaveFolder(user, id.c_str()).parent_path() / "SAVEDATA00.sce_sys"));
        CHECK(Find(user, id.c_str()).exists && Find(user, id.c_str()).model.valid());
        CHECK(CommitImportPlan(plan, place, backups, {}).stale());
    }
    CHECK(!fs::exists(backups));

    // A failure leaves no empty savedata folder behind.
    const fs::path other = Fresh(base, "new_failed");
    DiscoveredSave place = Find(other, kUsa);
    place.file = place.folder / std::string(300, 'x');
    const ImportPlan plan = PlanImport(source, place, ImportMode::kSave);
    CHECK(CommitImportPlan(plan, place, BackupFolder(other), {}).error == SaveError::kWriteFailed);
    CHECK(Snapshot(other).empty());
}

// The saved file, its folder and the backups after an operation that could not finish.
void ExpectUntouched(const fs::path& user, const std::map<std::string, Bytes>& before, const SaveOpResult& result, SaveError error) {
    CHECK(result.error == error);
    CHECK(Snapshot(user / "savedata") == before);
}

void TestFailures(const fs::path& base) {
    const fs::path user = Fresh(base, "failures"), source = Fresh(base, "failures_source"), backups = BackupFolder(user);
    const fs::path target = SavePath(user, kUsa);
    WriteBytes(target, MakeSave(1));
    WriteBytes(source / "OS2SAVEFILE00.DAT", MakeSave(2));
    const DiscoveredSave destination = Find(user, kUsa);
    const ImportPlan plan = PlanImport(source, destination, ImportMode::kSave);
    const SaveOpResult made = BackupSave(destination, backups, {});
    CHECK(made.ok());

    // The backup cannot be made.
    const auto before = Snapshot(user / "savedata");
    const fs::path blocked = user / "blocked";
    WriteText(blocked, "a file");
    ExpectUntouched(user, before, CommitImportPlan(plan, destination, blocked, {}), SaveError::kBackupFailed);

    // The temporary copy cannot be written.
    fs::path temporary = target;
    temporary += ".osl-tmp";
    fs::create_directories(temporary / "x");
    const auto with_folder = Snapshot(user / "savedata");
    ExpectUntouched(user, with_folder, CommitImportPlan(plan, destination, backups, {}), SaveError::kWriteFailed);
    if (made.backup) ExpectUntouched(user, with_folder, RestoreToSave(*made.backup, destination, backups, {}), SaveError::kWriteFailed);
    fs::remove_all(temporary);

    // The finished copy cannot take its place.
#ifdef _WIN32
    const HANDLE held = CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    const SaveOpResult locked = CommitImportPlan(plan, destination, backups, {});
    CloseHandle(held);
    ExpectUntouched(user, before, locked, SaveError::kReplaceFailed);
#else
    std::printf("note: a locked destination is a Windows case; the folder below covers a failed replacement here\n");
#endif
    const fs::path folder_target = base / "failures_folder" / "OS2SAVEFILE00.DAT";
    fs::create_directories(folder_target / "keep");
    CHECK(ReplaceFileContents(folder_target, MakeSave(1)) == FileReplace::kReplaceFailed);
    CHECK(fs::is_directory(folder_target / "keep") && Snapshot(folder_target.parent_path()).size() == 2);

    // An interrupted write left its temporary file: it is reused and disappears.
    WriteText(temporary, "half a save");
    CHECK(CommitImportPlan(plan, destination, backups, {}).ok() && !fs::exists(temporary) && ReadBytes(target) == MakeSave(2));

    // Changed, corrupted or deleted behind the page's back.
    const DiscoveredSave loaded = Find(user, kUsa);
    WriteBytes(source / "OS2SAVEFILE00.DAT", MakeSave(3));
    const ImportPlan next = PlanImport(source, loaded, ImportMode::kSave);
    WriteBytes(target, MakeSave(9));
    CHECK(CommitImportPlan(next, loaded, backups, {}).stale() && ReadBytes(target) == MakeSave(9));
    WriteBytes(target, Bytes(10));
    CHECK(CommitImportPlan(next, loaded, backups, {}).stale() && ReadBytes(target) == Bytes(10));
    fs::remove(target);
    CHECK(CommitImportPlan(next, loaded, backups, {}).stale() && !fs::exists(target));

    // A save that is not valid is never replaced from here.
    WriteBytes(target, Bytes(10));
    const DiscoveredSave invalid = Find(user, kUsa);
    CHECK(CommitImportPlan(PlanImport(source, invalid, ImportMode::kSave), invalid, backups, {}).error == SaveError::kDestinationInvalid);
    CHECK(BackupSave(invalid, backups, {}).error == SaveError::kSaveInvalid && ReadBytes(target) == Bytes(10));
    for (int error = 1; error <= int(kLastSaveError); ++error) CHECK(*SaveErrorText(SaveError(error)));
}

// A read-only, hidden or system destination is replaced and stays writable.
void TestProtectedDestinations(const fs::path& base) {
    const fs::path source = Fresh(base, "attributes_source");
    WriteBytes(source / "OS2SAVEFILE00.DAT", MakeSave(2));
    const auto replace = [&](const char* name, const std::function<void(const fs::path&)>& protect) {
        const fs::path user = Fresh(base, "attributes");
        const fs::path target = SavePath(user, kAsia);
        WriteBytes(target, MakeSave(1));
        protect(target);
        const DiscoveredSave destination = Find(user, kAsia);
        const SaveOpResult result = CommitImportPlan(PlanImport(source, destination, ImportMode::kSave), destination, BackupFolder(user), {});
        CHECK(result.ok() && ReadBytes(target) == MakeSave(2) && result.backup && ReadBytes(result.backup->file) == MakeSave(1));
        std::ofstream writable(target, std::ios::binary | std::ios::in | std::ios::out);
        CHECK(writable.good());
        if (g_failures) std::printf("  destination: %s\n", name);
    };
#ifdef _WIN32
    for (const DWORD attributes : {DWORD(FILE_ATTRIBUTE_READONLY), DWORD(FILE_ATTRIBUTE_HIDDEN), DWORD(FILE_ATTRIBUTE_SYSTEM),
                                   DWORD(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)}) {
        replace("attributes", [&](const fs::path& target) { SetFileAttributesW(target.c_str(), attributes); });
    }
#else
    replace("read-only", [](const fs::path& target) { fs::permissions(target, fs::perms::owner_read); });
#endif
}

void TestExport(const fs::path& base) {
    const fs::path user = Fresh(base, "export"), out = Fresh(base, "export_out");
    const Bytes save = MakeSave(1);
    WriteBytes(SavePath(user, kUsa), save);
    WriteBytes(SavePath(user, kJapan), MakeSave(2));
    const DiscoveredSave from = Find(user, kUsa);
    const auto before = Snapshot(user);

    const ExportPlan plan = PlanExport(from, out, user);
    CHECK(!*plan.refused && !plan.exists && ExportSave(from, plan, {}).ok());
    CHECK(ReadBytes(out / "OS2SAVEFILE00.DAT") == save && Snapshot(out).size() == 1);
    CHECK(ExportSave(from, plan, {}).error == SaveError::kExportExists); // it appeared after the plan
    WriteBytes(out / "OS2SAVEFILE00.DAT", MakeSave(8));
    const ExportPlan over = PlanExport(from, out, user);
    CHECK(over.exists && !*over.refused && ReadBytes(out / "OS2SAVEFILE00.DAT") == MakeSave(8));
    CHECK(ExportSave(from, over, {}).ok() && ReadBytes(out / "OS2SAVEFILE00.DAT") == save);

    // Never over a save the game uses, however the folder is spelled.
    for (const fs::path& folder : {SaveFolder(user, kUsa), SaveFolder(user, kJapan), user / "savedata", SaveFolder(user, kUsa) / ".." / ".." / kJapan / "SAVEDATA00"}) {
        const ExportPlan inside = PlanExport(from, folder, user);
        CHECK(*inside.refused && ExportSave(from, inside, {}).error == SaveError::kExportRefused);
    }
#ifdef _WIN32
    std::wstring upper = SaveFolder(user, kJapan).wstring();
    CharUpperW(upper.data());
    CHECK(*PlanExport(from, upper, user).refused);
#endif
    CHECK(*PlanExport(from, out / "missing", user).refused && *PlanExport(from, {}, user).refused);
    fs::create_directories(base / "export_named" / "OS2SAVEFILE00.DAT");
    CHECK(*PlanExport(from, base / "export_named", user).refused);
    CHECK(Snapshot(user) == before);

    // What was exported can be imported again.
    const DiscoveredSave japan = Find(user, kJapan);
    CHECK(CommitImportPlan(PlanImport(out, japan, ImportMode::kSave), japan, BackupFolder(user), {}).ok());
    CHECK(ReadBytes(SavePath(user, kJapan)) == save);
}

void TestBackups(const fs::path& base) {
    const fs::path user = Fresh(base, "backups"), folder = BackupFolder(user);
    for (const char* title : {kUsa, kJapan, kEurope, kAsia}) WriteBytes(SavePath(user, title), MakeSave(uint8_t(title[8])));
    const auto saves_before = Snapshot(user / "savedata");
    CHECK(ListBackups(folder).empty() && ListBackupRows({}, Find(user, kUsa), BackupFilter::kAllRegions).total == 0);

    // Many in the same instant: every one is a file of its own.
    const DiscoveredSave usa = Find(user, kUsa);
    std::set<fs::path> files;
    for (int i = 0; i < 12; ++i) {
        const SaveOpResult made = BackupSave(usa, folder, {});
        CHECK(made.ok() && made.backup && ReadBytes(made.backup->file) == MakeSave(uint8_t(kUsa[8])));
        if (made.backup) files.insert(made.backup->file);
    }
    CHECK(files.size() == 12);
    for (const char* title : {kJapan, kEurope, kAsia}) CHECK(BackupSave(Find(user, title), folder, {}).ok());
    CHECK(Snapshot(user / "savedata") == saves_before);

    // Without a .meta, with a broken one, and from somewhere else.
    const std::string named = "OS2SAVEFILE00_20250102-030405-006_CUSA01290_SAVEDATA00";
    WriteBytes(folder / (named + ".DAT"), MakeSave(1));
    WriteBytes(folder / "copied.dat", MakeSave(2));
    WriteText(folder / "copied.META", "title_id=../../x\ndata_slot=SAVEDATA00\n");
    WriteText(folder / "orphan.meta", "title_id=CUSA05083\n");
    WriteText(folder / "notes.txt", "x");
    const std::vector<BackupInfo> backups = ListBackups(folder);
    CHECK(backups.size() == 17);
    CHECK(std::is_sorted(backups.begin(), backups.end(), [](const BackupInfo& a, const BackupInfo& b) { return a.sort_key > b.sort_key; }));
    CHECK(backups.back().title_id == kJapan && backups.back().meta_state == BackupMeta::kMissing);
    CHECK(BackupTimeText(backups.back()) == "2025-01-02 03:04:05" && !BackupBelongsTo(backups.back(), kJapan, "SAVEDATA00"));
    const auto copied = std::find_if(backups.begin(), backups.end(), [](const BackupInfo& b) { return b.file.filename() == "copied.dat"; });
    CHECK(copied != backups.end() && copied->meta_state == BackupMeta::kInvalid && copied->title_id.empty());

    // The list shows every region, and each filter only its own.
    const auto count = [&](BackupFilter filter) { return ListBackupRows(backups, usa, filter).shown.size(); };
    CHECK(count(BackupFilter::kAllRegions) == 17 && count(BackupFilter::kCurrentSave) == 12 && count(BackupFilter::kUsa) == 12);
    CHECK(count(BackupFilter::kJapan) == 2 && count(BackupFilter::kEurope) == 1 && count(BackupFilter::kAsia) == 1);
    CHECK(count(BackupFilter::kUnknownRegion) == 1 && BackupFilterChoices(backups).size() == 7);
    CHECK(BackupFilterChoices({}).size() == 2);
    std::set<std::string> times;
    for (const BackupRow& row : ListBackupRows(backups, usa, BackupFilter::kUsa).shown) {
        CHECK(row.of_save && row.region == "USA" && !row.size.empty());
        times.insert(row.when);
    }
    CHECK(times.size() == 12);
    for (const BackupRow& row : ListBackupRows(backups, usa, BackupFilter::kJapan).shown) CHECK(!row.of_save);

    // Deleting takes the chosen one and nothing else.
    const auto before = Snapshot(user);
    BackupInfo changed = backups.front();
    changed.size += 1;
    CHECK(DeleteListedBackup(changed, folder) == SaveError::kBackupChanged);
    BackupInfo outside = backups.front();
    outside.file = SavePath(user, kUsa);
    outside.meta.clear();
    CHECK(DeleteListedBackup(outside, folder) == SaveError::kNotABackup);
    CHECK(Snapshot(user) == before);
    CHECK(DeleteListedBackup(backups.front(), folder) == SaveError::kNone);
    CHECK(DeleteListedBackup(backups.front(), folder) == SaveError::kBackupMissing);
    CHECK(!fs::exists(backups.front().file) && !fs::exists(backups.front().meta) && Snapshot(user).size() == before.size() - 2);
    CHECK(Snapshot(user / "savedata") == saves_before);
}

void TestRestore(const fs::path& base) {
    const fs::path user = Fresh(base, "restore"), folder = BackupFolder(user);
    const fs::path target = SavePath(user, kJapan);
    WriteBytes(target, MakeSave(1));
    WriteBytes(SavePath(user, kUsa), MakeSave(7));
    WriteBytes(SaveFolder(user, kJapan).parent_path() / "SAVEDATA00.sce_sys" / "param.bin", Bytes(1328, 3));
    const BackupInfo first = *BackupSave(Find(user, kJapan), folder, {}).backup;
    const BackupInfo usa = *BackupSave(Find(user, kUsa), folder, {}).backup;
    auto expected = Snapshot(user / "savedata");

    WriteBytes(target, MakeSave(2));
    DiscoveredSave japan = Find(user, kJapan);
    const SaveOpResult restored = RestoreToSave(first, japan, folder, {});
    CHECK(restored.ok() && Snapshot(user / "savedata") == expected);
    CHECK(restored.backup && ReadBytes(restored.backup->file) == MakeSave(2) && ReadBytes(first.file) == MakeSave(1));
    CHECK(RestoreToSave(first, japan, folder, {}).stale());

    // Another region's backup is not restored; it can be imported.
    japan = Find(user, kJapan);
    CHECK(RestoreToSave(usa, japan, folder, {}).error == SaveError::kBackupOfOtherSave);
    const ImportPlan across = PlanBackupImport(usa, japan);
    CHECK(!*across.refused && across.other_region && across.inspected.title_id == kUsa && across.backup && across.backup->file == usa.file);
    CHECK(CommitImportPlan(across, japan, folder, {}).ok() && ReadBytes(target) == MakeSave(7) && ReadBytes(usa.file) == MakeSave(7));

    // A damaged or missing backup never reaches the save.
    japan = Find(user, kJapan);
    expected = Snapshot(user / "savedata");
    Bytes damaged = MakeSave(1);
    damaged[0x9000] ^= 1;
    WriteBytes(first.file, damaged);
    CHECK(RestoreToSave(first, japan, folder, {}).error == SaveError::kBackupNotValid);
    CHECK(PlanBackupImport(first, japan).inspected.block == ImportBlock::kBadCrc);
    fs::remove(first.file);
    CHECK(RestoreToSave(first, japan, folder, {}).error == SaveError::kBackupMissing);
    CHECK(Snapshot(user / "savedata") == expected);

    // A deleted save comes back from its backup.
    fs::remove_all(SaveFolder(user, kUsa));
    const DiscoveredSave gone = Find(user, kUsa);
    CHECK(!gone.exists && RestoreToSave(usa, gone, folder, {}).ok() && ReadBytes(SavePath(user, kUsa)) == MakeSave(7));

    // A backup picked anywhere else keeps what its name and .meta say.
    const fs::path elsewhere = Fresh(base, "restore_elsewhere");
    fs::copy_file(usa.file, elsewhere / usa.file.filename());
    const ImportPlan by_name = PlanImport(elsewhere / usa.file.filename(), japan, ImportMode::kBackup);
    CHECK(by_name.backup && by_name.backup->meta_state == BackupMeta::kMissing && by_name.inspected.title_id == kUsa);
}

void TestChoosers(const fs::path& base) {
    const auto windows = ImportChooserFilters(ImportMode::kSave, ChooserPlatform::kWindows);
    const auto linux_filters = ImportChooserFilters(ImportMode::kSave, ChooserPlatform::kLinux);
    CHECK(windows.size() == 1 && windows[0].second == "*.dat;*.zip");
    CHECK(linux_filters.size() == 1 && linux_filters[0].second == "*.[dD][aA][tT] *.[zZ][iI][pP]");
    CHECK(ImportChooserFilters(ImportMode::kBackup, ChooserPlatform::kWindows)[0].second == "*.dat");

    const fs::path folder = Fresh(base, "chooser");
    for (const char* name : {"OS2SAVEFILE00.DAT", "save.Zip", "notes.txt", "game.pkg"}) WriteText(folder / name, "x");
    fs::create_directories(folder / "sub");
    CHECK(ListFolder(folder, ImportChooserExtensions(ImportMode::kSave), false).entries.size() == 3);
    CHECK(ListFolder(folder, ImportChooserExtensions(ImportMode::kBackup), false).entries.size() == 2);
    CHECK(ListFolder(folder, std::vector<std::string>(), false).entries.size() == 5);
    CHECK(ListFolder(folder, ".pkg", false).entries.size() == 2 && ListFolder(folder, "", false).entries.size() == 5);
}

void TestLogLine(const fs::path& base) {
    const fs::path user = Fresh(base, "log user"), source = Fresh(base, "private name");
    WriteBytes(SavePath(user, kUsa), MakeSave(1));
    WriteBytes(source / "OS2SAVEFILE00.DAT", MakeSave(2, 1, 4));
    const std::string ready = DescribeImportAttempt(PlanImport(source, Find(user, kUsa), ImportMode::kSave));
    CHECK(ready == "preview mode=save source=folder candidates=1 platform=unknown title_id=unknown size=1156096 param_sfo=absent "
                   "destination=existing refined_slots=1 classic_slots=4 result=ready");
    WriteBytes(source / "OS2SAVEFILE00.DAT", Bytes(kSaveFileSize));
    const std::string refused = DescribeImportAttempt(PlanImport(source, Find(user, kJapan), ImportMode::kSave));
    CHECK(refused.find("destination=new") != std::string::npos && refused.find("result=refused reason=") != std::string::npos);
    CHECK(ready.find("private") == std::string::npos && refused.find("private") == std::string::npos);
}

// The page itself needs a window: its wiring is read from the source.
void TestPageWiring() {
    const fs::path launcher(fs::path(OSL_SOURCE_DIR) / "launcher");
    const std::string page = ReadText(launcher / "save_page.cpp"), app = ReadText(launcher / "launcher.cpp");
    const auto has = [](const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; };
    CHECK(std::string(PageName(PageId::kSaves)) == "Saves");
    CHECK(std::count(std::begin(kPageOrder), std::end(kPageOrder), PageId::kSaves) == 1);
    CHECK(has(app, "case PageId::kSaves:") && has(app, "OtherCopyRunning(") && has(app, "play_.starting()"));
    CHECK(has(page, "    ImGui::BeginDisabled();\n    ui.ButtonRow(\"Import PS3 save\", kImportPs3Help, \"Not available yet\");\n    ImGui::EndDisabled();\n"));
    const auto count = [&](std::string_view part) {
        int found = 0;
        for (size_t at = page.find(part); at != std::string::npos; at = page.find(part, at + 1)) ++found;
        return found;
    };
    CHECK(count("ImGui::BeginDisabled(") == count("ImGui::EndDisabled()"));
    CHECK(count("ImGui::PushID(") == count("ImGui::PopID()") && count("ImGui::BeginGroup()") == count("ImGui::EndGroup()"));
    // Each write asks again whether the game is open, not what the last frame knew.
    for (const char* write : {"BackupSave(save, ", "CommitImportPlan(plan, ", "RestoreToSave(done.row.info, ", "ExportSave(save, "}) {
        const size_t at = page.find(write);
        CHECK(at != std::string::npos && page.substr(at, page.find('\n', at) - at).find("FreshGuards()") != std::string::npos);
    }
    for (const char* shared : {"save_data.cpp", "save_discovery.cpp", "save_backup.cpp", "save_page_model.cpp", "save_zip.cpp", "save_sfo.cpp"}) {
        CHECK(!has(ReadText(launcher / shared), "windows.h"));
    }
}

std::vector<fs::path> CorpusFolders() {
    std::vector<fs::path> folders = {fs::path(OSL_SOURCE_DIR) / "user" / "savedata"};
    if (const char* list = std::getenv("OSL_SAVE_CORPUS"); list && *list) {
        std::istringstream names(list);
        for (std::string name; std::getline(names, name, ';');) {
            if (!name.empty()) folders.push_back(PathFromUtf8(name));
        }
    }
    return folders;
}

// Real saves, through copies: each one imports into every region and comes back out byte for byte.
void TestRealSaves(const fs::path& base) {
    int native = 0, vita = 0;
    for (const fs::path& root : CorpusFolders()) {
        std::error_code ec;
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().filename() != "OS2SAVEFILE00.DAT") continue;
            const fs::path original = it->path().parent_path();
            const Bytes bytes = ReadBytes(it->path());
            const fs::path copy = Fresh(base, "real") / original.parent_path().filename() / original.filename();
            fs::create_directories(copy.parent_path());
            fs::copy(original, copy, fs::copy_options::recursive);
            const ImportResult found = InspectImport(copy);
            CHECK(found.valid() && found.bytes == bytes);
            if (!found.valid()) std::printf("  refused: %s\n", ImportBlockText(found.block));
            CHECK(found.platform == SavePlatform::kPs4 || found.platform == SavePlatform::kVita);
            (found.platform == SavePlatform::kVita ? vita : native) += 1;
            for (const SaveTitle& title : SaveTitles()) {
                const std::string id(title.title_id);
                const fs::path user = Fresh(base, "real_user");
                WriteBytes(SavePath(user, id.c_str()), MakeSave(1));
                const DiscoveredSave place = Find(user, id.c_str());
                CHECK(CommitImportPlan(PlanImport(copy, place, ImportMode::kSave), place, BackupFolder(user), {}).ok());
                CHECK(ReadBytes(SavePath(user, id.c_str())) == bytes);
            }
            CHECK(ReadBytes(it->path()) == bytes);
        }
    }
    std::printf("real saves (structure only): %d of this port or PS4, %d PS Vita\n", native, vita);
    if (!vita) std::printf("note: no real PS Vita save was read; OSL_SAVE_CORPUS names folders that hold some\n");
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const fs::path base = fs::temp_directory_path() / ("osl-save-page-tests-" + std::to_string(std::random_device{}()));
    fs::create_directories(base);
    TestValidation();
    TestTitles();
    TestDiscovery(base);
    TestGuards(base);
    TestImportSources(base);
    TestPs3NotSupported(base);
    TestArchives(base);
    TestImport(base);
    TestImportWithoutSave(base);
    TestFailures(base);
    TestProtectedDestinations(base);
    TestExport(base);
    TestBackups(base);
    TestRestore(base);
    TestChoosers(base);
    TestLogLine(base);
    TestPageWiring();
    TestRealSaves(base);
    std::error_code ec;
    fs::remove_all(base, ec);
    std::printf("saves page: %s (%d checks, %d failures)\n", g_failures ? "FAILED" : "OK", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
