#include "ServiceManager.h"
#include "Log.h"
#include "ServiceRegistry.h"
#include <algorithm>
namespace yeet {
namespace {
bool activeStatus(const std::wstring& status) {
    return status.find(L" PID ") != std::wstring::npos;
}
size_t serviceOrder(const std::wstring& name) {
    if (name == L"mysql") return 0;
    if (name == L"mariadb") return 1;
    if (name == L"postgresql") return 2;
    if (name == L"php") return 3;
    return 4;
}
}
ServiceManager::ServiceManager(const AppConfig& config, bool killOnOwnerExit)
    : killOnOwnerExit_(killOnOwnerExit) {
    settings_ = config.settings;
    applicationDirectory_ = ConfigLoader::defaultPath().parent_path();
    for (const auto* name : {L"mysql", L"mariadb", L"postgresql", L"php", L"nginx"})
        for (const auto& service : config.services)
            if (service.name == name) services_.push_back({name, std::make_unique<ServiceRuntime>(service, killOnOwnerExit_)});
}
void ServiceManager::setNotificationWindow(HWND window) noexcept {
    notificationWindow_ = window;
    for (auto& service : services_) service.runtime->setNotificationWindow(window);
}
std::vector<std::wstring> ServiceManager::serviceNames() const {
    std::vector<std::wstring> result;
    for (const auto& service : services_) result.push_back(service.name);
    return result;
}
std::vector<ServiceConfig> ServiceManager::availableVersions(const std::wstring& service) const {
    return ServiceRegistry::available(applicationDirectory_, service);
}
ServiceResult ServiceManager::switchVersion(const std::wstring& service, const std::wstring& version) {
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, L"Local\\Yeet.ServiceCommands"));
    if (!mutex) return {1, win32Error(GetLastError())};
    const DWORD acquired = WaitForSingleObject(mutex.get(), 0);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED) return {1, L"Another Yeet service command is active."};
    struct Release { HANDLE value; ~Release() { ReleaseMutex(value); } } release{mutex.get()};
    auto item = std::find_if(services_.begin(), services_.end(), [&](const auto& current) { return current.name == service; });
    if (item == services_.end()) return {1, L"Service is not installed: " + service};
    const auto versions = availableVersions(service);
    const auto candidate = std::find_if(versions.begin(), versions.end(), [&](const auto& value) { return value.version == version; });
    if (candidate == versions.end()) return {1, L"Version is not installed: " + service + L" " + version};
    const auto previous = item->runtime->config();
    if (previous.version == version) return {0, service + L" is already using version " + version + L"."};
    AppConfig updated;
    try { updated = ServiceRegistry::scan(applicationDirectory_, service, version); }
    catch (const ConfigError& error) { return {1, L"Could not prepare selected version: " + error.message}; }
    const auto selected = std::find_if(updated.services.begin(), updated.services.end(), [&](const auto& value) { return value.name == service; });
    if (selected == updated.services.end()) return {1, L"Selected service version was not found after rescan."};
    const auto status = item->runtime->execute(Operation::Status);
    if (status.exitCode) return {1, L"Could not inspect the current service before switching. " + status.message};
    const auto wasRunning = activeStatus(status.message);
    if (wasRunning) {
        const auto stopped = item->runtime->execute(Operation::Stop);
        if (stopped.exitCode) return {1, L"Could not stop the current version. " + stopped.message};
    }
    const auto ini = applicationDirectory_ / L"yeet.ini";
    auto next = std::make_unique<ServiceRuntime>(*selected, killOnOwnerExit_);
    if (wasRunning) {
        const auto started = next->execute(Operation::Start);
        if (started.exitCode) {
            const auto candidateStatus = next->execute(Operation::Status);
            const auto stoppedCandidate = candidateStatus.exitCode || activeStatus(candidateStatus.message)
                ? next->execute(Operation::Stop) : ServiceResult{0, L""};
            if (stoppedCandidate.exitCode) {
                item->runtime = std::move(next);
                if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
                return {1, L"Version switch failed and the candidate could not be stopped. Its process identity remains managed; stop it before retrying.\n" +
                    started.message + L"\n" + stoppedCandidate.message};
            }
            const auto rollback = item->runtime->execute(Operation::Start);
            if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
            return {1, L"Version switch failed: " + started.message + L"\n" +
                (rollback.exitCode ? L"Previous version rollback failed: " + rollback.message : L"Previous version restored.")};
        }
    }
    const bool saved = WritePrivateProfileStringW(L"versions", service.c_str(), version.c_str(), ini.c_str()) &&
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
    if (!saved) {
        const auto stoppedCandidate = wasRunning ? next->execute(Operation::Stop) : ServiceResult{0, L""};
        if (stoppedCandidate.exitCode) {
            item->runtime = std::move(next);
            if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
            WritePrivateProfileStringW(L"versions", service.c_str(), previous.version.c_str(), ini.c_str());
            WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
            return {1, L"Could not commit the selected version, and the candidate could not be stopped. Its process identity remains managed.\n" +
                stoppedCandidate.message};
        }
        const auto restored = wasRunning ? item->runtime->execute(Operation::Start) : ServiceResult{0, L""};
        WritePrivateProfileStringW(L"versions", service.c_str(), previous.version.c_str(), ini.c_str());
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
        if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
        return {1, L"Could not commit the selected version." +
            (restored.exitCode ? L"\nPrevious runtime recovery failed: " + restored.message : L"\nPrevious runtime was restored.")};
    }
    item->runtime = std::move(next);
    if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
    settings_ = updated.settings;
    std::wstring success = service + L" version set to " + version + (wasRunning ? L" and restarted." : L".");
    if (wasRunning) {
        if (service == L"php") {
            const auto nginx = std::find_if(services_.begin(), services_.end(), [](const auto& value) { return value.name == L"nginx"; });
            if (nginx != services_.end() && activeStatus(nginx->runtime->execute(Operation::Status).message)) {
                const auto reload = nginx->runtime->execute(Operation::Reload);
                if (reload.exitCode) return {1, success + L"\nNginx reload failed: " + reload.message};
            }
        }
    }
    return {0, std::move(success)};
}
ServiceResult ServiceManager::rescan() {
    AppConfig updated;
    try { updated = ConfigLoader::load(applicationDirectory_ / L"yeet.ini"); }
    catch (const ConfigError& error) { return {1, L"Could not rescan runtimes: " + error.message}; }
    for (const auto& selected : updated.services) {
        auto current = std::find_if(services_.begin(), services_.end(), [&](const auto& entry) { return entry.name == selected.name; });
        if (current == services_.end()) {
            services_.push_back({selected.name, std::make_unique<ServiceRuntime>(selected, killOnOwnerExit_)});
            if (notificationWindow_) services_.back().runtime->setNotificationWindow(notificationWindow_);
            continue;
        }
        if (current->runtime->config().executable == selected.executable) continue;
        const auto state = current->runtime->execute(Operation::Status);
        if (activeStatus(state.message))
            return {1, selected.name + L" is running with a different version. Stop it before rescanning the selected version."};
        current->runtime = std::make_unique<ServiceRuntime>(selected, killOnOwnerExit_);
        if (notificationWindow_) current->runtime->setNotificationWindow(notificationWindow_);
    }
    std::stable_sort(services_.begin(), services_.end(), [](const auto& left, const auto& right) {
        return serviceOrder(left.name) < serviceOrder(right.name);
    });
    settings_ = updated.settings;
    return {0, L"Runtime registry rescanned. " + std::to_wstring(services_.size()) + L" configured service(s) found."};
}

ServiceResult ServiceManager::shutdown() {
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, L"Local\\Yeet.ServiceCommands"));
    if (!mutex) return {2, L"Could not serialize tray shutdown with another Yeet service command. Keep the tray open and retry."};
    const DWORD acquired = WaitForSingleObject(mutex.get(), INFINITE);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
        return {2, L"Could not acquire the Yeet service command lock. Keep the tray open and retry."};
    struct Release { HANDLE handle; ~Release() { ReleaseMutex(handle); } } release{mutex.get()};
    ServiceResult result{0, L""};
    for (auto it = services_.rbegin(); it != services_.rend(); ++it) {
        const auto stopped = it->runtime->execute(Operation::Stop);
        if (!result.message.empty()) result.message += L"\n";
        result.message += stopped.message;
        if (stopped.exitCode) {
            result.exitCode = 1;
            if (it->name == L"mysql" || it->name == L"mariadb" || it->name == L"postgresql") {
                const bool cleanupDisabled = it->runtime->setCrashCleanup(false);
                if (!cleanupDisabled)
                    result.message += L"\nCould not disable crash cleanup for the database; keep Yeet open to avoid terminating it.";
                else result.message += L"\nDatabase remains running; Yeet disabled kill-on-close to protect its data files.";
                if (!cleanupDisabled) result.exitCode = 2;
            }
        }
    }
    return result;
}
ServiceResult ServiceManager::command(Operation operation, std::wstring_view name) {
    logEvent(L"service command requested");
    // Serialize whole stack transactions as well as individual commands in this
    // Windows session. Per-runtime file locks still protect persisted identity.
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, L"Local\\Yeet.ServiceCommands"));
    if (!mutex) return {1, win32Error(GetLastError())};
    const DWORD acquired = WaitForSingleObject(mutex.get(), 0);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
        return {1, L"Another Yeet service command is active; retry when it finishes."};
    struct Release { HANDLE handle; ~Release() { ReleaseMutex(handle); } } release{mutex.get()};
    if (!name.empty()) {
        for (auto& service : services_)
            if (service.name == name) return service.runtime->execute(operation);
        return {2, L"Unknown service: " + std::wstring(name) + L". Service is not configured."};
    }
    ServiceResult result{0, L""};
    if (services_.empty()) return {0, L"No local service runtimes were found under bin/. Add a runtime, then run Yeet again."};
    auto apply = [&](Entry& service, Operation action) {
        auto current = service.runtime->execute(action);
        if (!result.message.empty()) result.message += L"\n";
        result.message += current.message;
        if (current.exitCode) result.exitCode = 1;
        return current.exitCode == 0;
    };
    if (operation == Operation::Stop || operation == Operation::Restart) {
        for (auto it = services_.rbegin(); it != services_.rend(); ++it)
            if (!apply(*it, Operation::Stop)) {
                result.message += L"\nShutdown incomplete; remaining services were left running.";
                return result;
            }
        if (operation == Operation::Stop) return result;
    }
    for (auto& service : services_) {
        // Start all also works when part of the stack is already up.
        if (operation == Operation::Start && services_.size() > 1) {
            const auto state = service.runtime->execute(Operation::Status);
            if (state.exitCode == 0 && activeStatus(state.message)) {
                if (!result.message.empty()) result.message += L"\n";
                result.message += state.message;
                continue;
            }
        }
        const auto action = operation == Operation::Restart ? Operation::Start : operation;
        if (!apply(service, action) && action == Operation::Start) {
            result.message += L"\nStartup incomplete; already-running services were left running.";
            break;
        }
    }
    return result;
}
}
