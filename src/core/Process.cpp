#include "Process.h"

#include <algorithm>
#include <cwchar>
#include <string>
#include <vector>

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

struct EnvironmentNameLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const noexcept {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

struct AttributeListCleanup {
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    ~AttributeListCleanup() { if (list) DeleteProcThreadAttributeList(list); }
};

bool buildEnvironment(const std::vector<std::wstring>& overrides, std::vector<wchar_t>& block, DWORD& error) {
    if (overrides.empty()) return true;
    LPWCH raw = GetEnvironmentStringsW();
    if (!raw) { error = GetLastError(); return false; }
    UniqueResource<LPWCH, FreeEnvironmentStringsW> environment(raw);
    std::vector<std::wstring> entries;
    for (const wchar_t* item = raw; *item; item += std::wcslen(item) + 1) entries.emplace_back(item);
    for (const auto& overrideValue : overrides) {
        const size_t separator = overrideValue.find(L'=');
        if (separator == std::wstring::npos || separator == 0 || overrideValue.find(L'\0') != std::wstring::npos) {
            error = ERROR_INVALID_PARAMETER;
            return false;
        }
        const std::wstring name = overrideValue.substr(0, separator);
        bool replaced = false;
        for (auto& entry : entries) {
            const size_t existingSeparator = entry.find(L'=', entry.front() == L'=' ? 1 : 0);
            if (existingSeparator == name.size() &&
                CompareStringOrdinal(entry.data(), static_cast<int>(existingSeparator),
                    name.data(), static_cast<int>(name.size()), TRUE) == CSTR_EQUAL) {
                entry = overrideValue;
                replaced = true;
                break;
            }
        }
        if (!replaced) entries.push_back(overrideValue);
    }
    std::sort(entries.begin(), entries.end(), EnvironmentNameLess{});
    size_t total = 1;
    for (const auto& entry : entries) total += entry.size() + 1;
    block.reserve(total);
    for (const auto& entry : entries) {
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    error = ERROR_SUCCESS;
    return true;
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
    const std::wstring& workingDirectory, DWORD& error, HANDLE job, const std::wstring& stdoutLog,
    const std::wstring& stderrLog, const std::vector<std::wstring>& environment) {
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

    std::vector<wchar_t> environmentBlock;
    if (!buildEnvironment(environment, environmentBlock, error)) return false;

    STARTUPINFOEXW startupInfo{};
    startupInfo.StartupInfo.cb = sizeof(startupInfo);
    UniqueHandle inputLog;
    UniqueHandle outputLog;
    UniqueHandle errorLog;
    std::vector<unsigned char> attributeMemory;
    AttributeListCleanup attributeCleanup;
    bool hasRedirectedHandles = !stdoutLog.empty() || !stderrLog.empty();
    if (hasRedirectedHandles) {
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        inputLog.reset(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!inputLog) { error = GetLastError(); return false; }
        if (!stdoutLog.empty()) {
            outputLog.reset(CreateFileW(stdoutLog.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                &security, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!outputLog) { error = GetLastError(); return false; }
        }
        if (!stderrLog.empty()) {
            errorLog.reset(CreateFileW(stderrLog.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                &security, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!errorLog) { error = GetLastError(); return false; }
        }
        startupInfo.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        startupInfo.StartupInfo.hStdInput = inputLog.get();
        startupInfo.StartupInfo.hStdOutput = outputLog ? outputLog.get() : inputLog.get();
        startupInfo.StartupInfo.hStdError = errorLog ? errorLog.get() : inputLog.get();
        SIZE_T attributeBytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
        if (!attributeBytes) { error = GetLastError(); return false; }
        attributeMemory.resize(attributeBytes);
        startupInfo.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeMemory.data());
        if (!InitializeProcThreadAttributeList(startupInfo.lpAttributeList, 1, 0, &attributeBytes)) {
            error = GetLastError();
            return false;
        }
        attributeCleanup.list = startupInfo.lpAttributeList;
        HANDLE inherited[]{inputLog.get(), startupInfo.StartupInfo.hStdOutput, startupInfo.StartupInfo.hStdError};
        if (!UpdateProcThreadAttribute(startupInfo.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            inherited, sizeof(inherited), nullptr, nullptr)) {
            error = GetLastError();
            return false;
        }
        startupInfo.StartupInfo.cb = sizeof(startupInfo);
    }
    PROCESS_INFORMATION processInfo{};
    const wchar_t* directory = workingDirectory.empty() ? nullptr : workingDirectory.c_str();
    DWORD flags = CREATE_NO_WINDOW | (job ? CREATE_SUSPENDED : 0);
    if (hasRedirectedHandles) flags |= EXTENDED_STARTUPINFO_PRESENT;
    if (!environmentBlock.empty()) flags |= CREATE_UNICODE_ENVIRONMENT;
    if (!CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, hasRedirectedHandles,
            flags, environmentBlock.empty() ? nullptr : environmentBlock.data(), directory, &startupInfo.StartupInfo, &processInfo)) {
        error = GetLastError();
        return false;
    }

    // CreateProcess returns ownership of both handles. The initial thread has no
    // further purpose once process startup succeeded.
    UniqueHandle thread(processInfo.hThread);
    handle_.reset(processInfo.hProcess);
    processId_ = processInfo.dwProcessId;
    if (job) {
        if (!AssignProcessToJobObject(job, handle_.get())) {
            error = GetLastError();
            TerminateProcess(handle_.get(), error);
            WaitForSingleObject(handle_.get(), 5000);
            reset();
            return false;
        }
        if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
            error = GetLastError();
            TerminateProcess(handle_.get(), error);
            WaitForSingleObject(handle_.get(), 5000);
            reset();
            return false;
        }
    }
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
