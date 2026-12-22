#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "updater/update_job.h"

namespace trg::update {

enum class InstallStatus {
  kSuccess,
  kInvalidJob,
  kBackupFailed,
  kInstallFailedRolledBack,
  kInstallFailedRollbackFailed,
  kRestartFailedRolledBack,
  kRestartFailedRollbackFailed,
};

struct InstallOutcome {
  InstallStatus status = InstallStatus::kInvalidJob;
  std::string error;
  unsigned long system_error = 0;
  std::string file;
};

struct InstallOptions {
  std::function<bool(const std::filesystem::path& from, const std::filesystem::path& to)> replace;
  std::function<void(std::string_view)> log;
  int busy_retries = 20;
  int busy_delay_ms = 250;
};

bool ValidateInstallJob(const UpdateJob& job, std::string& error);
// False when a failed rollback left a mix of old and new files.
bool InstallationIsConsistent(InstallStatus status);
const char* FailureReason(const InstallOutcome& outcome);
InstallOutcome InstallFiles(const UpdateJob& job, const InstallOptions& options, bool restart);

}  // namespace trg::update
