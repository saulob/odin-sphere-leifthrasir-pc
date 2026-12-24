#include "updater/update_controller.h"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

#include <trg/download.h>

#include "updater/sha256.h"
#include "updater/update_job.h"
#include "updater/update_paths.h"
#include "updater/update_platform.h"
#include "updater/update_zip.h"

namespace trg::update {

struct UpdateController::CheckOutcome {
  std::optional<Release> release;
  std::optional<ReleaseAsset> asset;
  std::optional<ReleaseAsset> checksum_asset;
  bool ignored = false;
  bool up_to_date = false;
  bool available = false;
};

namespace {

constexpr long long kMaxDownloadBytes = 1ll << 30;
constexpr int kCheckTimeoutMs = 30000;
constexpr int kDownloadTimeoutMs = 30 * 60 * 1000;
constexpr long long kMaxReleaseJsonBytes = 4ll << 20;
constexpr char kHelperLog[] = "trg-updater.log";
constexpr char kReportedMarker[] = "reported";

constexpr char kNotWritableNote[] =
    "Your account cannot write to the game folder. Move the whole folder to one you own, such as a folder in "
    "Documents, then update.";
constexpr char kInUseNote[] =
    "The last update was undone: a program file was in use or protected. Close every copy of the game, then update "
    "again.";
constexpr char kBlockedNote[] =
    "The last update was undone: security software blocked a program file. Check your antivirus history, then update "
    "again.";
constexpr char kDiskFullNote[] = "The last update was undone: the disk is full. Free some space, then update again.";
constexpr char kRestartElevationNote[] =
    "The last update was undone: Windows asked for administrator rights to start the new version (error 740). Download "
    "it and copy the files from its folder into the game folder.";
constexpr char kRestartNote[] =
    "The last update was undone: the new version could not be started. The previous version was kept.";
constexpr char kRollbackNote[] =
    "The last update failed and the previous files could not be restored. Download the current release and copy the "
    "files from its folder into the game folder.";
constexpr char kParentNote[] =
    "The last update did not start: the launcher did not close in time. Nothing was changed.";
constexpr char kInterruptedNote[] =
    "An update was interrupted and some files may be mixed. Download the current release and copy the files from its "
    "folder into the game folder.";
constexpr char kNotStartedNote[] = "The last update did not finish. Nothing was changed.";
constexpr char kFailedNote[] = "The last update failed. About > Diagnostics > Open logs folder has the details.";
#ifdef _WIN32
constexpr char kReadOnlyNote[] =
    "A program file in the game folder is read-only. Clear its Read-only property, then try again.";
constexpr char kHelperElevationNote[] =
    "Windows asked for administrator rights to start the update helper (error 740). Nothing was changed. Download the "
    "new release and copy the files from its folder into the game folder.";
constexpr char kHelperBlockedNote[] =
    "Windows or security software blocked the update helper. Nothing was changed. Check your antivirus history, then "
    "try again.";
#endif

bool IsAllowedHost(const UpdateConfig& config, std::string_view url) {
  return config.url_filter ? config.url_filter(std::string(url)) : UrlHostAllowed(url, config.allowed_hosts);
}

bool IsAllowedDownload(const UpdateConfig& config, std::string_view url) {
  return config.url_filter ? config.url_filter(std::string(url))
                           : UrlAllowed(url, config.allowed_hosts, config.download_url_prefix);
}

trg::HttpOptions HttpOptionsFor(const UpdateConfig& config, const char* operation, int total_timeout_ms,
                                long long max_bytes) {
  trg::HttpOptions options;
  options.user_agent = config.user_agent;
  options.operation = operation;
  options.log = [log = config.log](const std::string& text) {
    if (log) {
      log(text);
    }
  };
  options.allow_url = [hosts = config.allowed_hosts, filter = config.url_filter](const std::string& url) {
    return filter ? filter(url) : UrlHostAllowed(url, hosts);
  };
  options.connect_timeout_ms = config.connect_timeout_ms;
  options.receive_timeout_ms = config.receive_timeout_ms;
  options.total_timeout_ms = total_timeout_ms;
  options.max_bytes = max_bytes;
  options.headers = {
      {"Accept", "application/vnd.github+json"},
      {"X-GitHub-Api-Version", "2022-11-28"},
  };
  return options;
}

bool ReadTextFile(const std::filesystem::path& path, std::string& text, std::string& error) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    error = "Cannot read the release fixture.";
    return false;
  }
  std::ostringstream stream;
  stream << file.rdbuf();
  text = stream.str();
  if (text.size() > size_t(kMaxReleaseJsonBytes)) {
    error = "The release response is too large.";
    return false;
  }
  return true;
}

void Log(const UpdateConfig& config, std::string_view text) {
  if (config.log) {
    config.log(text);
  }
}

std::filesystem::path WorkspaceRoot(const UpdateConfig& config) {
  if (!config.workspace_root.empty()) {
    return config.workspace_root;
  }
  std::error_code ec;
  const std::filesystem::path root = std::filesystem::temp_directory_path(ec);
  return ec ? std::filesystem::path() : root;
}

std::vector<std::filesystem::path> UpdateWorkspaces(const std::filesystem::path& root) {
  std::vector<std::filesystem::path> workspaces;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry_error;
    if (Utf8Path(it->path().filename()).rfind("trg-update-", 0) == 0 &&
        std::filesystem::is_directory(it->symlink_status(entry_error))) {
      workspaces.push_back(it->path());
    }
  }
  return workspaces;
}

std::string HelperLog(const std::filesystem::path& workspace) {
  std::ifstream log(workspace / kHelperLog, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
}

// The helper's log ends with its exit code; a workspace whose update succeeded is no longer needed for diagnosis.
bool UpdateSucceeded(const std::string& log) {
  return log.find("install result: success\n") != std::string::npos && log.ends_with("exit code: 0\n");
}

bool HoldsFiles(const std::filesystem::path& folder) {
  std::error_code ec;
  for (std::filesystem::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry_error;
    if (it->is_regular_file(entry_error)) {
      return true;
    }
  }
  return false;
}

void CleanupStaleWorkspaces(const std::filesystem::path& root) {
  const auto now = std::filesystem::file_time_type::clock::now();
  for (const std::filesystem::path& workspace : UpdateWorkspaces(root)) {
    std::error_code ec;
    const std::filesystem::file_time_type modified = std::filesystem::last_write_time(workspace, ec);
    if (ec) {
      continue;
    }
    // A backup that was never restored may be the only copy of the previous program files.
    const auto kept = std::chrono::hours(HoldsFiles(workspace / "backup") ? 24 * 30 : 24);
    if (modified < now - kept || UpdateSucceeded(HelperLog(workspace))) {
      std::filesystem::remove_all(workspace, ec);
    }
  }
}

const char* PreviousUpdateNotice(const std::string& log) {
  if (log.find("\nexit code: ") == std::string::npos) {
    return log.find("\nreplacing ") != std::string::npos ? kInterruptedNote : kNotStartedNote;
  }
  constexpr std::string_view kField = "\nfailure: ";
  const size_t at = log.find(kField);
  if (at == std::string::npos) {
    return kFailedNote;
  }
  const size_t from = at + kField.size();
  const std::string reason = log.substr(from, log.find_first_of(" \r\n", from) - from);
  const std::pair<std::string_view, const char*> notes[] = {
      {kFailureInUse, kInUseNote},           {kFailureBlocked, kBlockedNote}, {kFailureDiskFull, kDiskFullNote},
      {kFailureElevation, kRestartElevationNote}, {kFailureRestart, kRestartNote},
      {kFailureRollback, kRollbackNote},     {kFailureParent, kParentNote}};
  for (const auto& [name, note] : notes) {
    if (reason == name) {
      return note;
    }
  }
  return kFailedNote;
}

#ifdef _WIN32
// False with the first folder that refuses new files (code set) or read-only program file (code 0).
bool CheckInstallAccess(const std::filesystem::path& install, const std::filesystem::path& manifest,
                        std::filesystem::path& refused, unsigned long& code) {
  code = 0;
  std::ifstream in(manifest, std::ios::binary);
  std::set<std::filesystem::path> folders{install};
  for (std::string line; std::getline(in, line);) {
    if (line.empty()) {
      continue;
    }
    const std::filesystem::path target = install / PathFromUtf8(line);
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::status(target, ec);
    if (!ec && std::filesystem::is_regular_file(status) &&
        (status.permissions() & std::filesystem::perms::owner_write) == std::filesystem::perms::none) {
      refused = target;
      return false;
    }
    std::filesystem::path folder = target.parent_path();
    while (folder != folder.parent_path() && !std::filesystem::is_directory(folder, ec)) {
      folder = folder.parent_path();
    }
    folders.insert(folder);
  }
  for (const std::filesystem::path& folder : folders) {
    if (!CanWriteDirectory(folder, code)) {
      refused = folder;
      return false;
    }
  }
  return true;
}
#endif

std::string DownloadExtension(const std::string& asset_name) {
  const size_t dot = asset_name.rfind('.');
  if (dot == std::string::npos || asset_name.size() - dot > 12) {
    return ".bin";
  }
  const std::string extension = asset_name.substr(dot);
  for (const char c : extension) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.') {
      return ".bin";
    }
  }
  return extension;
}

}  // namespace

bool ShowsUpdateBanner(const UpdateSnapshot& snapshot) {
  return !snapshot.notice.empty() || snapshot.state == UpdateState::kAvailable ||
         snapshot.state == UpdateState::kDownloading || snapshot.state == UpdateState::kVerifying ||
         snapshot.state == UpdateState::kReadyToRestart || snapshot.state == UpdateState::kFailed ||
         (snapshot.state == UpdateState::kChecking && snapshot.manual_check);
}

bool VerifyDownload(const std::filesystem::path& file, std::uint64_t size, const std::string& expected_sha256,
                    std::string& error) {
  std::error_code ec;
  const std::uintmax_t actual_size = std::filesystem::file_size(file, ec);
  if (ec || actual_size != size) {
    error = "The update download is incomplete.";
    return false;
  }
  const std::string actual = Sha256FileHex(file, error);
  if (actual.empty()) {
    return false;
  }
  if (actual != expected_sha256) {
    error = "The downloaded update does not match its SHA-256 checksum.";
    return false;
  }
  return true;
}

UpdateController::WorkspaceCleanup::~WorkspaceCleanup() {
  if (enabled && !path.empty()) {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
}

UpdateController::UpdateController(UpdateConfig config) : config_(std::move(config)) {
  ReportPreviousUpdates();
  CleanupStaleWorkspaces(WorkspaceRoot(config_));
  snapshot_.current_version = config_.current_version;
  snapshot_.install_supported = config_.install_supported;
  snapshot_.install_unsupported_reason = config_.install_unsupported_reason;
  current_version_ = ParseVersion(config_.current_version);
  if (!current_version_) {
    snapshot_.state = UpdateState::kFailed;
    snapshot_.error = "This build's version could not be read.";
    Log(config_, "Update check disabled: invalid local version");
  }
}

UpdateController::~UpdateController() {
  task_.Cancel();
}

void UpdateController::ReportPreviousUpdates() {
  if (config_.package_kind != UpdatePackageKind::kZip || config_.install_dir.empty()) {
    return;
  }
  const std::string this_install = "\ninstall root: " + Utf8Path(config_.install_dir) + "\n";
  std::filesystem::file_time_type newest{};
  for (const std::filesystem::path& workspace : UpdateWorkspaces(WorkspaceRoot(config_))) {
    const std::string log = HelperLog(workspace);
    std::error_code ec;
    if (log.find(this_install) == std::string::npos || UpdateSucceeded(log) ||
        std::filesystem::exists(workspace / kReportedMarker, ec)) {
      continue;
    }
    if (log.find("\nexit code: ") == std::string::npos && IsProgramRunning(workspace / "trg-updater.exe")) {
      continue;
    }
    Log(config_, "The previous update did not succeed; helper log " + Utf8Path(workspace / kHelperLog));
    std::istringstream lines(log);
    for (std::string line; std::getline(lines, line);) {
      Log(config_, "previous update: " + line);
    }
    std::ofstream(workspace / kReportedMarker, std::ios::binary) << "reported\n";
    const std::filesystem::file_time_type written = std::filesystem::last_write_time(workspace / kHelperLog, ec);
    if (snapshot_.notice.empty() || written > newest) {
      newest = written;
      snapshot_.notice = PreviousUpdateNotice(log);
    }
  }
  if (!snapshot_.notice.empty() && config_.keep_log) {
    config_.keep_log();
  }
}

void UpdateController::StartCheck(bool manual) {
  if (!current_version_ || task_kind_ != TaskKind::kNone) {
    return;
  }
  if (snapshot_.state == UpdateState::kAvailable || snapshot_.state == UpdateState::kDownloading ||
      snapshot_.state == UpdateState::kVerifying || snapshot_.state == UpdateState::kReadyToRestart ||
      snapshot_.state == UpdateState::kNoUpdate) {
    return;
  }
  if (snapshot_.state == UpdateState::kChecking) {
    return;
  }

  snapshot_.state = UpdateState::kChecking;
  snapshot_.manual_check = manual;
  snapshot_.error.clear();
  snapshot_.progress = -1.0f;
  snapshot_.retry_available = false;
  snapshot_.retry_check = false;
  retry_kind_ = RetryKind::kCheck;
  check_outcome_ = std::make_shared<CheckOutcome>();
  task_kind_ = TaskKind::kCheck;

  const UpdateConfig config = config_;
  const SemanticVersion current = *current_version_;
  const std::shared_ptr<CheckOutcome> outcome = check_outcome_;
  const bool started = task_.Start("Checking for updates...", [config, current, outcome](trg::Task& task) {
    std::string json;
    std::string error;
    if (config.release_json_override) {
      if (!ReadTextFile(*config.release_json_override, json, error)) {
        return error;
      }
    } else {
      if (!IsAllowedHost(config, config.releases_url)) {
        return std::string("The update address is not secure.");
      }
      error = trg::HttpGet(config.releases_url, json, &task,
                           HttpOptionsFor(config, "release metadata", kCheckTimeoutMs, kMaxReleaseJsonBytes));
      if (!error.empty()) {
        return error;
      }
    }

    const std::optional<Release> release = ParseRelease(json, &error);
    if (!release) {
      return error.empty() ? std::string("The update response could not be read.") : error;
    }
    outcome->release = *release;
    if (!IsInstallableRelease(*release)) {
      outcome->ignored = true;
      return std::string();
    }
    if (SemanticVersion::Compare(release->version, current) <= 0) {
      outcome->up_to_date = true;
      return std::string();
    }
    if (!config.asset_name) {
      return std::string("The updater has no package name for this build.");
    }
    const std::string name = config.asset_name(release->version);
    if (name.empty()) {
      return std::string("The updater has no package name for this build.");
    }
    const ReleaseAsset* asset = FindAsset(*release, name);
    if (!asset) {
      return "The latest release does not include " + name + ".";
    }
    if (!IsAllowedDownload(config, asset->download_url)) {
      return std::string("The update package address is not secure.");
    }
    if (asset->size == 0 || asset->size > std::uint64_t(kMaxDownloadBytes)) {
      return std::string("The update package has an invalid size.");
    }
    outcome->asset = *asset;
    if (config.checksum_asset_name) {
      const std::string checksum_name = config.checksum_asset_name(release->version);
      if (!checksum_name.empty()) {
        if (const ReleaseAsset* found = FindAsset(*release, checksum_name); found) {
          if (!IsAllowedDownload(config, found->download_url)) {
            return std::string("The checksum address is not secure.");
          }
          outcome->checksum_asset = *found;
        }
      }
    }
    outcome->available = true;
    return std::string();
  });
  if (!started) {
    task_kind_ = TaskKind::kNone;
    Fail("The update check could not start.", RetryKind::kCheck, true);
  }
}

void UpdateController::FinishCheck(trg::Task::State state, const std::string& error) {
  const bool manual = snapshot_.manual_check;
  snapshot_.manual_check = false;
  // The automatic check stays quiet while there is no public release, GitHub is unreachable or rate-limited;
  // only a check the player asked for reports the failure.
  const auto check_failed = [&](const std::string& why) {
    if (manual) {
      Fail(why, RetryKind::kCheck, true);
      return;
    }
    snapshot_.state = UpdateState::kIdle;
    snapshot_.error.clear();
    snapshot_.progress = -1.0f;
    snapshot_.retry_available = false;
    Log(config_, "Update check skipped: " + why);
  };
  const std::shared_ptr<CheckOutcome> outcome = std::move(check_outcome_);
  if (state == trg::Task::State::kFailed || state == trg::Task::State::kCancelled || !outcome) {
    check_failed(error.empty() ? "The update check failed." : error);
    return;
  }
  if (!outcome->release) {
    check_failed("The update check failed.");
    return;
  }

  release_ = std::move(outcome->release);
  if (outcome->ignored || outcome->up_to_date || !outcome->available) {
    asset_.reset();
    checksum_asset_.reset();
    snapshot_.state = UpdateState::kNoUpdate;
    snapshot_.progress = -1.0f;
    snapshot_.error.clear();
    snapshot_.retry_available = false;
    Log(config_, "No update available");
    return;
  }

  asset_ = std::move(outcome->asset);
  checksum_asset_ = std::move(outcome->checksum_asset);
  snapshot_.state = UpdateState::kAvailable;
  snapshot_.latest_version = release_->version.ToString();
  snapshot_.release_url = IsAllowedHost(config_, release_->html_url) ? release_->html_url : std::string();
  snapshot_.asset_name = asset_->name;
  snapshot_.progress = -1.0f;
  snapshot_.error.clear();
  snapshot_.retry_available = false;
  Log(config_, "Update available: " + snapshot_.latest_version + " (current " + snapshot_.current_version + ")");
}

void UpdateController::StartDownload() {
  if (task_kind_ != TaskKind::kNone || !release_ || !asset_) {
    return;
  }
  if (!config_.install_supported) {
    Fail(config_.install_unsupported_reason.empty() ? "Automatic installation is not available in this build."
                                                    : config_.install_unsupported_reason,
         RetryKind::kCheck, false);
    return;
  }

  const std::string package_root =
      config_.package_root ? config_.package_root(release_->version) : std::string();
  if (config_.package_kind == UpdatePackageKind::kZip && package_root.empty()) {
    Fail("The updater has no package folder name for this build.", RetryKind::kCheck, false);
    return;
  }

  snapshot_.notice.clear();
  unsigned long code = 0;
  if (config_.package_kind == UpdatePackageKind::kZip && !CanWriteDirectory(config_.install_dir, code)) {
    Log(config_, "Update not started: cannot write to " + Utf8Path(config_.install_dir) + " (" + SystemErrorText(code) +
                     "); nothing was changed");
    Fail(kNotWritableNote, RetryKind::kDownload, false);
    return;
  }

  std::string error;
  if (!MakeWorkspace(error)) {
    Fail(error, RetryKind::kDownload, false);
    return;
  }
  download_path_ = workspace_ / ("update" + DownloadExtension(asset_->name));
  staging_path_ = workspace_ / "staging";
  staging_content_path_ = staging_path_ / PathFromUtf8(package_root);
  backup_path_ = workspace_ / "backup";
  manifest_path_ = workspace_ / "manifest.txt";
  worker_phase_ = 0;
  snapshot_.state = UpdateState::kDownloading;
  snapshot_.progress = 0.0f;
  snapshot_.error.clear();
  snapshot_.retry_available = false;
  task_kind_ = TaskKind::kDownload;

  const UpdateConfig config = config_;
  const ReleaseAsset asset = *asset_;
  const std::optional<ReleaseAsset> checksum_asset = checksum_asset_;
  const std::filesystem::path download_path = download_path_;
  const std::filesystem::path staging_path = staging_path_;
  const std::filesystem::path manifest_path = manifest_path_;

  const bool started = task_.Start("Downloading update...", [this, config, asset, checksum_asset, download_path,
                                                               staging_path, package_root,
                                                               manifest_path](trg::Task& task) {
    std::string expected;
    if (config.sha256_override && !config.sha256_override->empty()) {
      if (!IsValidSha256(*config.sha256_override)) {
        return std::string("The update test checksum is not valid.");
      }
      expected = NormalizeSha256(*config.sha256_override);
    } else if (const std::optional<std::string> digest = asset.sha256(); digest) {
      expected = *digest;
    } else if (checksum_asset) {
      std::string checksum;
      std::string error = trg::HttpGet(checksum_asset->download_url, checksum, &task,
                                       HttpOptionsFor(config, "checksum", 20000, 64ll << 10));
      if (!error.empty()) {
        return error;
      }
      const std::optional<std::string> trusted = TrustedChecksum(checksum, *checksum_asset, error);
      if (!trusted) {
        return error;
      }
      expected = *trusted;
    } else {
      return std::string("The release does not provide a trusted SHA-256 checksum.");
    }

    trg::HttpOptions download_options = HttpOptionsFor(config, "update package", kDownloadTimeoutMs, kMaxDownloadBytes);
    download_options.progress_total = static_cast<long long>(asset.size);
    download_options.max_bytes = static_cast<long long>(asset.size) + (1ll << 20);
    std::string error = trg::DownloadFile(task, asset.download_url, Utf8Path(download_path), download_options);
    if (!error.empty()) {
      return error;
    }

    if (!VerifyDownload(download_path, asset.size, expected, error)) {
      return error;
    }

    worker_phase_ = 1;
    if (config.package_kind == UpdatePackageKind::kZip) {
      ZipLimits limits;
      if (!ExtractZip(download_path, staging_path, limits, error)) {
        return error;
      }
      std::filesystem::path content_root;
      if (!ResolveStagingRoot(staging_path, package_root, config.required_staged_files, content_root, error)) {
        return error;
      }
      if (!ValidateStaging(content_root, config.required_staged_files, error)) {
        return error;
      }
      const std::vector<std::string> files = ListStagingFiles(content_root, error);
      if (!error.empty()) {
        return error;
      }
      std::ofstream manifest(manifest_path, std::ios::binary | std::ios::trunc);
      if (!manifest) {
        return std::string("Cannot write the update manifest.");
      }
      for (const std::string& file : files) {
        manifest << file << '\n';
      }
      manifest.close();
      if (!manifest) {
        return std::string("Cannot write the update manifest.");
      }
    }
    return std::string();
  });
  if (!started) {
    task_kind_ = TaskKind::kNone;
    CleanupWorkspace();
    Fail("The update download could not start.", RetryKind::kDownload, false);
  }
}

void UpdateController::FinishDownload(trg::Task::State state, const std::string& error) {
  snapshot_.manual_check = false;
  if (state != trg::Task::State::kDone || !error.empty()) {
    CleanupWorkspace();
    Fail(error.empty() ? "The update download failed." : error, RetryKind::kDownload, false);
    return;
  }
  snapshot_.state = UpdateState::kReadyToRestart;
  snapshot_.progress = 1.0f;
  snapshot_.error.clear();
  snapshot_.retry_available = false;
  Log(config_, "Update downloaded and verified: " + snapshot_.latest_version);
}

bool UpdateController::Retry() {
  if (snapshot_.state != UpdateState::kFailed) {
    return false;
  }
  switch (retry_kind_) {
    case RetryKind::kCheck:
      StartCheck(true);
      return false;
    case RetryKind::kDownload:
      StartDownload();
      return false;
    case RetryKind::kInstall:
      return BeginInstall();
  }
  return false;
}

bool UpdateController::BeginInstall() {
  if (snapshot_.state != UpdateState::kReadyToRestart &&
      !(snapshot_.state == UpdateState::kFailed && retry_kind_ == RetryKind::kInstall)) {
    return false;
  }
  if (!config_.install_supported) {
    snapshot_.state = UpdateState::kFailed;
    snapshot_.error = config_.install_unsupported_reason.empty()
                          ? "Automatic installation is not available in this build."
                          : config_.install_unsupported_reason;
    snapshot_.retry_available = false;
    return false;
  }

  std::string error;
  if (config_.package_kind == UpdatePackageKind::kZip) {
#ifdef _WIN32
    const std::filesystem::path helper_source = config_.install_dir / "trg-updater.exe";
    const std::filesystem::path helper = workspace_ / "trg-updater.exe";
    std::filesystem::path refused;
    unsigned long code = 0;
    if (!CheckInstallAccess(config_.install_dir, manifest_path_, refused, code)) {
      Log(config_, "Update not installed: cannot replace " + Utf8Path(refused) + " (" +
                       (code ? SystemErrorText(code) : std::string("read-only")) + "); nothing was changed");
      Fail(code ? kNotWritableNote : kReadOnlyNote, RetryKind::kInstall, false);
      return false;
    }
    std::error_code ec;
    std::filesystem::copy_file(helper_source, helper, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
      Log(config_, "Cannot copy " + Utf8Path(helper_source) + " to " + Utf8Path(helper) + ": " + ec.message());
      Fail("The update helper is missing from this installation.", RetryKind::kInstall, false);
      return false;
    }
    UpdateJob job;
    job.parent_pid = CurrentProcessId();
    job.install_dir = config_.install_dir;
    job.staging_dir = staging_content_path_;
    job.backup_dir = backup_path_;
    job.manifest_file = manifest_path_;
    job.restart_executable = config_.restart_executable;
    job.restart_arguments = config_.restart_arguments;
    job.log_file = workspace_ / "trg-updater.log";
    const std::filesystem::path job_file = workspace_ / "job.txt";
    if (!WriteUpdateJob(job_file, job, error)) {
      Fail(error, RetryKind::kInstall, false);
      return false;
    }
    Log(config_, "Starting update helper " + Utf8Path(helper) + " (log " + Utf8Path(job.log_file) + ")");
    Log(config_, "Update target " + Utf8Path(job.install_dir) + ", restart " + Utf8Path(job.restart_executable));
    code = 0;
    if (!LaunchUpdateHelper(helper, job_file, error, &code)) {
      if (code) {
        Log(config_, "Update helper start failed: " + SystemErrorText(code) + "; nothing was changed");
      }
      if (code == kErrorElevationRequired) {
        error = kHelperElevationNote;
      } else if (IsBlockedError(code) || IsFileBusyError(code)) {
        error = kHelperBlockedNote;
      }
      Fail(error, RetryKind::kInstall, false);
      return false;
    }
    install_started_ = true;
    cleanup_.enabled = false;
    Log(config_, "Update helper started");
    return true;
#else
    Fail("The update helper is only used on Windows.", RetryKind::kInstall, false);
    return false;
#endif
  }

  if (!ApplyAppImageUpdate(download_path_, config_.appimage_path, config_.restart_arguments, error)) {
    Fail(error, RetryKind::kInstall, false);
    return false;
  }
  Log(config_, "Updated AppImage started");
  return true;
}

void UpdateController::Cancel() {
  task_.Cancel();
}

void UpdateController::Poll() {
  if (task_kind_ == TaskKind::kNone) {
    return;
  }
  if (task_.running()) {
    if (task_kind_ == TaskKind::kCheck) {
      snapshot_.state = UpdateState::kChecking;
      snapshot_.progress = task_.fraction();
    } else {
      snapshot_.state = worker_phase_.load(std::memory_order_acquire) == 0 ? UpdateState::kDownloading
                                                                            : UpdateState::kVerifying;
      snapshot_.progress = task_.fraction();
    }
    return;
  }

  const TaskKind kind = task_kind_;
  task_kind_ = TaskKind::kNone;
  std::string error;
  const trg::Task::State state = task_.Finish(&error);
  if (kind == TaskKind::kCheck) {
    FinishCheck(state, error);
  } else {
    FinishDownload(state, error);
  }
}

void UpdateController::Fail(std::string error, RetryKind retry, bool check_failure) {
  snapshot_.state = UpdateState::kFailed;
  snapshot_.manual_check = false;
  snapshot_.error = std::move(error);
  snapshot_.progress = -1.0f;
  snapshot_.retry_available = true;
  snapshot_.retry_check = check_failure;
  retry_kind_ = retry;
  Log(config_, "Update error: " + snapshot_.error);
  if (!check_failure && config_.keep_log) {
    config_.keep_log();
  }
}

bool UpdateController::MakeWorkspace(std::string& error) {
  CleanupWorkspace();
  std::error_code ec;
  const std::filesystem::path root = WorkspaceRoot(config_);
  if (root.empty()) {
    error = "Cannot find a temporary folder for the update.";
    return false;
  }
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  std::filesystem::path workspace;
  bool found = false;
  for (int attempt = 0; attempt < 1000; ++attempt) {
    workspace = root / ("trg-update-" + std::to_string(CurrentProcessId()) + "-" + std::to_string(now) +
                        (attempt == 0 ? std::string() : "-" + std::to_string(attempt)));
    if (!std::filesystem::exists(workspace, ec) && !ec) {
      found = true;
      break;
    }
    ec.clear();
  }
  if (!found) {
    error = "Cannot find a free temporary folder for the update.";
    return false;
  }
  if (PathIsWithin(workspace, config_.install_dir) || PathIsWithin(config_.install_dir, workspace)) {
    error = "The update workspace cannot be inside the installation.";
    return false;
  }
  std::filesystem::create_directories(workspace / "staging", ec);
  if (ec) {
    std::filesystem::remove_all(workspace, ec);
    error = "Cannot create the update workspace.";
    return false;
  }
  std::filesystem::create_directories(workspace / "backup", ec);
  if (ec) {
    std::filesystem::remove_all(workspace, ec);
    error = "Cannot create the update workspace.";
    return false;
  }
  workspace_ = workspace;
  cleanup_.path = workspace;
  cleanup_.enabled = true;
  return true;
}

void UpdateController::CleanupWorkspace() {
  if (install_started_) {
    return;
  }
  if (!workspace_.empty()) {
    std::error_code ec;
    std::filesystem::remove_all(workspace_, ec);
  }
  workspace_.clear();
  download_path_.clear();
  staging_path_.clear();
  staging_content_path_.clear();
  backup_path_.clear();
  manifest_path_.clear();
  cleanup_.path.clear();
  cleanup_.enabled = false;
}

}  // namespace trg::update
