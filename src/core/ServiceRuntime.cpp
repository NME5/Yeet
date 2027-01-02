#include "ServiceRuntime.h"
#include "PhpService.h"
#include "PortChecker.h"
#include "DatabaseService.h"
#include "Log.h"
#include "ConfigManager.h"

#include <cstdint>
#include <string_view>

namespace yeet {
namespace {

constexpr DWORD stateMagic = 0x4E344559; // "YE4N": Nginx master identity
constexpr DWORD stoppingMagic = 0x53344559; // "YE4S": a graceful stop was attempted
constexpr UINT serviceExitMessage = WM_APP + 3;

std::uint64_t jobPathIdentity(std::wstring_view path) noexcept {
    std::uint64_t hash = 14695981039346656037ull;
    for (wchar_t character : path) {
        if (character == L'/')
            character = L'\\';
        if (character >= L'A' && character <= L'Z')
            character += L'a' - L'A';
        hash ^= static_cast<std::uint16_t>(character);
        hash *= 1099511628211ull;
    }
    return hash;
}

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

ServiceRuntime::~ServiceRuntime() {
    if (processWait_) UnregisterWaitEx(processWait_, INVALID_HANDLE_VALUE);
}

void ServiceRuntime::setNotificationWindow(HWND window) noexcept {
    notificationWindow_ = window;
    refreshProcessWait();
}

void CALLBACK ServiceRuntime::processExited(void* context, BOOLEAN) noexcept {
    auto* runtime = static_cast<ServiceRuntime*>(context);
    if (runtime->notificationWindow_ && !runtime->expectedExit_.load(std::memory_order_acquire)) {
        try {
            logEvent(L"[ERROR] " + runtime->config_.name + L" process exited unexpectedly.");
        } catch (...) { }
        PostMessageW(runtime->notificationWindow_, serviceExitMessage, 0, 0);
    }
}

void ServiceRuntime::refreshProcessWait() noexcept {
    if (processWait_) {
        UnregisterWaitEx(processWait_, INVALID_HANDLE_VALUE);
        processWait_ = nullptr;
    }
    if (!notificationWindow_ || !master_.isRunning() || !master_.nativeHandle()) {
        return;
    }
    if (!RegisterWaitForSingleObject(&processWait_, master_.nativeHandle(), processExited, this,
        INFINITE, WT_EXECUTEONLYONCE)) processWait_ = nullptr;
}

ServiceRuntime::ServiceRuntime(const ServiceConfig& config, bool killOnJobClose)
    : config_(config), stateFilePath_((std::filesystem::path(config.workingDirectory) /
        (L"logs/yeet-" + config.name + L".state")).wstring()), crashCleanupRequired_(killOnJobClose) {
    if (config.name == L"nginx") nginx_.emplace(config);
    const auto jobName = L"Local\\Yeet.Job." + config.name + L"." +
        std::to_wstring(jobPathIdentity(config.workingDirectory));
    job_.reset(CreateJobObjectW(nullptr, jobName.c_str()));
    if (job_ && killOnJobClose) setCrashCleanup(true);
}

bool ServiceRuntime::setCrashCleanup(bool enabled) noexcept {
    if (!job_) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    if (!QueryInformationJobObject(job_.get(), JobObjectExtendedLimitInformation,
        &limits, sizeof(limits), nullptr)) return false;
    if (enabled) limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    else limits.BasicLimitInformation.LimitFlags &= ~JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job_.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return false;
    crashCleanupEnabled_ = enabled;
    return true;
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
    auto actualImage = std::filesystem::path(image);
    auto expectedImage = std::filesystem::path(config_.executable);
    actualImage.make_preferred();
    expectedImage.make_preferred();
    if (CompareStringOrdinal(actualImage.c_str(), -1, expectedImage.c_str(), -1, TRUE) != CSTR_EQUAL) {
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

ServiceResult ServiceRuntime::execute(Operation operation, const AppSettings& settings) {
    std::wstring_view action = L"operation";
    switch (operation) {
    case Operation::Start: action = L"start"; break;
    case Operation::Stop: action = L"stop"; break;
    case Operation::Restart: action = L"restart"; break;
    case Operation::Status: action = L"status"; break;
    case Operation::Reload: action = L"reload"; break;
    }
    expectedExit_.store(operation == Operation::Stop || operation == Operation::Restart, std::memory_order_release);
    ServiceResult result;
    try {
        if (config_.name == L"php") result = executePhp(operation);
        else if (!nginx_) result = executeDatabase(operation);
        else result = executeNginx(operation, settings);
    } catch (const ConfigError& error) {
        result = {1, error.message};
    } catch (...) {
        logEvent(L"[ERROR] " + config_.name + L" " + std::wstring(action) + L" failed unexpectedly.");
        refreshProcessWait();
        expectedExit_.store(false, std::memory_order_release);
        throw;
    }
    refreshProcessWait();
    expectedExit_.store(false, std::memory_order_release);
    if (operation != Operation::Status) {
        std::wstring event = result.exitCode ? L"[ERROR] " : L"[OK] ";
        event += config_.name;
        event += L" ";
        event += action;
        event += L": ";
        event.append(result.message, 0, result.message.find_first_of(L"\r\n"));
        logEvent(event);
    }
    return result;
}

void ServiceRuntime::rotateAccessLog() {
    if (!nginx_ || !nginx_->accessLogNeedsRotation()) return;
    DWORD error = 0;
    auto state = acquireState(error);
    if (!state) return;
    const bool running = loadService(state.get(), error);
    if (running) nginx_->rotateAccessLog(&master_);
    refreshProcessWait();
}
ServiceResult ServiceRuntime::executeNginx(Operation operation, const AppSettings& settings) {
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
            L"\nCheck the installed Nginx runtime and yeet.ini selection.", error);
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
    if (operation == Operation::Reload) {
        nginx_->prepareConfig(ConfigLoader::defaultPath().parent_path(), settings, running);
        return {0, running ? L"Nginx reloaded its site configuration." : L"Nginx will load the updated sites when it starts."};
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
    if (config_.port) {
        const auto port = PortChecker::check(config_.port);
        if (port.state == PortState::InUse) {
            std::wstring conflict = L"Nginx HTTP port " + std::to_wstring(config_.port) + L" is already in use";
            if (port.processId) conflict += L" by PID " + std::to_wstring(port.processId) + L" (" + port.executable + L")";
            return {1, conflict + L". Choose another port in Yeet Settings."};
        }
        if (port.state == PortState::PermissionDenied)
            return {1, L"Permission denied while checking the Nginx HTTP port " + std::to_wstring(config_.port) + L". Choose another port in Yeet Settings."};
        if (port.state == PortState::Error) return failure(L"Could not check the Nginx HTTP port.", port.error);
    }
    stopRequested_ = false;
    nginx_->prepareConfig(ConfigLoader::defaultPath().parent_path(), settings, false);
    if (!nginx_->prepareStart(message)) return {1, std::move(message)};
    if (settings.web.accessLog && nginx_->accessLogNeedsRotation()) nginx_->rotateAccessLog(nullptr);
    if (!job_) return failure(L"Could not create the Nginx job object.", GetLastError());
    if (crashCleanupRequired_ && !crashCleanupEnabled_)
        return {1, L"Could not enable tray crash cleanup for the Nginx Job Object; service was not started."};
    const auto logDirectory = std::filesystem::path(config_.workingDirectory) / L"logs";
    const auto stdoutLog = (logDirectory / (L"yeet-" + config_.name + L"-stdout.log")).wstring();
    const auto stderrLog = (logDirectory / (L"yeet-" + config_.name + L"-stderr.log")).wstring();
    if (!master_.start(config_.executable, nginx_->arguments(), config_.workingDirectory, error, job_.get(), stdoutLog, stderrLog, config_.environment))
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

ServiceResult ServiceRuntime::executeDatabase(Operation operation) {
    DWORD error = 0;
    if (!std::filesystem::is_directory(config_.workingDirectory)) {
        if (master_.isRunning(&error)) {
            if (operation == Operation::Status)
                return {0, config_.name + L" runtime files are unavailable; managed database PID " + std::to_wstring(master_.pid()) + L" is still running"};
            if (operation == Operation::Stop || operation == Operation::Restart)
                return {1, config_.name + L" runtime files are unavailable; the managed database remains running because Yeet cannot request a graceful shutdown."};
        }
        return {operation == Operation::Status || operation == Operation::Stop ? 0 : 1,
            config_.name + L" runtime is unavailable: " + config_.workingDirectory};
    }
    auto state = acquireState(error);
    if (!state) return failure(L"Could not access database state.", error);
    const bool running = loadService(state.get(), error);
    if (error) return failure(L"Could not validate database process identity.", error);
    if (operation == Operation::Status)
        return {0, running ? config_.name + L"  running  PID " + std::to_wstring(master_.pid()) : config_.name + L"  stopped"};
    if (operation == Operation::Start && running) return {1, config_.name + L" is already running."};
    if (operation == Operation::Stop || operation == Operation::Restart) {
        if (running) {
            std::wstring message;
            if (!DatabaseService::stop(config_, master_, message)) return {1, std::move(message)};
        }
        if (!clearService(state.get(), error)) return failure(L"Could not clear database state.", error);
        if (operation == Operation::Stop) return {0, running ? config_.name + L" stopped gracefully." : config_.name + L" is already stopped."};
    }
    const auto port = PortChecker::check(config_.port);
    if (port.state == PortState::InUse) {
        std::wstring message = config_.name + L" port " + std::to_wstring(config_.port) + L" is already in use";
        if (port.processId) message += L" by PID " + std::to_wstring(port.processId) + L" (" + port.executable + L")";
        return {1, message + L"."};
    }
    if (port.state != PortState::Free) return failure(L"Could not check database port.", port.error);
    if (!job_) return failure(L"Could not create the database job object.", GetLastError());
    if (crashCleanupRequired_ && !crashCleanupEnabled_)
        return {1, L"Could not enable tray crash cleanup for the database Job Object; service was not started."};
    std::wstring initializedMessage;
    if (!DatabaseService::ensureInitialized(config_, initializedMessage, job_.get()))
        return {1, std::move(initializedMessage)};
    const auto logDirectory = std::filesystem::path(config_.workingDirectory) / L"logs";
    const auto stdoutLog = (logDirectory / (L"yeet-" + config_.name + L"-stdout.log")).wstring();
    const auto stderrLog = (logDirectory / (L"yeet-" + config_.name + L"-stderr.log")).wstring();
    if (!master_.start(config_.executable, config_.arguments, config_.workingDirectory, error, job_.get(), stdoutLog, stderrLog, config_.environment))
        return failure(L"Failed to start " + config_.name + L": " + config_.executable, error);
    expectedCreationTime_ = master_.creationTime(error);
    if (error || !saveService(state.get(), error)) {
        DWORD ignored = 0;
        if (master_.isRunning()) DatabaseService::stop(config_, master_, initializedMessage);
        clearService(state.get(), ignored);
        return failure(L"Could not record database process identity.", error);
    }
    DWORD code = 0;
    if (master_.waitForExit(5000, code, error)) {
        clearService(state.get(), error);
        return {1, config_.name + L" exited during startup (exit code " + std::to_wstring(code) + L"). Check initialization and logs."};
    }
    if (error != ERROR_TIMEOUT) return failure(L"Could not observe database process.", error);
    return {0, config_.name + L" started (PID " + std::to_wstring(master_.pid()) + L"). Verify readiness with status and your database client."};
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
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    if (job_ && !QueryInformationJobObject(job_.get(), JobObjectBasicAccountingInformation,
            &accounting, sizeof(accounting), nullptr))
        return failure(L"Could not inspect the PHP Job Object.", GetLastError());
    const bool hasWorkers = accounting.ActiveProcesses != 0;
    if (operation == Operation::Status) {
        if (running) return {0, L"php  running  PID " + std::to_wstring(master_.pid())};
        if (hasWorkers) return {1, L"PHP's parent exited but its workers remain. Run yeet stop php, then start PHP again."};
        return {0, L"php  stopped"};
    }
    if (operation == Operation::Start && (running || hasWorkers))
        return {1, L"php is already running or has managed workers. Stop PHP and try again."};

    if (operation == Operation::Stop || operation == Operation::Restart) {
        if ((running || hasWorkers) && (!job_ || !TerminateJobObject(job_.get(), 0)))
            return failure(L"Could not stop the managed PHP job.", job_ ? GetLastError() : ERROR_INVALID_HANDLE);
        DWORD exitCode = 0;
        if (running && !master_.waitForExit(500, exitCode, error)) {
            // Some Windows sessions expose a new, empty job to the CLI.
            // The recorded parent still has its identity-checked process handle.
            // PHP closes its own worker job when that parent exits.
            if (error != ERROR_TIMEOUT || !master_.stop(5000, error))
                return failure(L"PHP did not exit after job shutdown or exact-process cleanup.", error);
        }
        if (hasWorkers) {
            // The parent can exit before the kernel releases all worker listeners.
            for (unsigned attempt = 0; attempt < 100; ++attempt) {
                if (!QueryInformationJobObject(job_.get(), JobObjectBasicAccountingInformation,
                        &accounting, sizeof(accounting), nullptr))
                    return failure(L"Could not confirm PHP worker shutdown.", GetLastError());
                if (!accounting.ActiveProcesses) break;
                Sleep(25);
            }
            if (accounting.ActiveProcesses) return {1, L"PHP workers are still shutting down. Try again in a moment."};
        }
        if (!clearService(state.get(), error)) return failure(L"Could not clear PHP state.", error);
        if (operation == Operation::Stop) return {0, running || hasWorkers ? L"php stopped." : L"php is already stopped."};
    }
    attributes = GetFileAttributesW(config_.executable.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
        return failure(L"PHP executable missing or invalid: " + config_.executable,
            attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_BAD_EXE_FORMAT);
    std::wstring arguments;
    try { arguments = PhpService::arguments(config_); }
    catch (const ConfigError& exception) { return {1, exception.message}; }
    const auto portStatus = PortChecker::check(PhpService::port(config_.arguments));
    if (portStatus.state == PortState::InUse) {
        std::wstring message = L"PHP FastCGI port is already in use: " + std::to_wstring(portStatus.port);
        if (portStatus.processId) message += L" by PID " + std::to_wstring(portStatus.processId) + L" (" + portStatus.executable + L")";
        return {1, message + L"."};
    }
    if (portStatus.state == PortState::PermissionDenied)
        return {1, L"Permission denied while checking the PHP FastCGI port " + std::to_wstring(portStatus.port) + L"."};
    if (portStatus.state == PortState::Error)
        return failure(L"Could not check the PHP FastCGI port.", portStatus.error);
    if (!job_) return failure(L"Could not create the PHP job object.", GetLastError());
    if (crashCleanupRequired_ && !crashCleanupEnabled_)
        return {1, L"Could not enable tray crash cleanup for the PHP Job Object; service was not started."};
    const auto logDirectory = std::filesystem::path(config_.workingDirectory) / L"logs";
    const auto stdoutLog = (logDirectory / (L"yeet-" + config_.name + L"-stdout.log")).wstring();
    const auto stderrLog = (logDirectory / (L"yeet-" + config_.name + L"-stderr.log")).wstring();
    if (!master_.start(config_.executable, arguments, config_.workingDirectory, error, job_.get(), stdoutLog, stderrLog, config_.environment))
        return failure(L"Failed to start PHP: " + config_.executable, error);
    expectedCreationTime_ = master_.creationTime(error);
    std::wstring message;
    if (error || !saveService(state.get(), error)) message = failure(L"Could not save PHP identity.", error).message;
    else if (PhpService::verifyStarted(master_, config_, message))
        return {0, L"php started (PID " + std::to_wstring(master_.pid()) + L")."};
    // The new PHP child may already have spawned workers in its Job Object.
    if (!TerminateJobObject(job_.get(), 1))
        message += L"\n" + failure(L"Could not stop the failed PHP job; identity retained.", GetLastError()).message;
    else if (!master_.stop(5000, error))
        message += L"\n" + failure(L"Could not wait for failed PHP launch; identity retained.", error).message;
    else if (!clearService(state.get(), error)) message += L"\n" + failure(L"Could not clear PHP startup state.", error).message;
    message += L"\nCheck " + (std::filesystem::path(config_.workingDirectory) / L"logs/yeet-php-error.log").wstring();
    return {1, std::move(message)};
}

} // namespace yeet
