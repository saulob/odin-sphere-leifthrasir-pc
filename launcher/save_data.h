// The game's OS2SAVEFILE00.DAT: its layout and the checks a file must pass before the launcher copies it anywhere.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osl {

inline constexpr std::string_view kSaveFileName = "OS2SAVEFILE00.DAT";

inline constexpr size_t kSaveFileSize = 0x11A400;
inline constexpr size_t kSaveCrcOffset = 0x00; // CRC-32 of everything after it
inline constexpr size_t kSaveMagicOffset = 0x04;
inline constexpr size_t kSaveVersionOffset = 0x08;
inline constexpr std::string_view kSaveMagic = "OSSD";
inline constexpr uint32_t kSaveVersion = 43;

inline constexpr size_t kRefinedSlotsOffset = 0x408;
inline constexpr size_t kRefinedSlotSize = 0x4914;
inline constexpr size_t kRefinedSlotCount = 5;

inline constexpr size_t kClassicBlockOffset = 0x20400;
inline constexpr size_t kClassicBlockSize = 0xFA000;
inline constexpr size_t kClassicMagicOffset = kClassicBlockOffset + 0x04;
inline constexpr size_t kClassicVersionOffset = kClassicBlockOffset + 0x08;
inline constexpr std::string_view kClassicMagic = "OSD2";
inline constexpr uint32_t kClassicVersion = 15;
inline constexpr size_t kClassicSlotsOffset = kClassicBlockOffset + 0x10;
inline constexpr size_t kClassicSlotSize = 0x18610;
inline constexpr size_t kClassicSlotCount = 10;

static_assert(kRefinedSlotsOffset + kRefinedSlotCount * kRefinedSlotSize <= kClassicBlockOffset);
static_assert(kClassicSlotsOffset + kClassicSlotCount * kClassicSlotSize <= kClassicBlockOffset + kClassicBlockSize);
static_assert(kClassicBlockOffset + kClassicBlockSize == kSaveFileSize);

enum class SaveFileStatus {
    kValid,
    kUnreadable,
    kNotOdin,
    kForeignByteOrder, // the header is this game's, in big-endian
    kWrongSize,
    kUnsupportedVersion,
    kBadStructure, // the Classic block is missing or of another version
    kBadCrc,
};

SaveFileStatus InspectSave(std::span<const uint8_t> bytes);
inline bool ValidateSave(std::span<const uint8_t> bytes) { return InspectSave(bytes) == SaveFileStatus::kValid; }

const char* SaveStatusText(SaveFileStatus status); // English; drawn through Tr
const char* CrcStatusText(SaveFileStatus status);

uint32_t SaveCrc32(std::span<const uint8_t> bytes);

struct SaveContents {
    int refined_slots = 0;
    int classic_slots = 0;
};
// How many slots hold progress. For display only; meaningless for a save that is not valid.
SaveContents DescribeContents(std::span<const uint8_t> bytes);

// A save file as it was read. Never modified.
class SaveModel {
public:
    static SaveModel FromBytes(std::vector<uint8_t> bytes);
    static SaveModel FromFile(const std::filesystem::path& path);

    bool valid() const { return status_ == SaveFileStatus::kValid; }
    SaveFileStatus status() const { return status_; }
    std::span<const uint8_t> bytes() const { return bytes_; }

private:
    SaveFileStatus status_ = SaveFileStatus::kUnreadable;
    std::vector<uint8_t> bytes_;
};

} // namespace osl
