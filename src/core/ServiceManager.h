#pragma once
#include "ServiceRuntime.h"
#include <memory>
#include <vector>
#include <string_view>
#include <filesystem>
namespace yeet {
class ServiceManager {
public:
    explicit ServiceManager(const AppConfig& config, bool killOnOwnerExit = false);
    ServiceResult startAll() { return command(Operation::Start); }
    ServiceResult stopAll() { return command(Operation::Stop); }
    ServiceResult restartAll() { return command(Operation::Restart); }
    ServiceResult status() { return command(Operation::Status); }
    ServiceResult command(Operation operation, std::wstring_view name = {});
    ServiceResult reloadNginx() { return command(Operation::Reload, L"nginx"); }
    const AppSettings& settings() const noexcept { return settings_; }
    std::vector<std::wstring> serviceNames() const;
    std::vector<ServiceConfig> availableVersions(const std::wstring& service) const;
    ServiceResult switchVersion(const std::wstring& service, const std::wstring& version);
    ServiceResult rescan();
    ServiceResult saveSettings(const AppSettings& requested);
    void rotateAccessLog();
    ServiceResult shutdown();
    void setNotificationWindow(HWND window) noexcept;
private:
    std::wstring checkSettingsChange(const AppConfig& updated);
    void applySettings(AppConfig updated, const std::filesystem::path& stagedIni = {});
    struct Entry { std::wstring name; std::unique_ptr<ServiceRuntime> runtime; };
    std::vector<Entry> services_; // Database services, PHP, then Nginx.
    AppSettings settings_;
    std::filesystem::path applicationDirectory_;
    bool killOnOwnerExit_ = false;
    HWND notificationWindow_ = nullptr;
};
}
