#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include <map>
#include <vector>

namespace yeet {
struct ServiceConfig {
    std::wstring name, version, executable, workingDirectory, arguments;
    std::wstring dataDirectory, gracefulExecutable, gracefulArguments;
    std::vector<std::wstring> environment;
    unsigned short port = 0;
};
struct AppSettings {
    std::wstring tld = L"test";
    unsigned short httpPort = 8080, httpsPort = 443, fastcgiPort = 9000;
    unsigned short mysqlPort = 3306, mariaDbPort = 3307, postgresqlPort = 5432;
    bool autoStart = false;
    std::map<std::wstring, std::wstring> activeVersions;
};
struct AppConfig { std::vector<ServiceConfig> services; AppSettings settings; };
struct ConfigError { std::wstring message; };
class ConfigLoader {
public:
    static std::filesystem::path defaultPath();
    static AppConfig load(const std::filesystem::path& file);
};
}
