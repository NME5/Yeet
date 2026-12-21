#include "ConfigManager.h"
#include "Win32.h"
#include <windows.h>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <shellapi.h>
namespace yeet {
namespace {
std::wstring safeName(std::wstring_view name) {
    std::wstring result;
    for (wchar_t c : name) {
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9')) result.push_back(c);
        else if (c == L'-' || c == L'_' || c == L' ') {
            if (!result.empty() && result.back() != L'-') result.push_back(L'-');
        } else return {};
    }
    if (result.empty() || result.size() > 63 || result.front() == L'-' || result.back() == L'-') return {};
    return result;
}
bool ignoredProject(std::wstring_view name) {
    if (name.empty() || name.front() == L'.') return true;
    std::wstring folded(name);
    for (auto& character : folded)
        if (character >= L'A' && character <= L'Z') character += L'a' - L'A';
    return folded == L"node_modules" || folded == L"temp" || folded == L"tmp" ||
        folded.ends_with(L".tmp") || folded.ends_with(L".temp");
}
void atomicWrite(const std::filesystem::path& path, const std::wstring& text) {
    const std::string bytes = [&] {
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        if (!size) throw std::runtime_error("Could not encode site configuration");
        std::string result(static_cast<size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
        return result;
    }();
    auto temporary = path;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Could not create temporary site configuration");
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == static_cast<DWORD>(bytes.size()) && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        throw std::runtime_error("Could not atomically replace site configuration");
    }
}
}

std::vector<ProjectSite> ConfigManager::rescan(const std::filesystem::path& applicationDirectory,
    unsigned short httpPort, unsigned short fastcgiPort, const std::wstring& tld) {
    std::vector<ProjectSite> sites;
    const auto root = applicationDirectory / L"www";
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error) return sites;
    const auto output = applicationDirectory / L"config/generated/sites";
    std::filesystem::create_directories(output, error);
    if (error) return sites;
    const auto templatePath = applicationDirectory / L"config/templates/site.conf.tpl";
    std::wifstream templateFile(templatePath);
    std::wstring pattern;
    if (templateFile) pattern.assign(std::istreambuf_iterator<wchar_t>(templateFile), {});
    if (pattern.empty()) return sites;
    std::set<std::wstring> domains;
    std::set<std::wstring> generated;
    for (const auto& entry : std::filesystem::directory_iterator(root, error)) {
        if (error || !entry.is_directory(error)) continue;
        const auto name = entry.path().filename().wstring();
        if (ignoredProject(name)) continue;
        const auto normalized = safeName(name);
        if (normalized.empty()) continue;
        const auto domain = normalized + L"." + tld;
        if (!domains.insert(domain).second) continue;
        const auto publicFolder = entry.path() / L"public";
        const auto documentRoot = std::filesystem::is_directory(publicFolder, error) ? publicFolder : entry.path();
        auto path = documentRoot.generic_wstring();
        if (path.find_first_of(L"\";{}$#\r\n") != std::wstring::npos) continue;
        std::wstring config = pattern;
        auto replace = [&config](std::wstring_view key, const std::wstring& value) {
            size_t offset = 0;
            while ((offset = config.find(key, offset)) != std::wstring::npos) { config.replace(offset, key.size(), value); offset += value.size(); }
        };
        replace(L"@HTTP_PORT@", std::to_wstring(httpPort));
        replace(L"@FASTCGI_PORT@", std::to_wstring(fastcgiPort));
        replace(L"@DOMAIN@", domain);
        replace(L"@DOCROOT@", path);
        try { atomicWrite(output / (normalized + L".conf"), config); }
        catch (...) { continue; }
        generated.insert(normalized + L".conf");
        sites.push_back({name, domain, entry.path(), documentRoot});
    }
    for (const auto& entry : std::filesystem::directory_iterator(output, error)) {
        if (error || entry.path().extension() != L".conf") continue;
        if (!generated.contains(entry.path().filename().wstring())) std::filesystem::remove(entry.path(), error);
    }
    return sites;
}

bool ConfigManager::updateHosts(const std::vector<ProjectSite>& sites, std::wstring& message) {
    wchar_t module[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    if (!length || length >= std::size(module)) { message = L"Could not locate Yeet helper."; return false; }
    const auto helper = std::filesystem::path(std::wstring_view(module, length)).parent_path() / L"yeet-hosts-helper.exe";
    if (!std::filesystem::is_regular_file(helper)) { message = L"Yeet hosts helper is missing: " + helper.wstring(); return false; }
    std::wstring parameters = L"sync";
    for (const auto& site : sites) {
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
