#include "ServiceManager.h"

namespace yeet {

ServiceResult ServiceManager::startAll() const noexcept {
    return {3, L"Start Services is not implemented in Phase 1. No services were started."};
}

ServiceResult ServiceManager::stopAll() const noexcept {
    return {3, L"Stop Services is not implemented in Phase 1. No services were stopped."};
}

ServiceResult ServiceManager::restartAll() const noexcept {
    return {3, L"Restart Services is not implemented in Phase 1. No services were restarted."};
}

ServiceResult ServiceManager::status() const noexcept {
    return {0, L"Yeet\n\nNo services are configured. Service management is a Phase 1 placeholder."};
}

} // namespace yeet
