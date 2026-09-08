#include "ServiceManager.h"

namespace yeet {

ServiceResult ServiceManager::startAll() const noexcept {
    return {3, L"Service management is not implemented yet. No services were started."};
}

ServiceResult ServiceManager::stopAll() const noexcept {
    return {3, L"Service management is not implemented yet. No services were stopped."};
}

ServiceResult ServiceManager::restartAll() const noexcept {
    return {3, L"Service management is not implemented yet. No services were restarted."};
}

ServiceResult ServiceManager::status() const noexcept {
    return {0, L"Yeet\n\nNo services are configured. Service management is not implemented yet."};
}

} // namespace yeet
