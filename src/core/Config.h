#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace yeet {
struct WebSettings {
    unsigned maxBodyMb = 64;
    unsigned fastcgiReadTimeout = 180;
    unsigned phpWorkers = 2;
    bool accessLog = false;
    bool operator==(const WebSettings&) const = default;
};
struct ServiceConfig {
    std::wstring name, version, executable, workingDirectory, arguments;
    std::wstring dataDirectory, gracefulExecutable, gracefulArguments;
    std::vector<std::wstring> environment;
    unsigned short port = 0;
    unsigned maxBodyMb = 64;
    bool operator==(const ServiceConfig&) const = default;
};
struct AppSettings {
    std::wstring tld = L"test";
    unsigned short httpPort = 8080, httpsPort = 443, fastcgiPort = 9000;
    unsigned short mysqlPort = 3306, mariaDbPort = 3307, postgresqlPort = 5432;
    bool autoStart = false;
    WebSettings web;
    std::map<std::wstring, std::wstring> activeVersions;
};
struct AppConfig { std::vector<ServiceConfig> services; AppSettings settings; };
struct ConfigError { std::wstring message; };
unsigned parseSettingNumber(std::wstring_view text, const std::wstring& label, unsigned minimum, unsigned maximum);
class ConfigLoader {
public:
    static std::filesystem::path defaultPath();
    static AppConfig load(const std::filesystem::path& file);
};
}
