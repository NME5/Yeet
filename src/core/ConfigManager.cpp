#include "ConfigManager.h"
#include "Win32.h"
#include <algorithm>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <optional>
#include <set>
#include <shellapi.h>
#include <sstream>
#include <string_view>

namespace yeet {
namespace fs = std::filesystem;
namespace {
std::wstring lowerAscii(std::wstring text) {
    for (auto& c : text)
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
    return text;
}

std::wstring safeName(std::wstring_view name) {
    std::wstring result;
    for (wchar_t c : name) {
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9')) result.push_back(c);
        else if (c == L'-' || c == L'_' || c == L' ') {
            if (!result.empty() && result.back() != L'-') result.push_back(L'-');
        } else return {};
    }
    if (result.empty() || result.size() > 63 || result.back() == L'-') return {};
    return result;
}

bool ignoredProject(const std::wstring& name) {
    return name.empty() || name.front() == L'.' || name == L"node_modules" || name == L"temp" ||
        name == L"tmp" || name.ends_with(L".tmp") || name.ends_with(L".temp");
}

std::string readFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw ConfigError{L"Could not read " + path.wstring()};
    std::string contents((std::istreambuf_iterator<char>(file)), {});
    if (file.bad()) throw ConfigError{L"Could not read " + path.wstring()};
    return contents;
}

std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int length = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, nullptr, 0, nullptr, nullptr);
    if (!size) throw ConfigError{L"Could not encode Nginx configuration as UTF-8."};
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, bytes.data(), size, nullptr, nullptr))
        throw ConfigError{L"Could not encode Nginx configuration as UTF-8."};
    return bytes;
}

std::string nginxPath(const fs::path& path) {
    const auto value = path.generic_wstring();
    if (value.find_first_of(L"\"$\\\r\n") != std::wstring::npos)
        throw ConfigError{L"Nginx cannot use this path: " + path.wstring()};
    return utf8(value);
}

std::string render(std::string_view pattern,
    std::initializer_list<std::pair<std::string_view, std::string_view>> replacements) {
    std::string result;
    size_t offset = 0;
    while (offset < pattern.size()) {
        const size_t start = pattern.find('@', offset);
        result += pattern.substr(offset, start == std::string_view::npos ? start : start - offset);
        if (start == std::string_view::npos) break;
        const size_t end = pattern.find('@', start + 1);
        if (end == std::string_view::npos) {
            result += pattern.substr(start);
            break;
        }
        const auto name = pattern.substr(start + 1, end - start - 1);
        const auto entry = std::find_if(replacements.begin(), replacements.end(),
            [name](const auto& replacement) { return replacement.first == name; });
        if (entry == replacements.end()) {
            result += '@';
            offset = start + 1;
        } else {
            result += entry->second;
            offset = end + 1;
        }
    }
    return result;
}

std::wstring siteOption(const ProjectSite& site, const wchar_t* name, const wchar_t* fallback) {
    const auto file = site.directory / L"yeet-site.ini";
    wchar_t value[1024]{};
    const DWORD size = GetPrivateProfileStringW(L"site", name, fallback, value, static_cast<DWORD>(std::size(value)), file.c_str());
    if (size >= std::size(value) - 1) throw ConfigError{L"Option is too long in " + file.wstring() + L": " + name};
    return {value, size};
}

bool siteFlag(const ProjectSite& site, const wchar_t* name) {
    const auto value = siteOption(site, name, L"0");
    if (value == L"1") return true;
    if (value == L"0") return false;
    throw ConfigError{L"Use 0 or 1 for " + std::wstring(name) + L" in " + (site.directory / L"yeet-site.ini").wstring()};
}

constexpr wchar_t defaultPrivateDirs[] = L"config,private,node_modules,vendor";
std::string directoryPattern(std::wstring_view dirs, const fs::path& ini = {}) {
    std::string result;
    while (!dirs.empty()) {
        const size_t comma = dirs.find(L',');
        auto name = dirs.substr(0, comma);
        const auto first = name.find_first_not_of(L" \t");
        if (first != std::wstring_view::npos) {
            name = name.substr(first, name.find_last_not_of(L" \t") - first + 1);
            if (name == L"." || name == L".." || name.ends_with(L".") ||
                name.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.()- ") != std::wstring_view::npos)
                throw ConfigError{L"Use literal directory names separated by commas in " + ini.wstring()};
            if (!result.empty()) result += '|';
            for (const wchar_t ch : name) {
                if (ch == L'.' || ch == L'(' || ch == L')') result += '\\';
                result += static_cast<char>(ch);
            }
        }
        if (comma == std::wstring_view::npos) break;
        dirs.remove_prefix(comma + 1);
    }
    return result;
}

std::string protect(std::string privateDirs, std::string noPhpDirs, bool rootOnly = false) {
    // Match normalized URI path components, including case-insensitive Windows filenames.
    std::string rules = R"nginx(location ~* "[:\x5c]|[ .](?:/|$)|~[0-9]" { return 404; }
    location ~* "/\.(?!well-known(?:/|$))" { return 404; }
    location ~* "/[^/]*\(reference\)(?:/|$)" { return 404; }
    location ~* "/(?:yeet-site\.ini|(?:config|secrets)\.inc\.php)(?:/|$)|\.(?:lock|zip|7z|rar|tar|tgz|gz|bz2|sql|bak|old|orig|swp|phtml|phar|php[0-9]+|inc)(?:/|$)" { return 404; }
    location ~* "\.php/" { return 404; }
    )nginx";
    if (!privateDirs.empty())
        rules += std::string("location ~* \"") + (rootOnly ? "^" : "") + "/(?:" + privateDirs + ")(?:/|$)\" { return 404; }\n    ";
    rules += "location ~* \"/(?:upload|uploads|cache|songs|\\.well-known";
    if (!noPhpDirs.empty()) rules += '|' + noPhpDirs;
    rules += ")/.*\\.php$\" { return 404; }";
    return rules;
}

std::string mimeTypes(const fs::path& runtime) {
    auto source = readFile(runtime / L"conf/mime.types");
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '#') {
            const auto end = source.find('\n', i);
            source.erase(i, end == std::string::npos ? end : end - i);
        }
        if (i < source.size() && (source[i] == '{' || source[i] == '}' || source[i] == ';')) source[i] = ' ';
    }
    std::istringstream tokens(source);
    std::set<std::string> present;
    for (std::string token; tokens >> token;) present.insert(std::move(token));

    struct Mime { const char* extension; const char* type; };
    constexpr Mime supported[] = {{"js", "text/javascript"}, {"mjs", "text/javascript"},
        {"wasm", "application/wasm"}, {"mp3", "audio/mpeg"}, {"wav", "audio/wav"},
        {"m4a", "audio/mp4"}, {"ogg", "audio/ogg"}};
    std::string additional;
    for (const auto& type : supported) {
        if (present.contains(type.extension)) continue;
        additional += ' ';
        additional += type.type;
        additional += ' ';
        additional += type.extension;
        additional += ';';
    }
    return additional.empty() ? "include mime.types;" : "include mime.types;\n    types {" + additional + " }";
}

std::string phpHandler(unsigned short port) {
    return "try_files $uri =404;\n"
        "            include fastcgi_params;\n"
        "            fastcgi_pass 127.0.0.1:" + std::to_string(port) + ";\n"
        "            fastcgi_param SCRIPT_FILENAME $request_filename;";
}

std::string phpMyAdminLocations(const std::string& handler) {
    return "location = /phpmyadmin { return 302 /phpmyadmin/; }\n"
        "        location ~* ^/phpmyadmin/(?:index|url|show_config_errors)\\.php$ {\n"
        "            " + handler + "\n"
        "        }\n"
        "        location ~* ^/phpmyadmin/(?:libraries|setup|templates|examples|sql|vendor)(?:/|$) { return 404; }\n"
        "        location ~* ^/phpmyadmin/.*\\.php$ { return 404; }\n"
        "        location /phpmyadmin/ { try_files $uri $uri/ =404; }";
}

void createDirectory(const fs::path& path) {
    std::error_code error;
    fs::create_directories(path, error);
    if (error) throw ConfigError{L"Could not create " + path.wstring() + L". " + win32Error(static_cast<DWORD>(error.value()))};
}

void writeNginx(const fs::path& path, const std::string& contents,
    const std::function<void(const fs::path&)>& validate) {
    const auto temporary = path.parent_path() / (L"yeet-nginx-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()) + L".tmp.conf");
    UniqueHandle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) throw ConfigError{L"Could not create temporary Nginx configuration. " + win32Error(GetLastError())};
    struct Cleanup {
        const fs::path& path;
        ~Cleanup() { DeleteFileW(path.c_str()); }
    } cleanup{temporary};
    DWORD written = 0;
    const auto count = static_cast<DWORD>(contents.size());
    const bool ok = WriteFile(file.get(), contents.data(), count, &written, nullptr) && written == count &&
        FlushFileBuffers(file.get());
    file.reset();
    if (!ok) throw ConfigError{L"Could not write temporary Nginx configuration."};
    if (validate) validate(temporary);
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw ConfigError{L"Could not replace Nginx configuration. " + win32Error(GetLastError())};
}
}

std::vector<ProjectSite> ConfigManager::discover(const fs::path& applicationDirectory, const std::wstring& tld) {
    std::vector<ProjectSite> sites;
    const auto root = applicationDirectory / L"www";
    std::error_code error;
    if (!fs::is_directory(root, error)) return sites;
    const auto phpMyAdmin = root / L"phpmyadmin";
    if (fs::is_regular_file(phpMyAdmin / L"index.php", error))
        sites.push_back({L"phpMyAdmin", L"localhost", phpMyAdmin, phpMyAdmin, true});

    std::vector<ProjectSite> projects;
    fs::directory_iterator current(root, fs::directory_options::skip_permission_denied, error);
    const fs::directory_iterator end;
    for (; !error && current != end; current.increment(error)) {
        const auto& entry = *current;
        std::error_code entryError;
        if (!entry.is_directory(entryError)) continue;
        const auto name = entry.path().filename().wstring();
        const auto folded = lowerAscii(name);
        if (ignoredProject(folded) || folded == L"phpmyadmin") continue;
        const auto normalized = safeName(name);
        if (normalized.empty()) continue;
        const auto publicFolder = entry.path() / L"public";
        const auto documentRoot = fs::is_directory(publicFolder, entryError) ? publicFolder : entry.path();
        projects.push_back({name, normalized + L"." + tld, entry.path(), documentRoot});
    }
    if (error) throw ConfigError{L"Could not scan Yeet projects. " + win32Error(static_cast<DWORD>(error.value()))};
    std::sort(projects.begin(), projects.end(), [](const auto& a, const auto& b) {
        if (a.domain == b.domain) return a.name < b.name;
        return a.domain < b.domain;
    });
    projects.erase(std::unique(projects.begin(), projects.end(),
        [](const auto& a, const auto& b) { return a.domain == b.domain; }), projects.end());
    sites.insert(sites.end(), projects.begin(), projects.end());
    return sites;
}

std::wstring ConfigManager::siteAddress(const ProjectSite& site, unsigned short httpPort) {
    return site.domain + L":" + std::to_wstring(httpPort) + (site.phpMyAdmin ? L"/phpmyadmin" : L"");
}

bool ConfigManager::managedNginx(const fs::path& runtime) {
    const auto path = runtime / L"conf/nginx.conf";
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return true;
        throw ConfigError{L"Could not inspect Nginx configuration. " + win32Error(error)};
    }
    const auto config = readFile(path);
    return config.starts_with("# Yeet-managed configuration") ||
        (config.find("logs/yeet-nginx-error.log") != std::string::npos &&
         config.find("generated/sites/*.conf") != std::string::npos);
}

bool ConfigManager::prepareNginx(const fs::path& applicationDirectory, const fs::path& runtime,
    const AppSettings& settings, bool force, const std::function<void(const fs::path&)>& validate) {
    if (!force && !managedNginx(runtime)) return false;

    const auto path = runtime / L"conf/nginx.conf";
    const auto root = applicationDirectory / L"www";
    const auto logs = applicationDirectory / L"logs";
    createDirectory(path.parent_path());
    createDirectory(root);
    createDirectory(logs);
    createDirectory(runtime / L"logs");
    const auto mainTemplate = readFile(applicationDirectory / L"resources/nginx.conf.example");
    const auto siteTemplate = readFile(applicationDirectory / L"config/templates/site.conf.tpl");
    if (mainTemplate.find("@PROJECTS@") == std::string::npos || siteTemplate.find("@PROTECTION@") == std::string::npos)
        throw ConfigError{L"Yeet's Nginx templates need an update. Reinstall Yeet or copy the matching resources and config/templates folders."};

    const auto port = std::to_string(settings.httpPort);
    const auto handler = phpHandler(settings.fastcgiPort);
    std::string projects, phpMyAdmin;
    for (const auto& site : discover(applicationDirectory, settings.tld)) {
        if (site.phpMyAdmin) {
            phpMyAdmin = phpMyAdminLocations(handler);
            continue;
        }
        const auto ini = site.directory / L"yeet-site.ini";
        const auto rules = protect(directoryPattern(siteOption(site, L"private_dirs", defaultPrivateDirs), ini),
            directoryPattern(siteOption(site, L"no_php_dirs", L""), ini));
        const std::string_view headers = siteFlag(site, L"cross_origin_isolation") ?
            "add_header Cross-Origin-Opener-Policy same-origin always;\n"
            "    add_header Cross-Origin-Embedder-Policy require-corp always;" : "";
        const std::string_view fallback = siteFlag(site, L"front_controller") ? "/index.php?$query_string" : "=404";
        projects += render(siteTemplate, {{"HTTP_PORT", port}, {"DOMAIN", utf8(site.domain)},
            {"DOCROOT", nginxPath(site.documentRoot)}, {"SITE_HEADERS", headers}, {"PROTECTION", rules},
            {"FALLBACK", fallback}, {"PHP_HANDLER", handler}});
        projects += '\n';
    }
    const auto logDirective = settings.web.accessLog ?
        "log_format yeet '$time_iso8601 $host \"$request_method $uri\" $status $body_bytes_sent $request_time';\n"
        "    access_log \"" + nginxPath(logs / L"nginx-access.log") + "\" yeet;" : "access_log off;";
    const auto config = render(mainTemplate, {{"HTTP_PORT", port}, {"WEB_ROOT", nginxPath(root)},
        {"MIME_TYPES", mimeTypes(runtime)}, {"MAX_BODY", std::to_string(settings.web.maxBodyMb) + "m"},
        {"FASTCGI_TIMEOUT", std::to_string(settings.web.fastcgiReadTimeout) + "s"}, {"ACCESS_LOG", logDirective},
        {"PROTECTION", protect(directoryPattern(defaultPrivateDirs), {}, true)}, {"PHPMYADMIN", phpMyAdmin},
        {"PHP_HANDLER", handler}, {"PROJECTS", projects}});
    writeNginx(path, config, validate);
    return true;
}
bool ConfigManager::updateHosts(const std::vector<ProjectSite>& sites, std::wstring& message) {
    wchar_t module[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    if (!length || length >= std::size(module)) { message = L"Could not locate Yeet helper."; return false; }
    const auto helper = std::filesystem::path(std::wstring_view(module, length)).parent_path() / L"yeet-hosts-helper.exe";
    if (!std::filesystem::is_regular_file(helper)) { message = L"Yeet hosts helper is missing: " + helper.wstring(); return false; }
    std::wstring parameters = L"sync";
    for (const auto& site : sites) {
        if (site.phpMyAdmin) continue;
        if (site.domain.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-.") != std::wstring::npos ||
            site.domain.empty() || site.domain.front() == L'.' || site.domain.back() == L'.') continue;
        if (parameters.size() + site.domain.size() + 1 >= 30000) {
            message = L"Too many local projects to update the Windows hosts file in one pass.";
            return false;
        }
        parameters += L" " + site.domain;
    }
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS;
    launch.lpVerb = L"runas";
    launch.lpFile = helper.c_str();
    launch.lpParameters = parameters.c_str();
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch)) {
        const DWORD error = GetLastError();
        message = error == ERROR_CANCELLED ? L"Hosts update was cancelled." : win32Error(error);
        return false;
    }
    UniqueHandle process(launch.hProcess);
    if (WaitForSingleObject(process.get(), 30000) != WAIT_OBJECT_0) {
        message = L"Hosts helper did not finish within 30 seconds.";
        return false;
    }
    DWORD code = 1;
    if (!GetExitCodeProcess(process.get(), &code) || code != 0) {
        message = L"The elevated hosts helper failed (exit code " + std::to_wstring(code) + L").";
        return false;
    }
    message = L"Local project host entries updated.";
    return true;
}
}
