#include "ServiceManager.h"
#include "ServiceRegistry.h"
#include "ConfigManager.h"
#include "PortChecker.h"
#include <algorithm>
namespace yeet {
namespace {
struct Unlock {
    HANDLE mutex;
    ~Unlock() { ReleaseMutex(mutex); }
};
bool sameEnvironment(const AppSettings& a, const AppSettings& b) {
    return a.tld == b.tld && a.httpPort == b.httpPort && a.fastcgiPort == b.fastcgiPort &&
        a.mysqlPort == b.mysqlPort && a.mariaDbPort == b.mariaDbPort && a.postgresqlPort == b.postgresqlPort &&
        a.web == b.web;
}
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
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, serviceCommandMutex));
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
    if (!sameEnvironment(updated.settings, settings_))
        return {1, L"Service settings changed in yeet.ini. Rescan the runtimes before switching versions."};
    const auto status = item->runtime->execute(Operation::Status, settings_);
    if (status.exitCode) return {1, L"Could not inspect the current service before switching. " + status.message};
    const auto wasRunning = activeStatus(status.message);
    if (wasRunning) {
        const auto stopped = item->runtime->execute(Operation::Stop, settings_);
        if (stopped.exitCode) return {1, L"Could not stop the current version. " + stopped.message};
    }
    const auto ini = applicationDirectory_ / L"yeet.ini";
    auto next = std::make_unique<ServiceRuntime>(*selected, killOnOwnerExit_);
    if (wasRunning) {
        const auto started = next->execute(Operation::Start, settings_);
        if (started.exitCode) {
            const auto candidateStatus = next->execute(Operation::Status, updated.settings);
            const auto stoppedCandidate = candidateStatus.exitCode || activeStatus(candidateStatus.message)
                ? next->execute(Operation::Stop, updated.settings) : ServiceResult{0, L""};
            if (stoppedCandidate.exitCode) {
                item->runtime = std::move(next);
                if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
                return {1, L"Version switch failed and the candidate could not be stopped. Its process identity remains managed; stop it before retrying.\n" +
                    started.message + L"\n" + stoppedCandidate.message};
            }
            const auto rollback = item->runtime->execute(Operation::Start, settings_);
            if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
            return {1, L"Version switch failed: " + started.message + L"\n" +
                (rollback.exitCode ? L"Previous version rollback failed: " + rollback.message : L"Previous version restored.")};
        }
    }
    const bool saved = WritePrivateProfileStringW(L"versions", service.c_str(), version.c_str(), ini.c_str()) &&
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
    if (!saved) {
        const auto stoppedCandidate = wasRunning ? next->execute(Operation::Stop, updated.settings) : ServiceResult{0, L""};
        if (stoppedCandidate.exitCode) {
            item->runtime = std::move(next);
            if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
            WritePrivateProfileStringW(L"versions", service.c_str(), previous.version.c_str(), ini.c_str());
            WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
            return {1, L"Could not commit the selected version, and the candidate could not be stopped. Its process identity remains managed.\n" +
                stoppedCandidate.message};
        }
        const auto restored = wasRunning ? item->runtime->execute(Operation::Start, settings_) : ServiceResult{0, L""};
        WritePrivateProfileStringW(L"versions", service.c_str(), previous.version.c_str(), ini.c_str());
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
        if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
        return {1, L"Could not commit the selected version." +
            (restored.exitCode ? L"\nPrevious runtime recovery failed: " + restored.message : L"\nPrevious runtime was restored.")};
    }
    item->runtime = std::move(next);
    if (notificationWindow_) item->runtime->setNotificationWindow(notificationWindow_);
    settings_.activeVersions[service] = version;
    std::wstring success = service + L" version set to " + version + (wasRunning ? L" and restarted." : L".");
    if (wasRunning) {
        if (service == L"php") {
            const auto nginx = std::find_if(services_.begin(), services_.end(), [](const auto& value) { return value.name == L"nginx"; });
            if (nginx != services_.end() && activeStatus(nginx->runtime->execute(Operation::Status, settings_).message)) {
                const auto reload = nginx->runtime->execute(Operation::Reload, settings_);
                if (reload.exitCode) return {1, success + L"\nNginx reload failed: " + reload.message};
            }
        }
    }
    return {0, std::move(success)};
}
std::wstring ServiceManager::checkSettingsChange(const AppConfig& updated) {
    const auto& next = updated.settings;
    const bool webChanged = settings_.httpPort != next.httpPort || settings_.fastcgiPort != next.fastcgiPort ||
        settings_.tld != next.tld || settings_.web.maxBodyMb != next.web.maxBodyMb ||
        settings_.web.fastcgiReadTimeout != next.web.fastcgiReadTimeout ||
        settings_.web.accessLog != next.web.accessLog;

    std::wstring restart;
    for (auto& entry : services_) {
        const auto selected = std::find_if(updated.services.begin(), updated.services.end(),
            [&](const auto& service) { return entry.name == service.name; });
        const bool changed = selected == updated.services.end() || !(entry.runtime->config() == *selected);
        if (!changed && !(entry.name == L"nginx" && webChanged)) continue;
        const auto status = entry.runtime->execute(Operation::Status, settings_);
        if (status.exitCode) return status.message;
        if (activeStatus(status.message)) {
            if (!restart.empty()) restart += L", ";
            restart += entry.name;
        }
    }
    if (!restart.empty()) return L"Stop these Yeet services before applying the changes: " + restart + L".";
    return {};
}

void ServiceManager::applySettings(AppConfig updated, const std::filesystem::path& stagedIni) {
    services_.reserve(updated.services.size() + services_.size());
    std::vector<Entry> changed;
    for (const auto& service : updated.services) {
        const auto current = std::find_if(services_.begin(), services_.end(),
            [&](const auto& entry) { return entry.name == service.name; });
        if (current == services_.end() || !(current->runtime->config() == service))
            changed.push_back({service.name, std::make_unique<ServiceRuntime>(service, killOnOwnerExit_)});
    }
    if (!stagedIni.empty()) {
        const auto ini = applicationDirectory_ / L"yeet.ini";
        if (!MoveFileExW(stagedIni.c_str(), ini.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw ConfigError{L"Could not save yeet.ini. " + win32Error(GetLastError())};
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
    }
    std::erase_if(services_, [&](const auto& entry) {
        return std::none_of(updated.services.begin(), updated.services.end(),
            [&](const auto& service) { return service.name == entry.name; });
    });
    for (auto& entry : changed) {
        entry.runtime->setNotificationWindow(notificationWindow_);
        const auto current = std::find_if(services_.begin(), services_.end(),
            [&](const auto& item) { return item.name == entry.name; });
        if (current == services_.end()) services_.push_back(std::move(entry));
        else *current = std::move(entry);
    }
    std::sort(services_.begin(), services_.end(), [](const auto& left, const auto& right) {
        return serviceOrder(left.name) < serviceOrder(right.name);
    });
    settings_ = std::move(updated.settings);
}

ServiceResult ServiceManager::rescan() {
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, serviceCommandMutex));
    if (!mutex) return {1, win32Error(GetLastError())};
    const DWORD acquired = WaitForSingleObject(mutex.get(), 0);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
        return {1, L"Another Yeet service command is active."};
    const Unlock unlock{mutex.get()};
    try {
        auto updated = ConfigLoader::load(applicationDirectory_ / L"yeet.ini");
        const auto message = checkSettingsChange(updated);
        if (!message.empty()) return {1, message};
        applySettings(std::move(updated));
        return {0, L"Runtime registry rescanned. " + std::to_wstring(services_.size()) + L" configured service(s) found."};
    } catch (const ConfigError& error) {
        return {1, L"Could not rescan runtimes. " + error.message};
    }
}

ServiceResult ServiceManager::saveSettings(const AppSettings& requested) {
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, serviceCommandMutex));
    if (!mutex) return {1, win32Error(GetLastError())};
    const DWORD acquired = WaitForSingleObject(mutex.get(), 0);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
        return {1, L"Another Yeet service command is active."};
    const Unlock unlock{mutex.get()};

    const auto ini = applicationDirectory_ / L"yeet.ini";
    auto staged = ini;
    staged += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    if (!CopyFileW(ini.c_str(), staged.c_str(), TRUE))
        return {1, L"Could not prepare a copy of yeet.ini. " + win32Error(GetLastError())};
    struct Cleanup {
        const std::filesystem::path& path;
        ~Cleanup() { DeleteFileW(path.c_str()); }
    } cleanup{staged};
    try {
        struct Setting { const wchar_t* section; const wchar_t* name; unsigned value; };
        const Setting pending[] = {
            {L"ports", L"http", requested.httpPort}, {L"ports", L"fastcgi", requested.fastcgiPort},
            {L"ports", L"mysql", requested.mysqlPort}, {L"web", L"max_body_mb", requested.web.maxBodyMb},
            {L"web", L"fastcgi_read_timeout", requested.web.fastcgiReadTimeout},
            {L"web", L"php_workers", requested.web.phpWorkers}, {L"web", L"access_log", requested.web.accessLog ? 1u : 0u}
        };
        for (const auto& item : pending) {
            if (!WritePrivateProfileStringW(item.section, item.name, std::to_wstring(item.value).c_str(), staged.c_str()))
                return {1, L"Could not write settings. " + win32Error(GetLastError())};
        }
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, staged.c_str());
        auto updated = ServiceRegistry::scan(applicationDirectory_, {}, {}, staged);
        const auto& next = updated.settings;
        if (sameEnvironment(settings_, next)) return {0, L"Settings are already up to date."};
        const auto stopped = checkSettingsChange(updated);
        if (!stopped.empty()) return {1, stopped};

        struct Port { const wchar_t* label; unsigned short previous, next; bool check; };
        const auto installed = [&](std::wstring_view service) {
            return std::any_of(updated.services.begin(), updated.services.end(),
                [&](const auto& item) { return item.name == service; });
        };
        const Port ports[] = {
            {L"Nginx HTTP", settings_.httpPort, next.httpPort, true},
            {L"PHP FastCGI", settings_.fastcgiPort, next.fastcgiPort, true},
            {L"MySQL", settings_.mysqlPort, next.mysqlPort, true},
            {L"MariaDB", settings_.mariaDbPort, next.mariaDbPort, installed(L"mariadb")},
            {L"PostgreSQL", settings_.postgresqlPort, next.postgresqlPort, installed(L"postgresql")}
        };
        for (const auto& port : ports) {
            if (!port.check || port.previous == port.next) continue;
            const auto label = std::wstring(port.label) + L" port " + std::to_wstring(port.next);
            for (const auto& other : ports)
                if (&port != &other && other.check && port.next == other.next)
                    return {1, label + L" is also assigned to " + other.label + L"."};
            const auto probe = PortChecker::check(port.next);
            if (probe.state == PortState::InUse) {
                auto message = label + L" is already in use";
                if (probe.processId) message += L" by PID " + std::to_wstring(probe.processId);
                if (!probe.executable.empty()) message += L" (" + probe.executable + L")";
                return {1, message + L". Choose another port."};
            }
            if (probe.state == PortState::PermissionDenied)
                return {1, L"Windows would not let Yeet bind " + label + L". Choose another port."};
            if (probe.state != PortState::Free)
                return {1, L"Could not check " + label + L". " + win32Error(probe.error)};
        }
        if (settings_.httpPort != next.httpPort || settings_.fastcgiPort != next.fastcgiPort || settings_.web != next.web) {
            for (const auto& service : updated.services) {
                if (service.name != L"nginx") continue;
                if (!ConfigManager::managedNginx(service.workingDirectory))
                    return {1, L"The selected Nginx runtime uses a custom nginx.conf. Update that file together with yeet.ini instead."};
            }
        }
        applySettings(std::move(updated), staged);
        return {0, L"Settings saved. Start any services you stopped."};
    } catch (const ConfigError& error) {
        return {1, error.message};
    }
}

void ServiceManager::rotateAccessLog() {
    if (!settings_.web.accessLog) return;
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, serviceCommandMutex));
    if (!mutex) return;
    const DWORD acquired = WaitForSingleObject(mutex.get(), 0);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED) return;
    const Unlock unlock{mutex.get()};
    for (auto& entry : services_)
        if (entry.name == L"nginx") entry.runtime->rotateAccessLog();
}
ServiceResult ServiceManager::shutdown() {
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, serviceCommandMutex));
    if (!mutex) return {2, L"Could not serialize tray shutdown with another Yeet service command. Keep the tray open and retry."};
    const DWORD acquired = WaitForSingleObject(mutex.get(), INFINITE);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
        return {2, L"Could not acquire the Yeet service command lock. Keep the tray open and retry."};
    struct Release { HANDLE handle; ~Release() { ReleaseMutex(handle); } } release{mutex.get()};
    ServiceResult result{0, L""};
    for (auto it = services_.rbegin(); it != services_.rend(); ++it) {
        const auto stopped = it->runtime->execute(Operation::Stop, settings_);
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
    // Serialize whole stack transactions as well as individual commands in this
    // Windows session. Per-runtime file locks still protect persisted identity.
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, serviceCommandMutex));
    if (!mutex) return {1, win32Error(GetLastError())};
    const DWORD acquired = WaitForSingleObject(mutex.get(), 0);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
        return {1, L"Another Yeet service command is active; retry when it finishes."};
    struct Release { HANDLE handle; ~Release() { ReleaseMutex(handle); } } release{mutex.get()};
    if (!name.empty()) {
        for (auto& service : services_)
            if (service.name == name) return service.runtime->execute(operation, settings_);
        return {2, L"Unknown service: " + std::wstring(name) + L". Service is not configured."};
    }
    ServiceResult result{0, L""};
    if (services_.empty()) return {0, L"No local service runtimes were found under bin/. Add a runtime, then run Yeet again."};
    auto apply = [&](Entry& service, Operation action) {
        auto current = service.runtime->execute(action, settings_);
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
            const auto state = service.runtime->execute(Operation::Status, settings_);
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
