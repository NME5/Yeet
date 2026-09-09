#pragma once

#include "NginxService.h"

#include <string>

namespace yeet {

struct ServiceResult {
    int exitCode;
    std::wstring message;
};

// Both frontends use this backend. A small, exclusively opened state file lets
// independent commands safely reopen the Nginx master without a resident broker.
class ServiceManager {
public:
    explicit ServiceManager(const AppConfig& config);
    ServiceResult startAll();
    ServiceResult stopAll();
    ServiceResult restartAll();
    ServiceResult status();

private:
    enum class Operation { Start, Stop, Restart, Status };
    ServiceResult execute(Operation operation);
    UniqueHandle acquireState(DWORD& error) const;
    bool loadService(HANDLE state, DWORD& error);
    bool saveService(HANDLE state, DWORD& error) const;
    bool clearService(HANDLE state, DWORD& error) const noexcept;
    NginxService nginx_;
    std::wstring stateFilePath_;
    Process master_;
    unsigned long long expectedCreationTime_ = 0;
    bool stopRequested_ = false;
};

} // namespace yeet
