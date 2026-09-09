#pragma once
#include "ServiceRuntime.h"
#include <memory>
#include <vector>
#include <string_view>
namespace yeet {
class ServiceManager {
public:
    explicit ServiceManager(const AppConfig& config);
    ServiceResult startAll() { return command(Operation::Start); }
    ServiceResult stopAll() { return command(Operation::Stop); }
    ServiceResult restartAll() { return command(Operation::Restart); }
    ServiceResult status() { return command(Operation::Status); }
    ServiceResult command(Operation operation, std::wstring_view name = {});
private:
    struct Entry { std::wstring name; std::unique_ptr<ServiceRuntime> runtime; };
    std::vector<Entry> services_; // Dependency order: PHP, then Nginx.
};
}
