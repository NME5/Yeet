#include "ServiceRuntime.h"
#include "PhpService.h"

namespace yeet {
namespace {

constexpr DWORD stateMagic = 0x4E344559; // "YE4N": Nginx master identity
constexpr DWORD stoppingMagic = 0x53344559; // "YE4S": a graceful stop was attempted

struct StateRecord {
    DWORD magic;
    DWORD processId;
    unsigned long long creationTime;
};
static_assert(sizeof(StateRecord) == 16);

ServiceResult failure(const std::wstring& action, DWORD error) {
    return {1, std::wstring(action) + L"\n" + win32Error(error)};
}

} // namespace

ServiceRuntime::ServiceRuntime(const ServiceConfig& config)
    : config_(config), stateFilePath_((std::filesystem::path(config.workingDirectory) /
        (config.name == L"php" ? L"logs/yeet-php.state" : L"logs/yeet-nginx.state")).wstring()) {
    if (config.name == L"nginx") nginx_.emplace(config);
}

UniqueHandle ServiceRuntime::acquireState(DWORD& error) const {
    if (config_.workingDirectory.empty()) {
        error = ERROR_PATH_NOT_FOUND;
        return UniqueHandle{};
    }
    const std::wstring directory = std::filesystem::path(stateFilePath_).parent_path().wstring();
    if (!CreateDirectoryW(directory.c_str(), nullptr)) {
        error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS) return UniqueHandle{};
    }
    // No sharing: one command owns the entire read/modify/write transaction,
    // including both halves of restart. Contention fails promptly without polling.
    UniqueHandle state(CreateFileW(stateFilePath_.c_str(), GENERIC_READ | GENERIC_WRITE,
        0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    error = state ? ERROR_SUCCESS : GetLastError();
    return state;
}

bool ServiceRuntime::clearService(HANDLE state, DWORD& error) const noexcept {
    if (!SetFilePointerEx(state, {}, nullptr, FILE_BEGIN) ||
        !SetEndOfFile(state) || !FlushFileBuffers(state)) {
        error = GetLastError();
        return false;
    }
    error = ERROR_SUCCESS;
    return true;
}

bool ServiceRuntime::loadService(HANDLE state, DWORD& error) {
    master_.reset();
    expectedCreationTime_ = 0;
    stopRequested_ = false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(state, &size)) {
        error = GetLastError();
        return false;
    }
    error = ERROR_SUCCESS;
    if (size.QuadPart == 0) return false; // Empty record means stopped.
    if (size.QuadPart != sizeof(StateRecord)) {
        error = ERROR_INVALID_DATA;
        return false;
    }
    StateRecord record{};
    DWORD bytesRead = 0;
    if (!ReadFile(state, &record, sizeof(record), &bytesRead, nullptr)) {
        error = GetLastError();
        return false;
    }
    if (bytesRead != sizeof(record) || (record.magic != stateMagic && record.magic != stoppingMagic) ||
        record.processId == 0 || record.creationTime == 0) {
        error = ERROR_INVALID_DATA; // Fail closed; do not act on malformed identity.
        return false;
    }
    stopRequested_ = record.magic == stoppingMagic;
    if (!master_.open(record.processId, error)) {
        if (error == ERROR_INVALID_PARAMETER) {
            if ((!nginx_) || (stopRequested_ && nginx_->pidFileAbsent(error))) clearService(state, error);
            else error = ERROR_PROCESS_ABORTED;
        }
        return false;
    }
    const auto creation = master_.creationTime(error);
    if (error != ERROR_SUCCESS) return false;
    if (creation != record.creationTime) {
        master_.reset(); // PID was reused. Never terminate its new owner.
        if (!nginx_) clearService(state, error);
        else error = ERROR_PROCESS_ABORTED;
        return false;
    }
    if (!master_.isRunning(&error)) {
        if (!nginx_ && error == ERROR_SUCCESS) {
            master_.reset();
            clearService(state, error);
            return false;
        }
        if (error == ERROR_SUCCESS && stopRequested_) {
            DWORD code = 0;
            std::wstring cleanup;
            if (master_.waitForExit(0, code, error) && code == 0 &&
                nginx_->removePid(record.processId, cleanup)) {
                master_.reset();
                clearService(state, error);
                return false;
            }
        }
        master_.reset();
        if (error == ERROR_SUCCESS) error = ERROR_PROCESS_ABORTED;
        return false;
    }
    const auto image = master_.executablePath(error);
    if (error != ERROR_SUCCESS) return false;
    if (CompareStringOrdinal(image.c_str(), -1, config_.executable.c_str(), -1, TRUE) != CSTR_EQUAL) {
        master_.reset();
        error = ERROR_INVALID_DATA; // Never adopt a process belonging to a different runtime.
        return false;
    }
    expectedCreationTime_ = creation;
    return true;
}

bool ServiceRuntime::saveService(HANDLE state, DWORD& error) const {
    const StateRecord record{stopRequested_ ? stoppingMagic : stateMagic, master_.pid(), expectedCreationTime_};
    if (!SetFilePointerEx(state, {}, nullptr, FILE_BEGIN)) {
        error = GetLastError();
        return false;
    }
    DWORD written = 0;
    if (!WriteFile(state, &record, sizeof(record), &written, nullptr)) {
        error = GetLastError();
        return false;
    }
    if (written != sizeof(record)) {
        error = ERROR_WRITE_FAULT;
        return false;
    }
    if (!SetEndOfFile(state) || !FlushFileBuffers(state)) {
        error = GetLastError();
        return false;
    }
    error = ERROR_SUCCESS;
    return true;
}

ServiceResult ServiceRuntime::execute(Operation operation) {
    if (!nginx_) return executePhp(operation);
    if (config_.workingDirectory.empty()) return failure(L"Could not resolve the Yeet executable directory.", ERROR_PATH_NOT_FOUND);
    // A missing distribution has no state to lock. Read-only status and a no-op
    // stop remain useful on a fresh install, while start reports the exact path.
    const DWORD attributes = GetFileAttributesW(config_.workingDirectory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            if (operation == Operation::Status)
                return {0, L"nginx  stopped (not installed: " + config_.executable + L")"};
            if (operation == Operation::Stop) return {0, L"nginx is already stopped (not installed)."};
        }
        return failure(L"Nginx directory is unavailable: " + config_.workingDirectory +
            L"\nCheck workingDirectory in yeet.json.", error);
    }
    DWORD error = 0;
    auto state = acquireState(error);
    if (!state) return failure(L"Could not access Nginx state (another command may be active).", error);
    const bool running = loadService(state.get(), error);
    if (error != ERROR_SUCCESS) {
        const auto reason = error == ERROR_PROCESS_ABORTED ?
            L"The recorded Nginx master exited unexpectedly. Identity retained; inspect logs and any remaining workers before recovery." :
            L"Failed to validate Nginx master identity.";
        return failure(nginx_->diagnostic(reason), error);
    }
    if (operation == Operation::Status)
        return {0, running ? std::wstring(stopRequested_ ? L"nginx  stopping  PID " : L"nginx  running  PID ") +
            std::to_wstring(master_.pid()) : L"nginx  stopped"};
    if (operation == Operation::Start && running)
        return {1, L"nginx is already running (PID " + std::to_wstring(master_.pid()) + L")."};

    std::wstring message;
    if (operation == Operation::Stop || operation == Operation::Restart) {
        if (running) {
            stopRequested_ = true;
            if (!saveService(state.get(), error)) return failure(L"Could not record the shutdown request.", error);
            if (!nginx_->stop(master_, message)) return {1, std::move(message)};
        }
        if (!clearService(state.get(), error))
            return failure(L"Nginx stopped, but its state could not be cleared.", error);
        if (operation == Operation::Stop)
            return {0, running ? L"nginx stopped gracefully." : L"nginx is already stopped."};
    }
    stopRequested_ = false;
    if (!nginx_->prepareStart(message)) return {1, std::move(message)};
    if (!master_.start(config_.executable, nginx_->arguments(), config_.workingDirectory, error))
        return failure(L"Failed to start Nginx: " + config_.executable, error);
    expectedCreationTime_ = master_.creationTime(error);
    if (error != ERROR_SUCCESS || !saveService(state.get(), error)) {
        const DWORD saveError = error;
        // The live handle still identifies this child. Try nginx's own shutdown;
        // never kill just a master and leave untracked workers behind.
        std::wstring cleanup;
        if (!nginx_->stop(master_, cleanup)) {
            return {1, failure(L"Could not save Nginx identity for PID " +
                std::to_wstring(master_.pid()), saveError).message + L"\n" + cleanup};
        }
        DWORD ignored = 0;
        clearService(state.get(), ignored);
        return failure(L"Could not save Nginx identity; the child was stopped.", saveError);
    }
    if (!nginx_->verifyStarted(master_, message)) {
        // An exited launch is not a successfully started service. A still-live
        // unready master is kept recorded so a later command cannot duplicate it.
        if (!master_.isRunning(&error) && error == ERROR_SUCCESS) {
            std::wstring cleanup;
            if (!nginx_->removePid(master_.pid(), cleanup)) message += L"\n" + cleanup;
            else if (!clearService(state.get(), error))
                message += L"\n" + failure(L"Could not clear startup state.", error).message;
            master_.reset();
        }
        return {1, std::move(message)};
    }
    return {0, L"nginx started (PID " + std::to_wstring(master_.pid()) + L")."};
}

ServiceResult ServiceRuntime::executePhp(Operation operation) {
    DWORD attributes = GetFileAttributesW(config_.workingDirectory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            if (operation == Operation::Status) return {0, L"php  stopped (not installed: " + config_.executable + L")"};
            if (operation == Operation::Stop) return {0, L"php is already stopped (not installed)."};
        }
        return failure(L"PHP directory is unavailable: " + config_.workingDirectory, error);
    }
    DWORD error = 0;
    auto state = acquireState(error);
    if (!state) return failure(L"Could not access PHP state (another command may be active).", error);
    const bool running = loadService(state.get(), error);
    if (error) return failure(L"Failed to validate PHP process identity.", error);
    if (operation == Operation::Status)
        return {0, running ? L"php  running  PID " + std::to_wstring(master_.pid()) : L"php  stopped"};
    if (operation == Operation::Start && running)
        return {1, L"php is already running (PID " + std::to_wstring(master_.pid()) + L")."};
    if (operation == Operation::Stop || operation == Operation::Restart) {
        if (running && !master_.stop(5000, error)) return failure(L"Could not stop the managed PHP process.", error);
        if (!clearService(state.get(), error)) return failure(L"Could not clear PHP state.", error);
        if (operation == Operation::Stop) return {0, running ? L"php stopped." : L"php is already stopped."};
    }
    attributes = GetFileAttributesW(config_.executable.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
        return failure(L"PHP executable missing or invalid: " + config_.executable,
            attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_BAD_EXE_FORMAT);
    std::wstring arguments;
    try { arguments = PhpService::arguments(config_); }
    catch (const ConfigError& exception) { return {1, exception.message}; }
    if (!master_.start(config_.executable, arguments, config_.workingDirectory, error))
        return failure(L"Failed to start PHP: " + config_.executable, error);
    expectedCreationTime_ = master_.creationTime(error);
    std::wstring message;
    if (error || !saveService(state.get(), error)) message = failure(L"Could not save PHP identity.", error).message;
    else if (PhpService::verifyStarted(master_, config_, message))
        return {0, L"php started (PID " + std::to_wstring(master_.pid()) + L")."};
    // Roll back only this failed PHP launch, through its retained exact handle.
    if (!master_.stop(5000, error)) message += L"\n" + failure(L"Could not stop failed PHP launch; identity retained.", error).message;
    else if (!clearService(state.get(), error)) message += L"\n" + failure(L"Could not clear PHP startup state.", error).message;
    message += L"\nCheck " + (std::filesystem::path(config_.workingDirectory) / L"logs/yeet-php-error.log").wstring();
    return {1, std::move(message)};
}

} // namespace yeet
