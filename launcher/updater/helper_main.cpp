#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "updater/install_transaction.h"
#include "updater/update_job.h"
#include "updater/update_paths.h"
#include "updater/update_platform.h"

namespace {

enum ExitCode {
  kSuccess = 0,
  kBadJob = 2,
  kParentWaitFailed = 3,
  kInvalidJob = 4,
  kBackupFailed = 5,
  kInstallFailedRolledBack = 6,
  kRestartFailedRolledBack = 7,
  kInstallFailedRollbackFailed = 8,
  kRestartFailedRollbackFailed = 9,
};

ExitCode CodeFor(trg::update::InstallStatus status) {
  using trg::update::InstallStatus;
  switch (status) {
    case InstallStatus::kSuccess:
      return kSuccess;
    case InstallStatus::kInvalidJob:
      return kInvalidJob;
    case InstallStatus::kBackupFailed:
      return kBackupFailed;
    case InstallStatus::kInstallFailedRolledBack:
      return kInstallFailedRolledBack;
    case InstallStatus::kInstallFailedRollbackFailed:
      return kInstallFailedRollbackFailed;
    case InstallStatus::kRestartFailedRolledBack:
      return kRestartFailedRolledBack;
    case InstallStatus::kRestartFailedRollbackFailed:
      return kRestartFailedRollbackFailed;
  }
  return kInvalidJob;
}

// Shown only when no launcher can report the failure.
void ShowFailure(const char* problem, const std::filesystem::path& log_file) {
  std::wstring text(problem, problem + std::char_traits<char>::length(problem));
  text += L"\n\nDownload the current release from GitHub and copy the files from its folder into the game folder. Your "
          L"saves and settings are not affected.\n\nLog: " +
          log_file.wstring();
  MessageBoxW(nullptr, text.c_str(), L"Odin Sphere Leifthrasir PC update", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

std::string ArgumentsText(const std::vector<std::string>& arguments) {
  std::string text;
  for (const std::string& argument : arguments) {
    if (!text.empty()) {
      text += ' ';
    }
    text += argument;
  }
  return text;
}

}  // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  int argument_count = 0;
  wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
  if (!arguments) {
    return kBadJob;
  }
  std::filesystem::path job_path;
  bool dialogs = true;
  for (int i = 1; i < argument_count; ++i) {
    if (std::wstring_view(arguments[i]) == L"--job" && i + 1 < argument_count) {
      job_path = std::filesystem::path(arguments[i + 1]);
      ++i;
    } else if (std::wstring_view(arguments[i]) == L"--no-dialog") {
      dialogs = false;
    }
  }
  LocalFree(arguments);
  if (job_path.empty()) {
    return kBadJob;
  }

  std::ofstream log(job_path.parent_path() / "trg-updater.log", std::ios::binary | std::ios::app);
  auto write = [&log](std::string_view text) {
    log << text << '\n';
    log.flush();
  };

  write("trg-updater starting");
  write("helper: " + trg::update::Utf8Path(trg::update::CurrentExecutablePath()));
  write("job: " + trg::update::Utf8Path(job_path));

  std::string error;
  const std::optional<trg::update::UpdateJob> job = trg::update::ReadUpdateJob(job_path, error);
  if (!job) {
    write("job read failed: " + error);
    write("exit code: " + std::to_string(kBadJob));
    return kBadJob;
  }
  if (!job->log_file.empty()) {
    log.close();
    log.open(job->log_file, std::ios::binary | std::ios::app);
  }
  write("install root: " + trg::update::Utf8Path(job->install_dir));
  write("staging root: " + trg::update::Utf8Path(job->staging_dir));
  write("manifest: " + trg::update::Utf8Path(job->manifest_file));
  write("restart executable: " + trg::update::Utf8Path(job->restart_executable));
  write("restart arguments: " + ArgumentsText(job->restart_arguments));
  write("parent pid: " + std::to_string(job->parent_pid));
  if (!trg::update::WaitForProcess(job->parent_pid, 120000, error)) {
    write("parent wait result: failed: " + error);
    write(std::string("failure: ") + trg::update::kFailureParent);
    write("exit code: " + std::to_string(kParentWaitFailed));
    return kParentWaitFailed;
  }
  write("parent wait result: exited");

  trg::update::InstallOptions options;
  options.log = write;
  const trg::update::InstallOutcome outcome = trg::update::InstallFiles(*job, options, true);
  const ExitCode code = CodeFor(outcome.status);
  if (outcome.status == trg::update::InstallStatus::kSuccess) {
    write("install result: success");
    write("update installed and restarted");
    std::error_code ec;
    std::filesystem::remove(job_path, ec);
    write("exit code: " + std::to_string(code));
    return code;
  }

  const bool consistent = trg::update::InstallationIsConsistent(outcome.status);
  write("install result: " + outcome.error);
  if (outcome.system_error) {
    write("system error: " + trg::update::SystemErrorText(outcome.system_error));
  }
  write(std::string("failure: ") + trg::update::FailureReason(outcome) +
        (outcome.file.empty() ? "" : " " + outcome.file));
  write(consistent ? "installation: previous files in place"
                   : "installation: incomplete, backup kept in " + trg::update::Utf8Path(job->backup_dir));
  // Written before the restart, so the restarted launcher reads a finished log.
  write("exit code: " + std::to_string(code));

  if (!consistent) {
    write("previous launcher not restarted: the installation is incomplete");
    if (dialogs) {
      ShowFailure("The update failed and the previous files could not be restored.", job->log_file);
    }
    return code;
  }
  std::string recovery;
  unsigned long recovery_error = 0;
  if (trg::update::LaunchApplication(job->restart_executable, job->restart_arguments, job->install_dir, recovery,
                                     &recovery_error, true)) {
    write("previous launcher restarted");
  } else {
    write("could not restart the previous launcher: " + recovery + " " +
          trg::update::SystemErrorText(recovery_error));
    if (dialogs) {
      ShowFailure("The update was not installed and the launcher could not be reopened.", job->log_file);
    }
  }
  return code;
}
