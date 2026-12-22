#pragma once

#include <filesystem>

namespace osl {

// True when another process runs this same executable file.
bool OtherProcessRunning(const std::filesystem::path& executable);

} // namespace osl
