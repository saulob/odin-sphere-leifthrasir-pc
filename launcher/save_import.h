// Finds and checks a save to import: a file, a folder or a ZIP archive. Nothing is written, and the source is only read.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "save_data.h"
#include "save_zip.h"

namespace osl {

enum class ImportSource { kSaveFile, kFolder, kZip, kRar };

enum class ImportBlock {
    kNone,
    kUnreadable,
    kTooLarge,
    kNoSave,
    kAmbiguous,        // several different OS2SAVEFILE00.DAT
    kSeveralSaveFiles, // none, but several other .DAT
    kRarArchive,
    kArchiveInvalid,
    kArchiveUnsafe,
    kArchiveDuplicate,
    kArchiveLimits,
    kArchiveEncrypted,
    kPs3NotSupported,
    kEncrypted,
    kNotOdin,
    kForeignByteOrder,
    kWrongSize,
    kUnsupportedVersion,
    kBadStructure,
    kBadCrc,
};
inline constexpr ImportBlock kLastImportBlock = ImportBlock::kBadCrc;
const char* ImportBlockText(ImportBlock block); // English; drawn through Tr. Empty for kNone.

enum class SavePlatform { kUnknown, kPs4, kVita, kPs3 };
// From the prefix Sony gives every Title ID of a platform; kUnknown for anything that is not a Title ID.
SavePlatform PlatformOfTitle(std::string_view title_id);

// Turns the save of another platform into this game's PS4 layout. None exists for the PS3 yet: its format has not been
// validated. A converted save must still pass every check of a native one.
using SaveConverter = std::function<std::optional<std::vector<uint8_t>>(std::span<const uint8_t>)>;

struct ImportOptions {
    ZipLimits zip;
    SaveConverter ps3;
};

struct ImportResult {
    ImportBlock block = ImportBlock::kNone;
    ImportSource source = ImportSource::kSaveFile;
    std::filesystem::path file; // the save, or the archive that holds it
    std::string entry;          // the path inside an archive
    std::string title_id;       // "" when nothing names one
    SavePlatform platform = SavePlatform::kUnknown;
    std::string region;         // "" when unknown
    int candidates = 0;
    bool has_param_sfo = false;
    bool converted = false;
    std::optional<size_t> size;
    SaveContents contents;
    std::vector<uint8_t> bytes; // the save to write; empty when blocked

    bool valid() const { return block == ImportBlock::kNone && !bytes.empty(); }
};

ImportResult InspectImport(const std::filesystem::path& source, const ImportOptions& options = {});

} // namespace osl
