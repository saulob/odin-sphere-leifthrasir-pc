#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace trg::update {

// The developer test switch and the overrides it enables; the restarted program never inherits them.
inline constexpr char kUpdateTestSwitch[] = "ODIN_UPDATE_TEST";
inline constexpr char kUpdateTestCurrentVersion[] = "ODIN_UPDATE_TEST_CURRENT_VERSION";
inline constexpr char kUpdateTestReleaseJson[] = "ODIN_UPDATE_TEST_RELEASE_JSON";
inline constexpr char kUpdateTestAssetSha256[] = "ODIN_UPDATE_TEST_ASSET_SHA256";
inline constexpr std::string_view kUpdateTestVariables[] = {kUpdateTestSwitch, kUpdateTestCurrentVersion,
                                                            kUpdateTestReleaseJson, kUpdateTestAssetSha256};

unsigned long CurrentProcessId();
std::vector<std::string> CurrentProcessArguments();
std::filesystem::path CurrentExecutablePath();

// GetLastError on Windows, errno elsewhere.
unsigned long LastSystemError();
void ClearSystemError();
std::string SystemErrorText(unsigned long code);

inline constexpr unsigned long kErrorElevationRequired = 740;
bool IsFileBusyError(unsigned long code);
bool IsBlockedError(unsigned long code);
bool IsDiskFullError(unsigned long code);
// False only when the folder refuses new files (permissions, write protection).
bool CanWriteDirectory(const std::filesystem::path& directory, unsigned long& code);
bool IsProgramRunning(const std::filesystem::path& executable);

// Failure reasons the helper writes to its log and the launcher reads on its next start.
inline constexpr char kFailureInUse[] = "in-use";
inline constexpr char kFailureBlocked[] = "blocked";
inline constexpr char kFailureDiskFull[] = "disk-full";
inline constexpr char kFailureRollback[] = "rollback";
inline constexpr char kFailureRestart[] = "restart";
inline constexpr char kFailureElevation[] = "restart-elevation";
inline constexpr char kFailureParent[] = "parent";
inline constexpr char kFailureOther[] = "other";

bool HasOriginalAppImage(std::filesystem::path& path);
// On Windows the program is restarted only by trg-updater (OSL_UPDATER_HELPER_BUILD), which clears the update test
// variables for it; the AppImage restart clears them on Linux.
#if defined(_WIN32) && !defined(OSL_UPDATER_HELPER_BUILD)
bool LaunchApplication(const std::filesystem::path& executable, const std::vector<std::string>& arguments,
                       const std::filesystem::path& working_directory, std::string& error,
                       unsigned long* system_error = nullptr);
#else
bool LaunchApplication(const std::filesystem::path& executable, const std::vector<std::string>& arguments,
                       const std::filesystem::path& working_directory, std::string& error,
                       unsigned long* system_error = nullptr, bool clear_update_test_environment = false);
#endif
bool LaunchUpdateHelper(const std::filesystem::path& helper, const std::filesystem::path& job_file,
                        std::string& error, unsigned long* system_error = nullptr);
bool ApplyAppImageUpdate(const std::filesystem::path& downloaded, const std::filesystem::path& appimage,
                         const std::vector<std::string>& arguments, std::string& error);
bool WaitForProcess(unsigned long pid, int timeout_ms, std::string& error);

}  // namespace trg::update
