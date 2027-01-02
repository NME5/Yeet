#pragma once
#include "Config.h"
#include <functional>

namespace yeet {
struct ProjectSite {
    std::wstring name, domain;
    std::filesystem::path directory, documentRoot;
    bool phpMyAdmin = false;
};
class ConfigManager {
public:
    static std::vector<ProjectSite> discover(const std::filesystem::path& applicationDirectory,
        const std::wstring& tld);
    static std::wstring siteAddress(const ProjectSite& site, unsigned short httpPort);
    static bool managedNginx(const std::filesystem::path& runtime);
    static bool prepareNginx(const std::filesystem::path& applicationDirectory,
        const std::filesystem::path& runtime, const AppSettings& settings, bool force = false,
        const std::function<void(const std::filesystem::path&)>& validate = {});
    static bool updateHosts(const std::vector<ProjectSite>& sites, std::wstring& message);
};
}
