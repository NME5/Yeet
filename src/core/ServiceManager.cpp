#include "ServiceManager.h"

namespace yeet {
namespace {

constexpr DWORD stateMagic = 0x54334559; // "YE3T", versioned private state
constexpr DWORD stopTimeoutMilliseconds = 5000;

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

std::wstring localAppDataPath() {
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (length == 0) return {};
    std::wstring path(length, L'\0');
    const DWORD copied = GetEnvironmentVariableW(L"LOCALAPPDATA", path.data(), length);
    if (copied == 0 || copied >= length) return {};
    path.resize(copied);
    return path;
}

ServiceResult failure(const std::wstring& action, DWORD error) {
    return {1, std::wstring(action) + L"\n" + win32Error(error)};
}

} // namespace

ServiceManager::ServiceManager() : executablePath_(modulePath()) {
    const std::wstring appData = localAppDataPath();
    if (!appData.empty()) stateFilePath_ = appData + L"\\Yeet\\test-service.state";
}

UniqueHandle ServiceManager::acquireState(DWORD& error) const {
    if (stateFilePath_.empty() || executablePath_.empty()) {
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

bool ServiceManager::clearTestService(HANDLE state, DWORD& error) const noexcept {
    if (!SetFilePointerEx(state, {}, nullptr, FILE_BEGIN) ||
        !SetEndOfFile(state) || !FlushFileBuffers(state)) {
        error = GetLastError();
        return false;
    }
    error = ERROR_SUCCESS;
    return true;
}

bool ServiceManager::loadTestService(HANDLE state, DWORD& error) {
    testService_.reset();
    expectedCreationTime_ = 0;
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
    if (bytesRead != sizeof(record) || record.magic != stateMagic ||
        record.processId == 0 || record.creationTime == 0) {
        error = ERROR_INVALID_DATA; // Fail closed; do not act on malformed identity.
        return false;
    }
    if (!testService_.open(record.processId, error)) {
        if (error == ERROR_INVALID_PARAMETER) clearTestService(state, error);
        return false;
    }
    const auto creation = testService_.creationTime(error);
    if (error != ERROR_SUCCESS) return false;
    if (creation != record.creationTime) {
        testService_.reset(); // PID was reused. Never terminate its new owner.
        clearTestService(state, error);
        return false;
    }
    if (!testService_.isRunning(&error)) {
        testService_.reset();
        if (error == ERROR_SUCCESS) clearTestService(state, error);
        return false;
    }
    const auto image = testService_.executablePath(error);
    if (error != ERROR_SUCCESS) return false;
    if (CompareStringOrdinal(image.c_str(), -1, executablePath_.c_str(), -1, TRUE) != CSTR_EQUAL) {
        testService_.reset();
        error = ERROR_INVALID_DATA; // This service must be a child of this Yeet executable.
        return false;
    }
    expectedCreationTime_ = creation;
    return true;
}

bool ServiceManager::saveTestService(HANDLE state, DWORD& error) const {
    const StateRecord record{stateMagic, testService_.pid(), expectedCreationTime_};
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
    DWORD error = ERROR_SUCCESS;
    auto state = acquireState(error);
    if (!state) return failure(L"Could not access test-service state (another command may be active).", error);
    const bool running = loadTestService(state.get(), error);
    if (error != ERROR_SUCCESS) return failure(L"Failed to validate test-service state.", error);
    if (operation == Operation::Status) {
        return {0, running ? L"test-service  running  PID " + std::to_wstring(testService_.pid())
                           : L"test-service  stopped"};
    }
    if (operation == Operation::Start && running)
        return {1, L"test-service is already running (PID " + std::to_wstring(testService_.pid()) + L")."};

    if (operation == Operation::Stop || operation == Operation::Restart) {
        if (!testService_.stop(stopTimeoutMilliseconds, error))
            return failure(L"Failed to stop test-service; its identity has been retained.", error);
        if (!clearTestService(state.get(), error))
            return failure(L"Process stopped, but its state could not be cleared.", error);
        if (operation == Operation::Stop)
            return {0, running ? L"test-service stopped." : L"test-service is already stopped."};
    }

    if (!testService_.start(executablePath_, L"--yeet-test-service", L"", error))
        return failure(L"Failed to start test-service.", error);
    expectedCreationTime_ = testService_.creationTime(error);
    if (error == ERROR_SUCCESS && !testService_.isRunning(&error) && error == ERROR_SUCCESS)
        error = ERROR_PROCESS_ABORTED;
    if (error == ERROR_SUCCESS && saveTestService(state.get(), error))
        return {0, L"test-service started (PID " + std::to_wstring(testService_.pid()) + L")."};

    const DWORD startupError = error;
    DWORD cleanupError = ERROR_SUCCESS;
    if (!testService_.stop(stopTimeoutMilliseconds, cleanupError)) {
        // Keep whatever identity can be persisted if the bounded rollback fails.
        DWORD saveError = ERROR_SUCCESS;
        saveTestService(state.get(), saveError);
        return failure(L"Startup failed; could not stop child PID " +
            std::to_wstring(testService_.pid()) + L".", cleanupError);
    }
    if (!clearTestService(state.get(), cleanupError))
        return failure(L"Startup failed and the child was stopped, but state cleanup failed.", cleanupError);
    return failure(L"Failed to start or save test-service.", startupError);
}

ServiceResult ServiceManager::startAll() { return execute(Operation::Start); }
ServiceResult ServiceManager::stopAll() { return execute(Operation::Stop); }
ServiceResult ServiceManager::restartAll() { return execute(Operation::Restart); }
ServiceResult ServiceManager::status() { return execute(Operation::Status); }

} // namespace yeet
