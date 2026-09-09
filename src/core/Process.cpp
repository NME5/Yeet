#include "Process.h"

#include <string>

namespace yeet {
namespace {

std::wstring quoteExecutable(const std::wstring& executable) {
    // lpApplicationName selects the executable. The quoted first argument only gives
    // the child process a conventional argv[0], even when its path contains spaces.
    std::wstring result;
    result.reserve(executable.size() + 2);
    result += L'"';
    result += executable;
    result += L'"';
    return result;
}

unsigned long long fileTimeValue(const FILETIME& time) noexcept {
    ULARGE_INTEGER value{};
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    return value.QuadPart;
}

} // namespace

Process::Process(Process&& other) noexcept
    : handle_(std::move(other.handle_)), processId_(std::exchange(other.processId_, 0)) {}

Process& Process::operator=(Process&& other) noexcept {
    if (this != &other) {
        handle_ = std::move(other.handle_);
        processId_ = std::exchange(other.processId_, 0);
    }
    return *this;
}

bool Process::start(const std::wstring& executable, const std::wstring& arguments,
    const std::wstring& workingDirectory, DWORD& error) {
    if (isRunning(&error)) {
        error = ERROR_ALREADY_EXISTS;
        return false;
    }
    if (error != ERROR_SUCCESS) return false;
    reset();

    if (executable.empty() || executable.find(L'"') != std::wstring::npos ||
        executable.find(L'\0') != std::wstring::npos ||
        arguments.find(L'\0') != std::wstring::npos ||
        workingDirectory.find(L'\0') != std::wstring::npos) {
        error = ERROR_INVALID_PARAMETER;
        return false;
    }

    std::wstring commandLine = quoteExecutable(executable);
    if (!arguments.empty()) {
        commandLine += L' ';
        commandLine += arguments;
    }
    if (commandLine.size() >= 32767) {
        error = ERROR_FILENAME_EXCED_RANGE;
        return false;
    }

    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);
    PROCESS_INFORMATION processInfo{};
    const wchar_t* directory = workingDirectory.empty() ? nullptr : workingDirectory.c_str();
    if (!CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, directory, &startupInfo, &processInfo)) {
        error = GetLastError();
        return false;
    }

    // CreateProcess returns ownership of both handles. The initial thread has no
    // further purpose once process startup succeeded.
    UniqueHandle thread(processInfo.hThread);
    handle_.reset(processInfo.hProcess);
    processId_ = processInfo.dwProcessId;
    error = ERROR_SUCCESS;
    return true;
}

bool Process::open(DWORD processId, DWORD& error) noexcept {
    if (isRunning(&error)) {
        error = ERROR_ALREADY_EXISTS;
        return false;
    }
    if (error != ERROR_SUCCESS) return false;
    reset();
    UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE |
        PROCESS_TERMINATE, FALSE, processId));
    if (!process) {
        error = GetLastError();
        return false;
    }
    handle_ = std::move(process);
    processId_ = processId;
    error = ERROR_SUCCESS;
    return true;
}

bool Process::isRunning(DWORD* error) const noexcept {
    if (!handle_) {
        if (error) *error = ERROR_SUCCESS;
        return false;
    }
    // Exit code 259 is legal for a completed child, so STILL_ACTIVE alone is
    // ambiguous. The process object is signaled only after actual termination.
    const DWORD wait = WaitForSingleObject(handle_.get(), 0);
    if (wait == WAIT_FAILED) {
        if (error) *error = GetLastError();
        return false;
    }
    if (error) *error = ERROR_SUCCESS;
    return wait == WAIT_TIMEOUT;
}

std::wstring Process::executablePath(DWORD& error) const {
    std::wstring path(32768, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    if (!handle_ || !QueryFullProcessImageNameW(handle_.get(), 0, path.data(), &length)) {
        error = handle_ ? GetLastError() : ERROR_INVALID_HANDLE;
        return {};
    }
    path.resize(length);
    error = ERROR_SUCCESS;
    return path;
}

bool Process::waitForExit(DWORD timeoutMilliseconds, DWORD& exitCode, DWORD& error) const noexcept {
    if (!handle_) {
        error = ERROR_INVALID_HANDLE;
        return false;
    }
    const DWORD wait = WaitForSingleObject(handle_.get(), timeoutMilliseconds);
    if (wait != WAIT_OBJECT_0) {
        error = wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
        return false;
    }
    if (!GetExitCodeProcess(handle_.get(), &exitCode)) {
        error = GetLastError();
        return false;
    }
    error = ERROR_SUCCESS;
    return true;
}

unsigned long long Process::creationTime(DWORD& error) const noexcept {
    FILETIME creation{};
    FILETIME exitTime{};
    FILETIME kernel{};
    FILETIME user{};
    if (!handle_ || !GetProcessTimes(handle_.get(), &creation, &exitTime, &kernel, &user)) {
        error = handle_ ? GetLastError() : ERROR_INVALID_HANDLE;
        return 0;
    }
    error = ERROR_SUCCESS;
    return fileTimeValue(creation);
}

bool Process::stop(DWORD timeoutMilliseconds, DWORD& error) noexcept {
    if (!handle_) {
        error = ERROR_SUCCESS;
        return true;
    }
    if (!isRunning(&error)) {
        if (error == ERROR_SUCCESS) reset();
        return error == ERROR_SUCCESS;
    }
    // Services can later supply a graceful, service-specific stop request before
    // this generic fallback. This phase owns no such protocol yet.
    if (!TerminateProcess(handle_.get(), 0)) {
        error = GetLastError();
        // The child may have exited between our liveness check and termination.
        if (WaitForSingleObject(handle_.get(), 0) == WAIT_OBJECT_0) {
            reset();
            error = ERROR_SUCCESS;
            return true;
        }
        return false;
    }
    const DWORD wait = WaitForSingleObject(handle_.get(), timeoutMilliseconds);
    if (wait == WAIT_OBJECT_0) {
        reset();
        error = ERROR_SUCCESS;
        return true;
    }
    error = wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
    return false;
}

void Process::reset() noexcept {
    handle_.reset();
    processId_ = 0;
}

} // namespace yeet
