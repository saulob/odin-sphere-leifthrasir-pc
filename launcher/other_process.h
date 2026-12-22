#pragma once

#include <filesystem>

namespace osl {

// True when another process runs this same executable file.
bool OtherProcessRunning(const std::filesystem::path& executable);

// The same, and true for another start of this AppImage too: each one runs from a mount of its own.
bool OtherCopyRunning(const std::filesystem::path& executable);

} // namespace osl
