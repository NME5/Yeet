#include "ServiceManager.h"
namespace yeet {
ServiceManager::ServiceManager(const AppConfig& config) {
    for (const auto* name : {L"php", L"nginx"})
        for (const auto& service : config.services)
            if (service.name == name) services_.push_back({name, std::make_unique<ServiceRuntime>(service)});
}
ServiceResult ServiceManager::command(Operation operation, std::wstring_view name) {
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
        const auto action = operation == Operation::Restart ? Operation::Start : operation;
        if (!apply(service, action) && action == Operation::Start) {
            result.message += L"\nStartup incomplete; already-running services were left running.";
            break;
        }
    }
    return result;
}
}
