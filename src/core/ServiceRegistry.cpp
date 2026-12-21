#include "ServiceRegistry.h"
#include <windows.h>
#include <algorithm>
#include <string_view>

namespace yeet {
namespace {
std::wstring readString(const wchar_t* section, const wchar_t* key, const std::wstring& fallback, const std::filesystem::path& file) {
    wchar_t value[512]{};
    GetPrivateProfileStringW(section, key, fallback.c_str(), value, static_cast<DWORD>(std::size(value)), file.c_str());
    return value;
}
unsigned short readPort(const wchar_t* key, unsigned short fallback, const std::filesystem::path& file) {
    const auto value = readString(L"ports", key, std::to_wstring(fallback), file);
    unsigned number = 0;
    if (value.empty() || value.size() > 5) throw ConfigError{L"Invalid port in yeet.ini: " + std::wstring(key)};
    for (wchar_t c : value) {
        if (c < L'0' || c > L'9') throw ConfigError{L"Invalid port in yeet.ini: " + std::wstring(key)};
        number = number * 10 + static_cast<unsigned>(c - L'0');
    }
    if (!number || number > 65535) throw ConfigError{L"Port outside 1-65535 in yeet.ini: " + std::wstring(key)};
    return static_cast<unsigned short>(number);
}
bool readBoolean(const wchar_t* key, bool fallback, const std::filesystem::path& file) {
    const auto value = readString(L"app", key, fallback ? L"1" : L"0", file);
    if (value == L"1") return true;
    if (value == L"0") return false;
    throw ConfigError{L"Invalid boolean in yeet.ini: " + std::wstring(key) + L" (use 0 or 1)."};
}
std::filesystem::path executableFor(const std::filesystem::path& folder, const std::wstring& service) {
    if (service == L"nginx") return folder / L"nginx.exe";
    if (service == L"php") return folder / L"php-cgi.exe";
    if (service == L"mysql") return folder / L"bin" / L"mysqld.exe";
    if (service == L"mariadb") {
        auto path = folder / L"bin" / L"mariadbd.exe";
        if (!std::filesystem::exists(path)) path = folder / L"bin" / L"mysqld.exe";
        return path;
    }
    if (service == L"postgresql") return folder / L"bin" / L"postgres.exe";
    return {};
}
bool versionLess(std::wstring_view left, std::wstring_view right) {
    size_t a = 0, b = 0;
    while (a < left.size() && b < right.size()) {
        const bool leftDigit = left[a] >= L'0' && left[a] <= L'9';
        const bool rightDigit = right[b] >= L'0' && right[b] <= L'9';
        if (leftDigit && rightDigit) {
            size_t endA = a, endB = b;
            while (endA < left.size() && left[endA] >= L'0' && left[endA] <= L'9') ++endA;
            while (endB < right.size() && right[endB] >= L'0' && right[endB] <= L'9') ++endB;
            size_t significantA = a, significantB = b;
            while (significantA + 1 < endA && left[significantA] == L'0') ++significantA;
            while (significantB + 1 < endB && right[significantB] == L'0') ++significantB;
            const size_t digitsA = endA - significantA, digitsB = endB - significantB;
            if (digitsA != digitsB) return digitsA < digitsB;
            const int comparison = left.substr(significantA, digitsA).compare(right.substr(significantB, digitsB));
            if (comparison) return comparison < 0;
            a = endA;
            b = endB;
            continue;
        }
        const wchar_t ca = left[a] >= L'A' && left[a] <= L'Z' ? left[a] + (L'a' - L'A') : left[a];
        const wchar_t cb = right[b] >= L'A' && right[b] <= L'Z' ? right[b] + (L'a' - L'A') : right[b];
        if (ca != cb) return ca < cb;
        ++a;
        ++b;
    }
    return a == left.size() && b != right.size();
}
}
std::vector<ServiceConfig> ServiceRegistry::available(const std::filesystem::path& root, const std::wstring& service) {
    std::vector<ServiceConfig> result;
    const auto base = root / L"bin" / service;
    const auto flat = executableFor(base, service);
    std::error_code error;
    if (std::filesystem::is_regular_file(flat, error)) result.push_back({service, L"default", flat.wstring(), flat.parent_path().wstring(), {}, {}, {}, {}, {}, 0});
    error.clear();
    if (std::filesystem::is_directory(base, error)) {
        for (const auto& entry : std::filesystem::directory_iterator(base, error)) {
            if (error || !entry.is_directory(error)) continue;
            const auto executable = executableFor(entry.path(), service);
            if (std::filesystem::is_regular_file(executable, error)) result.push_back({service, entry.path().filename().wstring(), executable.wstring(), executable.parent_path().wstring(), {}, {}, {}, {}, {}, 0});
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return versionLess(a.version, b.version); });
    return result;
}
AppConfig ServiceRegistry::scan(const std::filesystem::path& root,
    std::wstring_view overrideService, std::wstring_view overrideVersion) {
    AppConfig config;
    const auto file = root / L"yeet.ini";
    config.settings.tld = readString(L"app", L"tld", L"test", file);
    config.settings.autoStart = readBoolean(L"auto_start", false, file);
    for (auto& character : config.settings.tld)
        if (character >= L'A' && character <= L'Z') character += L'a' - L'A';
    const auto& tld = config.settings.tld;
    if (tld.empty() || tld.size() > 63 ||
        tld.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-") != std::wstring::npos ||
        tld.front() == L'-' || tld.back() == L'-')
        throw ConfigError{L"Invalid TLD in yeet.ini."};
    config.settings.httpPort = readPort(L"http", 8080, file);
    config.settings.httpsPort = readPort(L"https", 443, file);
    config.settings.fastcgiPort = readPort(L"fastcgi", 9000, file);
    config.settings.mysqlPort = readPort(L"mysql", 3306, file);
    config.settings.mariaDbPort = readPort(L"mariadb", 3307, file);
    config.settings.postgresqlPort = readPort(L"postgresql", 5432, file);
    for (const auto* name : {L"nginx", L"php", L"mysql", L"mariadb", L"postgresql"}) {
        const auto versions = available(root, name);
        auto selected = overrideService == name && !overrideVersion.empty()
            ? std::wstring(overrideVersion) : readString(L"versions", name, L"default", file);
        auto match = std::find_if(versions.begin(), versions.end(), [&](const auto& item) { return item.version == selected; });
        if (match == versions.end() && selected == L"default" && !versions.empty()) {
            selected = versions.back().version;
            WritePrivateProfileStringW(L"versions", name, selected.c_str(), file.c_str());
            match = std::prev(versions.end());
        }
        config.settings.activeVersions[name] = selected;
        if (match == versions.end()) {
            if (selected != L"default") throw ConfigError{L"Selected " + std::wstring(name) + L" version is not installed: " + selected};
            continue;
        }
        auto service = *match;
        if (service.name == L"nginx") service.port = config.settings.httpPort;
        if (service.name == L"php") {
            service.arguments = L"-b 127.0.0.1:" + std::to_wstring(config.settings.fastcgiPort);
            wchar_t path[32768]{};
            const DWORD pathLength = GetEnvironmentVariableW(L"PATH", path, static_cast<DWORD>(std::size(path)));
            const std::wstring inheritedPath = pathLength && pathLength < std::size(path) ? std::wstring(path, pathLength) : L"";
            service.environment.push_back(L"PHP_FCGI_MAX_REQUESTS=0");
            service.environment.push_back(L"PATH=" + std::filesystem::path(service.workingDirectory).wstring() + L";" + inheritedPath);
        }
        if (service.name == L"mysql" || service.name == L"mariadb") {
            service.port = service.name == L"mysql" ? config.settings.mysqlPort : config.settings.mariaDbPort;
            service.dataDirectory = (root / L"data" / service.name / service.version).wstring();
            const auto bin = std::filesystem::path(service.executable).parent_path();
            const auto installation = bin.parent_path();
            service.workingDirectory = installation.wstring();
            const std::wstring monitorOption = service.name == L"mysql" ? L"--no-monitor " : L"";
            service.arguments = monitorOption + L"--basedir=\"" + installation.wstring() + L"\" --datadir=\"" +
                service.dataDirectory + L"\" --port=" + std::to_wstring(service.port) + L" --bind-address=127.0.0.1 --console";
            service.gracefulExecutable = (bin / L"mysqladmin.exe").wstring();
            service.gracefulArguments = L"--protocol=TCP --host=127.0.0.1 --port=" + std::to_wstring(service.port) + L" -u root shutdown";
        } else if (service.name == L"postgresql") {
            service.port = config.settings.postgresqlPort;
            service.dataDirectory = (root / L"data/postgresql" / service.version).wstring();
            service.arguments = L"-D \"" + service.dataDirectory + L"\" -p " + std::to_wstring(service.port);
            const auto bin = std::filesystem::path(service.executable).parent_path();
            service.gracefulExecutable = (bin / L"pg_ctl.exe").wstring();
            service.gracefulArguments = L"stop -D \"" + service.dataDirectory + L"\" -m fast -w -t 10";
        }
        config.services.push_back(std::move(service));
    }
    return config;
}
}
