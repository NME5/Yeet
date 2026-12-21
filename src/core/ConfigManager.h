#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace yeet {
struct ProjectSite { std::wstring name, domain; std::filesystem::path directory, documentRoot; };
class ConfigManager {
public:
    static std::vector<ProjectSite> rescan(const std::filesystem::path& applicationDirectory,
        unsigned short httpPort = 8080, unsigned short fastcgiPort = 9000, const std::wstring& tld = L"test");
    static bool updateHosts(const std::vector<ProjectSite>& sites, std::wstring& message);
};
}
