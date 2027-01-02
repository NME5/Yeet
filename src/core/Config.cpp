#include "Config.h"
#include "ServiceRegistry.h"
#include <windows.h>

namespace yeet {
unsigned parseSettingNumber(std::wstring_view text, const std::wstring& label, unsigned minimum, unsigned maximum) {
    unsigned number = 0;
    if (!text.empty() && text.size() <= 5 && text.find_first_not_of(L"0123456789") == std::wstring_view::npos) {
        for (const wchar_t c : text) number = number * 10 + static_cast<unsigned>(c - L'0');
        if (number >= minimum && number <= maximum) return number;
    }
    throw ConfigError{label + L" must be a whole number from " + std::to_wstring(minimum) +
        L" to " + std::to_wstring(maximum) + L"."};
}
std::filesystem::path ConfigLoader::defaultPath() {
    std::wstring module(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!size || size >= module.size()) throw ConfigError{L"Could not resolve Yeet's executable directory."};
    module.resize(size);
    return std::filesystem::path(module).parent_path() / L"yeet.ini";
}
AppConfig ConfigLoader::load(const std::filesystem::path& file) {
    if (!std::filesystem::exists(file)) {
        if (!WritePrivateProfileStringW(L"app", L"tld", L"test", file.c_str()) ||
            !WritePrivateProfileStringW(L"app", L"auto_start", L"0", file.c_str()) ||
            !WritePrivateProfileStringW(L"ports", L"http", L"8080", file.c_str()) ||
            !WritePrivateProfileStringW(L"ports", L"https", L"443", file.c_str()) ||
            !WritePrivateProfileStringW(L"ports", L"fastcgi", L"9000", file.c_str()) ||
            !WritePrivateProfileStringW(L"ports", L"mysql", L"3306", file.c_str()) ||
            !WritePrivateProfileStringW(L"ports", L"mariadb", L"3307", file.c_str()) ||
            !WritePrivateProfileStringW(L"ports", L"postgresql", L"5432", file.c_str()))
            throw ConfigError{L"Could not create default yeet.ini: " + file.wstring()};
    }
    return ServiceRegistry::scan(file.parent_path());
}
}
