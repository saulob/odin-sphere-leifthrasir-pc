// Reading and replacing save files. A replacement is written beside its target, flushed to the disk and read back before
// it takes the target's place, as the game's own saves are (src/runtime_file.c).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace osl {

inline constexpr size_t kMaxSaveRead = 16u << 20;

enum class FileRead { kOk, kUnreadable, kTooLarge };
FileRead ReadFileLimited(const std::filesystem::path& path, size_t limit, std::vector<uint8_t>& out);

// Writes a file that must not exist yet, flushed to the disk. On failure nothing is left behind.
bool WriteNewFile(const std::filesystem::path& path, std::span<const uint8_t> bytes);

enum class FileReplace { kOk, kWriteFailed, kReplaceFailed };
// The target is either untouched or complete, whatever fails. A read-only target is replaced; its folder must exist.
FileReplace ReplaceFileContents(const std::filesystem::path& target, std::span<const uint8_t> bytes);

} // namespace osl
