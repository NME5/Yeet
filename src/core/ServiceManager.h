#pragma once

#include <string_view>

namespace yeet {

struct ServiceResult {
    int exitCode;
    std::wstring_view message;
};

// The placeholder backend owns no processes and reports no invented running state.
// UI and CLI use this same backend; process management belongs here later.
class ServiceManager {
public:
    ServiceResult startAll() const noexcept;
    ServiceResult stopAll() const noexcept;
    ServiceResult restartAll() const noexcept;
    ServiceResult status() const noexcept;
};

} // namespace yeet
