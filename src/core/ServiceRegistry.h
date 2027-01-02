#pragma once
#include "Config.h"
namespace yeet {
class ServiceRegistry {
public:
    static AppConfig scan(const std::filesystem::path& applicationDirectory,
        std::wstring_view overrideService = {}, std::wstring_view overrideVersion = {},
        const std::filesystem::path& settingsFile = {});
    static std::vector<ServiceConfig> available(const std::filesystem::path& applicationDirectory,
        const std::wstring& service);
};
}
