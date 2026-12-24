#include "other_process.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <cstdlib>
#include <fstream>
#include <unistd.h>
#endif

#include <iterator>
#include <string>
#include <system_error>

namespace osl {

#ifdef _WIN32
bool OtherProcessRunning(const std::filesystem::path& executable) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }
    const std::wstring name = executable.filename().wstring();
    const DWORD self = GetCurrentProcessId();
    bool found = false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == self || _wcsicmp(entry.szExeFile, name.c_str()) != 0) {
            continue;
        }
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) {
            continue;
        }
        wchar_t image[32768];
        DWORD length = static_cast<DWORD>(std::size(image));
        if (QueryFullProcessImageNameW(process, 0, image, &length)) {
            std::error_code ec;
            found = std::filesystem::equivalent(std::filesystem::path(std::wstring(image, length)), executable, ec);
        }
        CloseHandle(process);
    }
    CloseHandle(snapshot);
    return found;
}

bool OtherCopyRunning(const std::filesystem::path& executable) { return OtherProcessRunning(executable); }
#else
bool OtherProcessRunning(const std::filesystem::path& executable) {
    const std::string self = std::to_string(getpid());
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string pid = it->path().filename().string();
        if (pid == self || pid.find_first_not_of("0123456789") != std::string::npos) {
            continue;
        }
        std::error_code link;
        const std::filesystem::path image = std::filesystem::read_symlink(it->path() / "exe", link);
        if (!link && std::filesystem::equivalent(image, executable, link)) {
            return true;
        }
    }
    return false;
}

bool OtherCopyRunning(const std::filesystem::path& executable) {
    if (OtherProcessRunning(executable)) {
        return true;
    }
    const char* appimage = std::getenv("APPIMAGE");
    if (!appimage || !*appimage) {
        return false;
    }
    const std::string self = std::to_string(getpid());
    const std::string wanted = std::string("APPIMAGE=") + appimage;
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string pid = it->path().filename().string();
        if (pid == self || pid.find_first_not_of("0123456789") != std::string::npos) {
            continue;
        }
        std::error_code link;
        if (std::filesystem::read_symlink(it->path() / "exe", link).filename() != executable.filename() || link) {
            continue;
        }
        std::ifstream environment(it->path() / "environ", std::ios::binary);
        for (std::string variable; std::getline(environment, variable, '\0');) {
            if (variable == wanted) {
                return true;
            }
        }
    }
    return false;
}
#endif

} // namespace osl
