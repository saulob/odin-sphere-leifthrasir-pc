#include "save_file_io.h"

#include <algorithm>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace osl {
namespace {

fs::path TemporaryBeside(const fs::path& target) {
    fs::path temporary = target;
    temporary += ".osl-tmp"; // src/runtime_file.c's name, so either side reuses what an interrupted write left
    return temporary;
}

#ifdef _WIN32

bool WriteFlushed(const fs::path& path, std::span<const uint8_t> bytes, bool must_be_new, const fs::path&) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, must_be_new ? CREATE_NEW : CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    size_t done = 0;
    bool ok = true;
    while (ok && done < bytes.size()) {
        DWORD written = 0;
        const DWORD part = DWORD(std::min<size_t>(bytes.size() - done, 1u << 20));
        ok = WriteFile(file, bytes.data() + done, part, &written, nullptr) && written > 0;
        done += written;
    }
    ok = ok && FlushFileBuffers(file);
    ok = CloseHandle(file) && ok;
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

// Scanners and sync clients hold new files for a moment, and a read-only file cannot be replaced.
bool MoveOver(const fs::path& from, const fs::path& to) {
    constexpr int kAttempts = 10;
    constexpr DWORD kRetryMilliseconds = 50;
    DWORD cleared = 0;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD error = GetLastError();
        if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) break;
        const DWORD attributes = GetFileAttributesW(to.c_str());
        if (!cleared && attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) &&
            SetFileAttributesW(to.c_str(), attributes & ~DWORD(FILE_ATTRIBUTE_READONLY))) {
            cleared = attributes;
            continue;
        }
        Sleep(kRetryMilliseconds);
    }
    if (cleared) SetFileAttributesW(to.c_str(), cleared);
    return false;
}

#else

void SyncFolder(const fs::path& folder) {
    const int descriptor = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (descriptor < 0) return;
    fsync(descriptor);
    close(descriptor);
}

bool WriteFlushed(const fs::path& path, std::span<const uint8_t> bytes, bool must_be_new, const fs::path& like) {
    const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | (must_be_new ? O_EXCL : O_TRUNC), 0644);
    if (file < 0) return false;
    struct stat existing;
    bool ok = like.empty() || stat(like.c_str(), &existing) != 0 || fchmod(file, (existing.st_mode & 0777) | S_IWUSR) == 0;
    size_t done = 0;
    while (ok && done < bytes.size()) {
        const ssize_t written = write(file, bytes.data() + done, bytes.size() - done);
        if (written < 0 && errno == EINTR) continue;
        ok = written > 0;
        if (ok) done += size_t(written);
    }
    ok = ok && fsync(file) == 0;
    ok = close(file) == 0 && ok;
    if (!ok) unlink(path.c_str());
    else if (must_be_new) SyncFolder(path.parent_path());
    return ok;
}

bool MoveOver(const fs::path& from, const fs::path& to) {
    if (rename(from.c_str(), to.c_str()) != 0) return false;
    SyncFolder(to.parent_path());
    return true;
}

#endif

bool ReadsBackAs(const fs::path& path, std::span<const uint8_t> bytes) {
    std::vector<uint8_t> copy;
    return ReadFileLimited(path, bytes.size(), copy) == FileRead::kOk && std::ranges::equal(copy, bytes);
}

} // namespace

FileRead ReadFileLimited(const fs::path& path, size_t limit, std::vector<uint8_t>& out) {
    out.clear();
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return FileRead::kUnreadable;
    const uintmax_t size = fs::file_size(path, ec);
    if (ec) return FileRead::kUnreadable;
    if (size > limit) return FileRead::kTooLarge;
    std::ifstream in(path, std::ios::binary);
    if (!in) return FileRead::kUnreadable;
    out.resize(size_t(size));
    in.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    if (size_t(in.gcount()) == out.size()) return FileRead::kOk;
    out.clear();
    return FileRead::kUnreadable;
}

bool WriteNewFile(const fs::path& path, std::span<const uint8_t> bytes) {
    if (!WriteFlushed(path, bytes, true, {})) return false;
    if (ReadsBackAs(path, bytes)) return true;
    std::error_code ec;
    fs::remove(path, ec);
    return false;
}

FileReplace ReplaceFileContents(const fs::path& target, std::span<const uint8_t> bytes) {
    std::error_code ec;
    fs::path file = target;
    if (fs::is_symlink(fs::symlink_status(target, ec))) {
        if (const fs::path linked = fs::weakly_canonical(target, ec); !ec) file = linked;
    }
    const fs::path temporary = TemporaryBeside(file);
    if (!WriteFlushed(temporary, bytes, false, file)) return FileReplace::kWriteFailed;
    if (!ReadsBackAs(temporary, bytes)) {
        fs::remove(temporary, ec);
        return FileReplace::kWriteFailed;
    }
    if (MoveOver(temporary, file)) return FileReplace::kOk;
    fs::remove(temporary, ec);
    return FileReplace::kReplaceFailed;
}

} // namespace osl
