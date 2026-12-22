#pragma once

#include <filesystem>

// False when a check failed; `temp` is an empty folder for settings files.
bool RunButtonRemapTests(const std::filesystem::path& temp, int* checks);
