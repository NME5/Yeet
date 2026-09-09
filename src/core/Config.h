#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace yeet {
struct ServiceConfig {
    std::wstring name, executable, workingDirectory, arguments;
};
struct AppConfig { std::vector<ServiceConfig> services; };
struct ConfigError { std::wstring message; };
class ConfigLoader {
public:
    static std::filesystem::path defaultPath();
    static AppConfig load(const std::filesystem::path& file);
};
}
