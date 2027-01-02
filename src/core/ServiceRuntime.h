#pragma once

#include "NginxService.h"
#include "Service.h"
#include <optional>
#include <atomic>

#include <string>

namespace yeet {

// One configured service's process identity and serialized state transaction.
class ServiceRuntime {
public:
    explicit ServiceRuntime(const ServiceConfig& config, bool killOnJobClose = false);
    ~ServiceRuntime();
    const ServiceConfig& config() const noexcept { return config_; }
    ServiceResult execute(Operation operation, const AppSettings& settings);
    bool setCrashCleanup(bool enabled) noexcept;
    void rotateAccessLog();
    void setNotificationWindow(HWND window) noexcept;

private:
    ServiceResult executePhp(Operation operation);
    ServiceResult executeDatabase(Operation operation);
    ServiceResult executeNginx(Operation operation, const AppSettings& settings);
    void refreshProcessWait() noexcept;
    static void CALLBACK processExited(void* context, BOOLEAN timedOut) noexcept;
    UniqueHandle acquireState(DWORD& error) const;
    bool loadService(HANDLE state, DWORD& error);
    bool saveService(HANDLE state, DWORD& error) const;
    bool clearService(HANDLE state, DWORD& error) const noexcept;
    ServiceConfig config_;
    std::optional<NginxService> nginx_;
    UniqueHandle job_;
    std::wstring stateFilePath_;
    Process master_;
    unsigned long long expectedCreationTime_ = 0;
    bool stopRequested_ = false;
    bool crashCleanupRequired_ = false;
    bool crashCleanupEnabled_ = false;
    HWND notificationWindow_ = nullptr;
    HANDLE processWait_ = nullptr;
    std::atomic<bool> expectedExit_{false};
};

} // namespace yeet
