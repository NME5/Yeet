#include "NginxService.h"
#include "ConfigManager.h"
#include "Log.h"

#include <limits>

namespace yeet {
namespace {
constexpr DWORD commandTimeout = 5000;
constexpr DWORD startupObservation = 3000; // Covers the usual bind retry window.
constexpr DWORD shutdownTimeout = 10000;

std::wstring failure(const std::wstring& operation, DWORD error) {
    return operation + L"\n" + win32Error(error);
}
}

NginxService::NginxService(const ServiceConfig& config)
    : directory_(config.workingDirectory), executable_(config.executable),
      pidPath_(directory_ + L"\\logs\\yeet-nginx.pid"), extraArguments_(config.arguments),
      accessLog_(ConfigLoader::defaultPath().parent_path() / L"logs/nginx-access.log") {}

std::wstring NginxService::arguments() const {
    // Relative paths are resolved from our explicit working directory. A global
    // pid directive isolates Yeet from stock/manual logs/nginx.pid instances.
    // A conflicting pid directive in the config is rejected by nginx -t.
    // Windows Nginx does not reliably expand a relative prefix in FastCGI
    // variables. Supply an absolute prefix so PHP receives absolute script paths.
    const auto prefix = std::filesystem::path(directory_).generic_wstring() + L"/";
    return L"-p \"" + prefix + L"\" -c conf/nginx.conf -e logs/yeet-nginx-error.log -g \"pid logs/yeet-nginx.pid;\" " + extraArguments_;
}

std::wstring NginxService::diagnostic(const std::wstring& message) const {
    return message + L"\nCheck " + directory_ + L"\\logs\\yeet-nginx-error.log"
        L" (and any error_log configured in conf/nginx.conf).";
}

UniqueHandle NginxService::readPid(DWORD& pid, DWORD& error, bool forRemoval) const {
    // Keep this read-only handle open through the signal command. Denying write
    // and delete sharing prevents a different PID replacing the checked target.
    UniqueHandle file(CreateFileW(pidPath_.c_str(), GENERIC_READ | (forRemoval ? DELETE : 0), FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) { error = GetLastError(); return file; }
    char text[32]{};
    DWORD count = 0;
    if (!ReadFile(file.get(), text, sizeof(text), &count, nullptr)) {
        error = GetLastError();
        return UniqueHandle{};
    }
    pid = 0;
    DWORD index = 0;
    while (index < count && text[index] >= '0' && text[index] <= '9') {
        const DWORD digit = static_cast<DWORD>(text[index++] - '0');
        if (pid > (std::numeric_limits<DWORD>::max() - digit) / 10) {
            error = ERROR_INVALID_DATA;
            return UniqueHandle{};
        }
        pid = pid * 10 + digit;
    }
    const bool digits = index != 0;
    while (index < count && (text[index] == '\r' || text[index] == '\n' || text[index] == ' ')) ++index;
    if (!digits || pid == 0 || index != count || count == sizeof(text)) {
        error = ERROR_INVALID_DATA;
        return UniqueHandle{};
    }
    error = ERROR_SUCCESS;
    return file;
}

bool NginxService::runCommand(const std::wstring& extra, std::wstring& message) const {
    Process command;
    DWORD error = 0;
    if (!command.start(executable_, std::wstring(arguments()) + extra, directory_, error)) {
        message = failure(L"Could not launch nginx" + extra + L" from " + executable_, error);
        return false;
    }
    DWORD code = 0;
    if (!command.waitForExit(commandTimeout, code, error)) {
        message = diagnostic(failure(L"nginx" + extra + L" did not finish.", error));
        // Only the exact short-lived control/config-check child can be forced.
        DWORD cleanup = 0;
        if (!command.stop(commandTimeout, cleanup))
            message += L"\n" + failure(L"Could not stop control process PID " + std::to_wstring(command.pid()), cleanup);
        return false;
    }
    if (code != 0) {
        message = diagnostic(L"nginx" + extra + L" failed (exit code " + std::to_wstring(code) + L").");
        return false;
    }
    return true;
}

bool NginxService::prepareStart(std::wstring& message) const {
    const DWORD attributes = GetFileAttributesW(executable_.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        const DWORD error = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_BAD_EXE_FORMAT;
        message = failure(L"Nginx is missing or invalid: " + executable_ +
            L"\nCheck the installed runtime and yeet.ini selection.", error);
        return false;
    }
    DWORD pid = 0, error = 0;
    auto existing = readPid(pid, error);
    // A previous nginx -t or an interrupted startup can leave an empty PID
    // file. It cannot identify a running master, so remove only that empty
    // artifact while holding a handle that denies concurrent writes/deletes.
    if (!existing && error == ERROR_INVALID_DATA) {
        UniqueHandle empty(CreateFileW(pidPath_.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!empty) {
            error = GetLastError();
        } else {
            LARGE_INTEGER size{};
            FILE_DISPOSITION_INFO deletion{TRUE};
            if (!GetFileSizeEx(empty.get(), &size)) error = GetLastError();
            else if (size.QuadPart != 0) error = ERROR_INVALID_DATA;
            else if (!SetFileInformationByHandle(empty.get(), FileDispositionInfo, &deletion, sizeof(deletion)))
                error = GetLastError();
            else error = ERROR_FILE_NOT_FOUND;
        }
    }
    if (existing || (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)) {
        message = failure(L"Refusing to start: reserved Nginx PID file already exists or cannot be validated: " +
            pidPath_ + L"\nResolve the existing instance before starting another.", existing ? ERROR_ALREADY_EXISTS : error);
        return false;
    }
    const bool valid = runCommand(L" -t", message);
    // nginx -t can create an empty PID file. It was absent before our check;
    // remove only that empty artifact, pinning the file through deletion.
    UniqueHandle checked(CreateFileW(pidPath_.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!checked) {
        error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return valid;
    } else {
        LARGE_INTEGER size{};
        FILE_DISPOSITION_INFO deletion{TRUE};
        if (!GetFileSizeEx(checked.get(), &size)) error = GetLastError();
        else if (size.QuadPart != 0) error = ERROR_INVALID_DATA;
        else if (!SetFileInformationByHandle(checked.get(), FileDispositionInfo, &deletion, sizeof(deletion)))
            error = GetLastError();
        else return valid;
    }
    if (!message.empty()) message += L"\n";
    message += failure(L"Could not safely remove the configuration check's PID file.", error);
    return false;
}

bool NginxService::verifyStarted(Process& master, std::wstring& message) const {
    DWORD code = 0, error = 0;
    if (master.waitForExit(startupObservation, code, error)) {
        message = diagnostic(L"Nginx exited during startup (exit code " + std::to_wstring(code) +
            L"). Check the configuration and whether its listen port is occupied.");
        return false;
    }
    if (error != ERROR_TIMEOUT) {
        message = failure(L"Could not observe the Nginx master.", error);
        return false;
    }
    DWORD pid = 0;
    auto record = readPid(pid, error);
    if (!record || pid != master.pid()) {
        message = failure(L"Nginx did not establish a matching master PID file; its identity is retained.",
            record ? ERROR_INVALID_DATA : error);
        return false;
    }
    if (!master.isRunning(&error)) {
        message = diagnostic(failure(L"The Nginx master exited during startup.",
            error ? error : ERROR_PROCESS_ABORTED));
        return false;
    }
    return true;
}

bool NginxService::removePid(DWORD expectedPid, std::wstring& message) const {
    DWORD pid = 0, error = 0;
    auto file = readPid(pid, error, true);
    if (!file && error == ERROR_FILE_NOT_FOUND) return true;
    if (!file || pid != expectedPid) {
        message = failure(L"Refusing to remove an unverified Nginx PID file.", file ? ERROR_INVALID_DATA : error);
        return false;
    }
    FILE_DISPOSITION_INFO deletion{TRUE};
    if (!SetFileInformationByHandle(file.get(), FileDispositionInfo, &deletion, sizeof(deletion))) {
        message = failure(L"Nginx stopped, but its PID file could not be removed.", GetLastError());
        return false;
    }
    return true;
}

bool NginxService::pidFileAbsent(DWORD& error) const noexcept {
    if (GetFileAttributesW(pidPath_.c_str()) != INVALID_FILE_ATTRIBUTES) {
        error = ERROR_ALREADY_EXISTS;
        return false;
    }
    error = GetLastError();
    if (error != ERROR_FILE_NOT_FOUND) return false;
    error = ERROR_SUCCESS;
    return true;
}

bool NginxService::stop(Process& master, std::wstring& message) const {
    DWORD pid = 0, error = 0;
    auto record = readPid(pid, error);
    if (!record || pid != master.pid()) {
        message = failure(L"Refusing to signal Nginx: the PID file does not match the managed master.",
            record ? ERROR_INVALID_DATA : error);
        return false;
    }
    if (!master.isRunning(&error)) {
        message = failure(L"The managed Nginx master exited before shutdown.", error ? error : ERROR_PROCESS_ABORTED);
        return false;
    }
    if (!runCommand(L" -s quit", message)) return false;
    record.reset(); // Let the master delete its PID file as it drains its workers.
    DWORD code = 0;
    if (!master.waitForExit(shutdownTimeout, code, error)) {
        message = diagnostic(failure(L"Nginx has not completed graceful shutdown. Identity retained; retry stop later.", error));
        // Killing only a master could strand workers. No name-based or tree kill.
        return false;
    }
    if (code != 0) {
        message = diagnostic(L"Nginx master exited abnormally during shutdown (exit code " + std::to_wstring(code) + L"). Identity retained.");
        return false;
    }
    // If the master exited before the control child, our PID lock may have
    // briefly prevented deletion. Remove only the checked, now-stopped PID.
    if (!removePid(master.pid(), message)) return false;
    master.reset();
    return true;
}

void NginxService::prepareConfig(const std::filesystem::path& root, const AppSettings& settings, bool running) const {
    const bool managed = ConfigManager::prepareNginx(root, directory_, settings, false,
        [this](const std::filesystem::path& candidate) {
            Process check;
            const auto prefix = std::filesystem::path(directory_).generic_wstring() + L"/";
            const auto args = L"-p \"" + prefix + L"\" -c \"" + candidate.generic_wstring() +
                L"\" -e logs/yeet-nginx-error.log -g \"pid logs/yeet-nginx-test.pid;\" " + extraArguments_ + L" -t";
            DWORD error = 0;
            if (!check.start(executable_, args, directory_, error))
                throw ConfigError{failure(L"Could not start Nginx configuration check.", error)};
            DWORD code = 0;
            if (!check.waitForExit(commandTimeout, code, error)) {
                DWORD ignored = 0;
                check.stop(commandTimeout, ignored);
                throw ConfigError{diagnostic(failure(L"Nginx configuration check did not finish.", error))};
            }
            if (code != 0) throw ConfigError{diagnostic(L"The generated Nginx configuration failed validation.")};
        });
    if (managed && running) {
        std::wstring message;
        if (!runCommand(L" -s reload", message)) throw ConfigError{std::move(message)};
    } else if (running) {
        std::wstring message;
        if (!reload(message)) throw ConfigError{std::move(message)};
    }
}

bool NginxService::reload(std::wstring& message) const {
    if (!runCommand(L" -t", message)) return false;
    return runCommand(L" -s reload", message);
}

bool NginxService::accessLogNeedsRotation() const noexcept {
    constexpr ULONGLONG limit = 8 * 1024 * 1024;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(accessLog_.c_str(), GetFileExInfoStandard, &data)) return false;
    const auto size = (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return size >= limit;
}

void NginxService::rotateAccessLog(Process* master) const {
    DWORD pid = 0, error = 0;
    UniqueHandle record;
    if (master) {
        record = readPid(pid, error);
        if (!record || pid != master->pid() || !master->isRunning()) return;
    }
    auto backup = accessLog_;
    backup += L".1";
    if (!MoveFileExW(accessLog_.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        logEvent(L"[WARN] Could not rotate Nginx access log.");
        return;
    }
    if (!master) return;

    std::wstring message;
    if (!runCommand(L" -s reopen", message)) {
        MoveFileExW(backup.c_str(), accessLog_.c_str(), 0);
        logEvent(L"[WARN] Could not reopen Nginx access log after rotation.");
    }
}
} // namespace yeet
