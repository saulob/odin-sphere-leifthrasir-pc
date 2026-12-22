#include "save_data.h"

#include <algorithm>

#include <zlib.h>

#include "save_file_io.h"

namespace osl {
namespace {

// The Classic slot fields that are set as soon as a slot has progress and are zero in an empty one.
constexpr size_t kClassicProgressOffset = 0x20;
constexpr size_t kClassicProgressSize = 0x0C;

uint32_t U32(std::span<const uint8_t> bytes, size_t at) {
    return uint32_t(bytes[at]) | uint32_t(bytes[at + 1]) << 8 | uint32_t(bytes[at + 2]) << 16 | uint32_t(bytes[at + 3]) << 24;
}

bool HasTag(std::span<const uint8_t> bytes, size_t at, std::string_view tag) {
    return at + tag.size() <= bytes.size() && std::equal(tag.begin(), tag.end(), bytes.begin() + ptrdiff_t(at));
}

bool AnySet(std::span<const uint8_t> bytes) {
    return std::any_of(bytes.begin(), bytes.end(), [](uint8_t byte) { return byte != 0; });
}

// A small big-endian number reads as a multiple of 0x10000 in little-endian.
bool LooksBigEndian(uint32_t value) { return value != 0 && (value & 0xFFFF) == 0; }

} // namespace

uint32_t SaveCrc32(std::span<const uint8_t> bytes) {
    if (bytes.size() <= kSaveMagicOffset) return 0;
    const std::span<const uint8_t> covered = bytes.subspan(kSaveMagicOffset);
    return uint32_t(crc32(0, covered.data(), uInt(covered.size())));
}

SaveFileStatus InspectSave(std::span<const uint8_t> bytes) {
    if (bytes.empty()) return SaveFileStatus::kUnreadable;
    if (bytes.size() < kSaveVersionOffset + sizeof(uint32_t)) return SaveFileStatus::kNotOdin;
    if (HasTag(bytes, kSaveMagicOffset, "DSSO")) return SaveFileStatus::kForeignByteOrder;
    if (!HasTag(bytes, kSaveMagicOffset, kSaveMagic)) return SaveFileStatus::kNotOdin;
    const uint32_t version = U32(bytes, kSaveVersionOffset);
    if (LooksBigEndian(version)) return SaveFileStatus::kForeignByteOrder;
    if (bytes.size() != kSaveFileSize) return SaveFileStatus::kWrongSize;
    if (version != kSaveVersion) return SaveFileStatus::kUnsupportedVersion;
    if (!HasTag(bytes, kClassicMagicOffset, kClassicMagic) || U32(bytes, kClassicVersionOffset) != kClassicVersion) {
        return SaveFileStatus::kBadStructure;
    }
    return U32(bytes, kSaveCrcOffset) == SaveCrc32(bytes) ? SaveFileStatus::kValid : SaveFileStatus::kBadCrc;
}

const char* SaveStatusText(SaveFileStatus status) {
    switch (status) {
    case SaveFileStatus::kValid: return "Valid";
    case SaveFileStatus::kUnreadable: return "Unreadable";
    case SaveFileStatus::kNotOdin: return "Invalid: not an Odin Sphere Leifthrasir save";
    case SaveFileStatus::kForeignByteOrder: return "Unsupported: another console's byte order";
    case SaveFileStatus::kWrongSize: return "Invalid: wrong file size";
    case SaveFileStatus::kUnsupportedVersion: return "Unsupported save version";
    case SaveFileStatus::kBadStructure: return "Invalid: unexpected structure";
    case SaveFileStatus::kBadCrc: return "Corrupt: CRC mismatch";
    }
    return "Unreadable";
}

const char* CrcStatusText(SaveFileStatus status) {
    switch (status) {
    case SaveFileStatus::kValid: return "Valid";
    case SaveFileStatus::kBadCrc: return "Invalid";
    default: return "Not checked";
    }
}

SaveContents DescribeContents(std::span<const uint8_t> bytes) {
    SaveContents contents;
    if (bytes.size() != kSaveFileSize) return contents;
    for (size_t slot = 0; slot < kRefinedSlotCount; ++slot) {
        contents.refined_slots += AnySet(bytes.subspan(kRefinedSlotsOffset + slot * kRefinedSlotSize, kRefinedSlotSize)) ? 1 : 0;
    }
    for (size_t slot = 0; slot < kClassicSlotCount; ++slot) {
        const size_t at = kClassicSlotsOffset + slot * kClassicSlotSize + kClassicProgressOffset;
        contents.classic_slots += AnySet(bytes.subspan(at, kClassicProgressSize)) ? 1 : 0;
    }
    return contents;
}

SaveModel SaveModel::FromBytes(std::vector<uint8_t> bytes) {
    SaveModel model;
    model.bytes_ = std::move(bytes);
    model.status_ = InspectSave(model.bytes_);
    return model;
}

SaveModel SaveModel::FromFile(const std::filesystem::path& path) {
    std::vector<uint8_t> bytes;
    if (ReadFileLimited(path, kMaxSaveRead, bytes) != FileRead::kOk) bytes.clear();
    return FromBytes(std::move(bytes));
}

} // namespace osl
