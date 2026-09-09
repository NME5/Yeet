#include "ServiceManager.h"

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

std::wstring modulePath() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return {};
    path.resize(length);
    return path;
}

ServiceResult failure(const std::wstring& action, DWORD error) {
    return {1, std::wstring(action) + L"\n" + win32Error(error)};
}

} // namespace

ServiceManager::ServiceManager()
    : nginx_([] {
        const auto module = modulePath();
        if (module.empty()) return std::wstring{};
        return module.substr(0, module.find_last_of(L'\\')) + L"\\bin\\nginx";
    }()), stateFilePath_(nginx_.statePath()) {}

UniqueHandle ServiceManager::acquireState(DWORD& error) const {
    if (nginx_.directory().empty()) {
        error = ERROR_PATH_NOT_FOUND;
        return UniqueHandle{};
    }
    const std::wstring directory = stateFilePath_.substr(0, stateFilePath_.find_last_of(L'\\'));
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

bool ServiceManager::clearService(HANDLE state, DWORD& error) const noexcept {
    if (!SetFilePointerEx(state, {}, nullptr, FILE_BEGIN) ||
        !SetEndOfFile(state) || !FlushFileBuffers(state)) {
        error = GetLastError();
        return false;
    }
    error = ERROR_SUCCESS;
    return true;
}

bool ServiceManager::loadService(HANDLE state, DWORD& error) {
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
            if (stopRequested_ && nginx_.pidFileAbsent(error)) clearService(state, error);
            else error = ERROR_PROCESS_ABORTED;
        }
        return false;
    }
    const auto creation = master_.creationTime(error);
    if (error != ERROR_SUCCESS) return false;
    if (creation != record.creationTime) {
        master_.reset(); // PID was reused. Never terminate its new owner.
        error = ERROR_PROCESS_ABORTED;
        return false;
    }
    if (!master_.isRunning(&error)) {
        if (error == ERROR_SUCCESS && stopRequested_) {
            DWORD code = 0;
            std::wstring cleanup;
            if (master_.waitForExit(0, code, error) && code == 0 &&
                nginx_.removePid(record.processId, cleanup)) {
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
    if (CompareStringOrdinal(image.c_str(), -1, nginx_.executable().c_str(), -1, TRUE) != CSTR_EQUAL) {
        master_.reset();
        error = ERROR_INVALID_DATA; // Never adopt a process belonging to a different runtime.
        return false;
    }
    expectedCreationTime_ = creation;
    return true;
}

bool ServiceManager::saveService(HANDLE state, DWORD& error) const {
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

ServiceResult ServiceManager::execute(Operation operation) {
    if (nginx_.directory().empty()) return failure(L"Could not resolve the Yeet executable directory.", ERROR_PATH_NOT_FOUND);
    // A missing distribution has no state to lock. Read-only status and a no-op
    // stop remain useful on a fresh install, while start reports the exact path.
    const DWORD attributes = GetFileAttributesW(nginx_.directory().c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            if (operation == Operation::Status)
                return {0, L"nginx  stopped (not installed: " + nginx_.executable() + L")"};
            if (operation == Operation::Stop) return {0, L"nginx is already stopped (not installed)."};
        }
        return failure(L"Nginx directory is unavailable: " + nginx_.directory() +
            L"\nPlace a complete Windows distribution in bin\\nginx beside yeet.exe.", error);
    }
    DWORD error = 0;
    auto state = acquireState(error);
    if (!state) return failure(L"Could not access Nginx state (another command may be active).", error);
    const bool running = loadService(state.get(), error);
    if (error != ERROR_SUCCESS) {
        const auto reason = error == ERROR_PROCESS_ABORTED ?
            L"The recorded Nginx master exited unexpectedly. Identity retained; inspect logs and any remaining workers before recovery." :
            L"Failed to validate Nginx master identity.";
        return failure(nginx_.diagnostic(reason), error);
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
            if (!nginx_.stop(master_, message)) return {1, std::move(message)};
        }
        if (!clearService(state.get(), error))
            return failure(L"Nginx stopped, but its state could not be cleared.", error);
        if (operation == Operation::Stop)
            return {0, running ? L"nginx stopped gracefully." : L"nginx is already stopped."};
    }
    stopRequested_ = false;
    if (!nginx_.prepareStart(message)) return {1, std::move(message)};
    if (!master_.start(nginx_.executable(), NginxService::arguments(), nginx_.directory(), error))
        return failure(L"Failed to start Nginx: " + nginx_.executable(), error);
    expectedCreationTime_ = master_.creationTime(error);
    if (error != ERROR_SUCCESS || !saveService(state.get(), error)) {
        const DWORD saveError = error;
        // The live handle still identifies this child. Try nginx's own shutdown;
        // never kill just a master and leave untracked workers behind.
        std::wstring cleanup;
        if (!nginx_.stop(master_, cleanup)) {
            return {1, failure(L"Could not save Nginx identity for PID " +
                std::to_wstring(master_.pid()), saveError).message + L"\n" + cleanup};
        }
        DWORD ignored = 0;
        clearService(state.get(), ignored);
        return failure(L"Could not save Nginx identity; the child was stopped.", saveError);
    }
    if (!nginx_.verifyStarted(master_, message)) {
        // An exited launch is not a successfully started service. A still-live
        // unready master is kept recorded so a later command cannot duplicate it.
        if (!master_.isRunning(&error) && error == ERROR_SUCCESS) {
            std::wstring cleanup;
            if (!nginx_.removePid(master_.pid(), cleanup)) message += L"\n" + cleanup;
            else if (!clearService(state.get(), error))
                message += L"\n" + failure(L"Could not clear startup state.", error).message;
            master_.reset();
        }
        return {1, std::move(message)};
    }
    return {0, L"nginx started (PID " + std::to_wstring(master_.pid()) + L")."};
}

ServiceResult ServiceManager::startAll() { return execute(Operation::Start); }
ServiceResult ServiceManager::stopAll() { return execute(Operation::Stop); }
ServiceResult ServiceManager::restartAll() { return execute(Operation::Restart); }
ServiceResult ServiceManager::status() { return execute(Operation::Status); }

} // namespace yeet
