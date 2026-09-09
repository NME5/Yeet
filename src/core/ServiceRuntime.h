#pragma once

#include "NginxService.h"
#include "Service.h"
#include <optional>

#include <string>

namespace yeet {

// One configured service's process identity and serialized state transaction.
class ServiceRuntime {
public:
    explicit ServiceRuntime(const ServiceConfig& config);
    ServiceResult execute(Operation operation);

private:
    ServiceResult executePhp(Operation operation);
    UniqueHandle acquireState(DWORD& error) const;
    bool loadService(HANDLE state, DWORD& error);
    bool saveService(HANDLE state, DWORD& error) const;
    bool clearService(HANDLE state, DWORD& error) const noexcept;
    ServiceConfig config_;
    std::optional<NginxService> nginx_;
    std::wstring stateFilePath_;
    Process master_;
    unsigned long long expectedCreationTime_ = 0;
    bool stopRequested_ = false;
};

} // namespace yeet
