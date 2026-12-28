#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wincrypt.h>
#include "../../resources/resource.h"

#include "../ui/Graphics.h"
#include <optional>
#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
constexpr wchar_t windowClass[] = L"Yeet.SetupWindow";
constexpr UINT installFinished = WM_APP + 1;
constexpr UINT installBegin = WM_APP + 2;
constexpr int idLocationLabel = 102;
constexpr int idLocation = 103;
constexpr int idBrowse = 104;
constexpr int idHint = 105;
constexpr int idProgress = 106;
constexpr int idStatus = 107;
constexpr int idLaunch = 108;
constexpr int idRemoveData = 109;
constexpr int idPhpMyAdmin = 110;
constexpr int idAddToPath = 111;
constexpr int idDesktopShortcut = 112;
constexpr int idBack = 201;
constexpr int idNext = 202;
constexpr int idInstall = 203;
constexpr int idFinish = 204;
constexpr int idCancel = 205;

enum class Page { Welcome, Location, Installing, Finished };
#ifdef YEET_UNINSTALLER
constexpr bool uninstallMode = true;
#else
constexpr bool uninstallMode = false;
#endif

struct WizardGraphics : yeet::ui::GraphicsBase<ID2D1DCRenderTarget> {
    WizardGraphics() {
        auto& body = fonts[yeet::ui::regular];
        body->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }

    bool draw(const DRAWITEMSTRUCT& item, float dpi, std::wstring_view text, bool heading) {
        using namespace yeet::ui;
        if (!canvas) {
            const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            if (FAILED(factory->CreateDCRenderTarget(&props, canvas.GetAddressOf()))) return false;
            if (FAILED(canvas->CreateSolidColorBrush(D2D1::ColorF(p.ink), brush.GetAddressOf()))) {
                canvas.Reset();
                return false;
            }
        }
        canvas->SetDpi(dpi, dpi);
        if (FAILED(canvas->BindDC(item.hDC, &item.rcItem))) return false;
        const auto size = canvas->GetSize();
        const auto bounds = D2D1::RectF(0, 0, size.width, size.height);
        canvas->BeginDraw();
        canvas->Clear(D2D1::ColorF(p.paper));
        if (item.CtlType == ODT_BUTTON) {
            const bool primary = item.CtlID == idNext || item.CtlID == idInstall || item.CtlID == idFinish;
            const bool enabled = !(item.itemState & ODS_DISABLED);
            const bool hot = (item.itemState & (ODS_SELECTED | ODS_HOTLIGHT)) != 0 ||
                             (SendMessageW(item.hwndItem, BM_GETSTATE, 0, 0) & BST_HOT) != 0;
            buttonBackground(bounds, primary, enabled, hot);
            buttonLabel(bounds, text, primary, enabled);
        } else {
            const bool hint = item.CtlID == idHint;
            label(bounds, text, hint ? p.muted : p.ink, heading ? title : regular);
        }
        if (SUCCEEDED(canvas->EndDraw())) return true;
        brush.Reset();
        canvas.Reset();
        return false;
    }
};

struct Installer {
    HWND window = nullptr;
    HWND heading = nullptr;
    HWND welcome = nullptr;
    HWND locationLabel = nullptr;
    HWND location = nullptr;
    HWND browse = nullptr;
    HWND hint = nullptr;
    HWND progress = nullptr;
    HWND status = nullptr;
    HWND launch = nullptr;
    HWND removeData = nullptr;
    HWND phpMyAdmin = nullptr;
    HWND addToPath = nullptr;
    HWND desktopShortcut = nullptr;
    HWND back = nullptr;
    HWND next = nullptr;
    HWND install = nullptr;
    HWND finish = nullptr;
    HWND cancel = nullptr;
    std::optional<WizardGraphics> graphics;
    HFONT contentFont = nullptr;
    HBITMAP banner = nullptr;
    std::filesystem::path source;
    std::filesystem::path target;
    Page page = Page::Welcome;
    std::thread worker;
    std::mutex resultMutex;
    std::wstring workerError;
    bool removeUserData = false;
    bool installPhpMyAdmin = false;
    bool addYeetToPath = true;
    bool createDesktopShortcut = true;
    bool phpMyAdminAvailable = false;
};

std::wstring errorText(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD size = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring result = size && buffer ? std::wstring(buffer, size) : L"Windows error " + std::to_wstring(code);
    if (buffer) LocalFree(buffer);
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n' || result.back() == L' '))
        result.pop_back();
    return result;
}

[[noreturn]] void fail(const std::wstring& message) {
    throw message;
}

std::wstring normalizedPathEntry(std::wstring value) {
    while (value.size() > 3 && (value.back() == L'\\' || value.back() == L'/')) value.pop_back();
    return value;
}

bool samePathEntry(std::wstring_view left, std::wstring_view right) {
    const auto normalizedLeft = normalizedPathEntry(std::wstring(left));
    const auto normalizedRight = normalizedPathEntry(std::wstring(right));
    return CompareStringOrdinal(normalizedLeft.c_str(), -1, normalizedRight.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::wstring escapePowerShell(std::wstring_view value) {
    std::wstring result;
    result.reserve(value.size());
    for (const wchar_t character : value) {
        result.push_back(character);
        if (character == L'\'') result.push_back(L'\'');
    }
    return result;
}

std::wstring encodePowerShell(std::wstring_view command) {
    DWORD size = 0;
    if (!CryptBinaryToStringW(reinterpret_cast<const BYTE*>(command.data()),
        static_cast<DWORD>(command.size() * sizeof(wchar_t)), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
        nullptr, &size)) fail(L"Could not prepare the embedded Yeet package.");
    std::wstring encoded(size, L'\0');
    if (!CryptBinaryToStringW(reinterpret_cast<const BYTE*>(command.data()),
        static_cast<DWORD>(command.size() * sizeof(wchar_t)), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
        encoded.data(), &size)) fail(L"Could not prepare the embedded Yeet package.");
    if (!encoded.empty() && encoded.back() == L'\0') encoded.pop_back();
    return encoded;
}

std::filesystem::path extractEmbeddedPackage() {
#ifdef YEET_EMBEDDED_PAYLOAD
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_SETUP_PAYLOAD), RT_RCDATA);
    if (!resource) fail(L"The offline Yeet package is missing from this installer.");
    const DWORD size = SizeofResource(module, resource);
    HGLOBAL loaded = LoadResource(module, resource);
    const auto* bytes = loaded ? static_cast<const BYTE*>(LockResource(loaded)) : nullptr;
    if (!bytes || !size) fail(L"The offline Yeet package could not be read.");

    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) fail(L"Could not locate the Windows temporary folder.");
    wchar_t unique[MAX_PATH]{};
    if (!GetTempFileNameW(temp, L"Yeet", 0, unique)) fail(L"Could not prepare the offline package folder.");
    DeleteFileW(unique);
    if (!CreateDirectoryW(unique, nullptr)) fail(L"Could not create the offline package folder.");
    const std::filesystem::path folder(unique);
    const auto archive = folder / L"YeetPayload.zip";
    HANDLE file = CreateFileW(archive.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        std::filesystem::remove_all(folder);
        fail(L"Could not write the embedded Yeet package.");
    }
    DWORD written = 0;
    const BOOL writeOk = WriteFile(file, bytes, size, &written, nullptr);
    CloseHandle(file);
    if (!writeOk || written != size) {
        std::filesystem::remove_all(folder);
        fail(L"Could not write the embedded Yeet package.");
    }

    wchar_t system[MAX_PATH]{};
    if (!GetSystemDirectoryW(system, MAX_PATH)) {
        std::filesystem::remove_all(folder);
        fail(L"Could not locate Windows PowerShell.");
    }
    const auto powershell = std::filesystem::path(system) /
        L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
    const auto command = L"$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.IO.Compression.FileSystem; "
        L"[System.IO.Compression.ZipFile]::ExtractToDirectory('" + escapePowerShell(archive.native()) +
        L"','" + escapePowerShell(folder.native()) + L"')";
    const auto encoded = encodePowerShell(command);
    std::wstring commandLine = L"\"" + powershell.native() + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + encoded;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(powershell.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        const DWORD error = GetLastError();
        std::filesystem::remove_all(folder);
        fail(L"Could not start Windows PowerShell (error " + std::to_wstring(error) + L").");
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    std::filesystem::remove(archive);
    if (exitCode != 0) {
        std::filesystem::remove_all(folder);
        fail(L"Windows could not unpack the offline Yeet package.");
    }
    return folder;
#else
    return {};
#endif
}

void setUserPathEntry(const std::filesystem::path& folder, bool add) {
    constexpr wchar_t keyPath[] = L"Environment";
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, keyPath, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
        nullptr, &key, nullptr) != ERROR_SUCCESS)
        fail(L"Could not open your user environment settings.");

    DWORD type = REG_EXPAND_SZ;
    DWORD bytes = 0;
    LONG result = RegQueryValueExW(key, L"Path", nullptr, &type, nullptr, &bytes);
    std::wstring current;
    if (result == ERROR_SUCCESS && bytes > 0) {
        if (type != REG_SZ && type != REG_EXPAND_SZ) {
            RegCloseKey(key);
            fail(L"Your user PATH value has an unsupported registry type.");
        }
        current.resize(bytes / sizeof(wchar_t));
        result = RegQueryValueExW(key, L"Path", nullptr, &type,
            reinterpret_cast<BYTE*>(current.data()), &bytes);
        if (result != ERROR_SUCCESS) {
            RegCloseKey(key);
            fail(L"Could not read your user PATH value.");
        }
        while (!current.empty() && current.back() == L'\0') current.pop_back();
    } else if (result != ERROR_FILE_NOT_FOUND && result != ERROR_SUCCESS) {
        RegCloseKey(key);
        fail(L"Could not read your user PATH value.");
    }

    const std::wstring entry = folder.lexically_normal().wstring();
    std::vector<std::wstring> entries;
    bool found = false;
    size_t start = 0;
    while (!current.empty() && start <= current.size()) {
        const size_t end = current.find(L';', start);
        std::wstring value = current.substr(start, end == std::wstring::npos ? end : end - start);
        const bool isEntry = !value.empty() && samePathEntry(value, entry);
        if (isEntry) {
            found = true;
            if (add) entries.push_back(std::move(value));
        } else {
            entries.push_back(std::move(value));
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    if (add && !found) entries.push_back(entry);
    if ((add && found) || (!add && !found)) {
        RegCloseKey(key);
        return;
    }

    std::wstring updated;
    bool first = true;
    for (const auto& value : entries) {
        if (!first) updated.push_back(L';');
        first = false;
        updated += value;
    }
    const DWORD outputBytes = static_cast<DWORD>((updated.size() + 1) * sizeof(wchar_t));
    result = entries.empty() ? RegDeleteValueW(key, L"Path") :
        RegSetValueExW(key, L"Path", 0, type, reinterpret_cast<const BYTE*>(updated.c_str()), outputBytes);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) fail(L"Could not update your user PATH value.");

    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Environment"),
        SMTO_ABORTIFHUNG, 5000, &ignored);
}

void setDesktopShortcut(const std::filesystem::path& folder, bool create) {
    PWSTR desktopText = nullptr;
    const HRESULT desktopResult = SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_CREATE, nullptr, &desktopText);
    if (FAILED(desktopResult) || !desktopText) fail(L"Could not locate your Desktop folder.");
    const auto shortcutPath = std::filesystem::path(desktopText) / L"Yeet.lnk";
    CoTaskMemFree(desktopText);

    if (!create) {
        std::error_code error;
        std::filesystem::remove(shortcutPath, error);
        if (error) fail(L"Could not remove the Yeet Desktop shortcut.");
        return;
    }

    const HRESULT initializeResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initializeResult)) fail(L"Could not prepare Windows to create the Yeet Desktop shortcut.");
    IShellLinkW* link = nullptr;
    HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&link));
    if (FAILED(result) || !link) {
        CoUninitialize();
        fail(L"Could not create the Yeet Desktop shortcut.");
    }
    const auto executable = folder / L"yeet.exe";
    result = link->SetPath(executable.c_str());
    if (SUCCEEDED(result)) result = link->SetWorkingDirectory(folder.c_str());
    if (SUCCEEDED(result)) result = link->SetIconLocation(executable.c_str(), 0);
    IPersistFile* file = nullptr;
    if (SUCCEEDED(result)) result = link->QueryInterface(IID_PPV_ARGS(&file));
    if (SUCCEEDED(result)) result = file->Save(shortcutPath.c_str(), TRUE);
    if (file) file->Release();
    link->Release();
    CoUninitialize();
    if (FAILED(result)) fail(L"Could not save the Yeet Desktop shortcut.");
}

void registerUninstallEntry(const std::filesystem::path& target) {
    constexpr wchar_t keyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Yeet";
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, keyPath, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        fail(L"Yeet installed, but Windows could not create its Installed apps entry.");
    const auto stringValue = [&](const wchar_t* name, const std::wstring& value) {
        const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
        if (RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes) != ERROR_SUCCESS) {
            RegCloseKey(key);
            fail(L"Yeet installed, but Windows could not write its Installed apps entry.");
        }
    };
    stringValue(L"DisplayName", L"Yeet");
    stringValue(L"DisplayVersion", YEET_VERSION);
    stringValue(L"Publisher", L"Yeet");
    stringValue(L"InstallLocation", target.wstring());
    stringValue(L"DisplayIcon", (target / L"yeet.exe").wstring());
    stringValue(L"UninstallString", L"\"" + (target / L"yeet-uninstall.exe").wstring() + L"\"");
    const DWORD yes = 1;
    if (RegSetValueExW(key, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&yes), sizeof(yes)) != ERROR_SUCCESS ||
        RegSetValueExW(key, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&yes), sizeof(yes)) != ERROR_SUCCESS) {
        RegCloseKey(key);
        fail(L"Yeet installed, but Windows could not finish its Installed apps entry.");
    }
    RegCloseKey(key);
}

void copyFile(const std::filesystem::path& source, const std::filesystem::path& destination, bool overwrite) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(source, error))
        fail(L"Installer package is missing a required file: " + source.wstring());
    if (!overwrite && std::filesystem::exists(destination, error)) return;
    std::filesystem::create_directories(destination.parent_path(), error);
    if (error) fail(L"Could not create an installation folder.");
    if (!CopyFileW(source.c_str(), destination.c_str(), overwrite ? FALSE : TRUE)) {
        const DWORD code = GetLastError();
        fail(L"Could not install " + destination.wstring() + L". " + errorText(code));
    }
}

void copyDirectory(const std::filesystem::path& source, const std::filesystem::path& destination, bool overwrite) {
    std::error_code error;
    if (!std::filesystem::is_directory(source, error)) return;
    std::filesystem::create_directories(destination, error);
    if (error) fail(L"Could not create an installation folder.");
    std::filesystem::recursive_directory_iterator current(source, std::filesystem::directory_options::skip_permission_denied, error);
    const std::filesystem::recursive_directory_iterator end;
    while (!error && current != end) {
        const auto status = current->symlink_status(error);
        if (error) break;
        if (std::filesystem::is_symlink(status)) {
            current.disable_recursion_pending();
        } else {
            const auto relative = std::filesystem::relative(current->path(), source, error);
            if (error) break;
            const auto output = destination / relative;
            if (std::filesystem::is_directory(status)) {
                std::filesystem::create_directories(output, error);
            } else if (std::filesystem::is_regular_file(status)) {
                std::filesystem::create_directories(output.parent_path(), error);
                if (!error && (overwrite || !std::filesystem::exists(output, error)))
                    copyFile(current->path(), output, overwrite);
            }
        }
        if (!error) current.increment(error);
    }
    if (error) fail(L"Could not copy Yeet's runtime files.");
}

std::filesystem::path findPhpMyAdminPackage(const std::filesystem::path& package) {
    const std::array candidates{
        package / L"optional" / L"phpmyadmin" / L"5.2.3",
        package / L"bin" / L"phpmyadmin" / L"5.2.3"
    };
    std::error_code error;
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate / L"index.php", error)) return candidate;
        error.clear();
    }
    return {};
}

void configurePhpMyAdminPhp(const std::filesystem::path& root) {
    const auto phpRoot = root / L"bin" / L"php";
    std::error_code error;
    if (!std::filesystem::is_directory(phpRoot, error)) fail(L"A PHP runtime is required for phpMyAdmin.");
    bool runtimeFound = false;
    for (const auto& entry : std::filesystem::directory_iterator(phpRoot, error)) {
        if (error) break;
        if (!entry.is_directory(error) || !std::filesystem::is_regular_file(entry.path() / L"php-cgi.exe", error)) continue;
        runtimeFound = true;
        const auto ini = entry.path() / L"php.ini";
        if (!std::filesystem::exists(ini, error)) {
            const auto production = entry.path() / L"php.ini-production";
            if (std::filesystem::is_regular_file(production, error)) copyFile(production, ini, false);
            else {
                std::ofstream initial(ini, std::ios::binary);
                if (!initial) fail(L"Could not create the PHP configuration required by phpMyAdmin.");
            }
        }
        std::ifstream current(ini, std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(current)), std::istreambuf_iterator<char>());
        if (!current.good() && !current.eof()) fail(L"Could not read PHP configuration for phpMyAdmin.");
        std::ofstream output(ini, std::ios::binary | std::ios::app);
        if (!output) fail(L"Could not update the PHP configuration required by phpMyAdmin.");
        if (contents.find("extension_dir = \"ext\"") == std::string::npos)
            output << "\n; Yeet phpMyAdmin extensions\nextension_dir = \"ext\"\n";
        for (const char* extension : {"mysqli", "openssl", "mbstring", "zip"}) {
            const std::string module = std::string("php_") + extension + ".dll";
            if (!std::filesystem::is_regular_file(entry.path() / L"ext" / std::filesystem::path(module), error)) continue;
            const std::string active = std::string("extension=") + extension;
            bool enabled = false;
            size_t start = 0;
            while (start < contents.size()) {
                const size_t end = contents.find_first_of("\r\n", start);
                std::string line = contents.substr(start, end == std::string::npos ? end : end - start);
                const auto first = line.find_first_not_of(" \t");
                if (first != std::string::npos && line[first] != ';') {
                    line.erase(0, first);
                    std::transform(line.begin(), line.end(), line.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                    if (line == active || line == active + ".dll") enabled = true;
                }
                if (end == std::string::npos) break;
                start = end + 1;
            }
            if (!enabled) output << active << "\n";
        }
        if (!output) fail(L"Could not update PHP extensions for phpMyAdmin.");
    }
    if (!runtimeFound) fail(L"A PHP runtime is required for phpMyAdmin.");
}

void configurePhpMyAdmin(const std::filesystem::path& root) {
    const auto path = root / L"www" / L"phpmyadmin" / L"config.inc.php";
    if (std::filesystem::exists(path)) return;
    GUID id{};
    if (CoCreateGuid(&id) != S_OK) fail(L"Could not create a phpMyAdmin configuration key.");
    wchar_t guid[39]{};
    if (StringFromGUID2(id, guid, static_cast<int>(std::size(guid))) == 0)
        fail(L"Could not create a phpMyAdmin configuration key.");
    std::wstring secret;
    for (const wchar_t ch : std::wstring_view(guid))
        if (ch != L'{' && ch != L'}' && ch != L'-' && ch != L'\0') secret.push_back(ch);
    const UINT port = GetPrivateProfileIntW(L"ports", L"mysql", 3306, (root / L"yeet.ini").c_str());
    std::ofstream config(path, std::ios::binary | std::ios::trunc);
    if (!config) fail(L"Could not configure phpMyAdmin.");
    config << "<?php\n// Yeet managed local phpMyAdmin login.\n$cfg['blowfish_secret'] = '";
    for (const wchar_t ch : secret) config.put(static_cast<char>(ch));
    config << "';\n$i = 0;\n$i++;\n$cfg['Servers'][$i]['auth_type'] = 'config';\n"
           << "$cfg['Servers'][$i]['user'] = 'root';\n$cfg['Servers'][$i]['password'] = '';\n"
           << "$cfg['Servers'][$i]['host'] = '127.0.0.1';\n$cfg['Servers'][$i]['port'] = " << port << ";\n"
           << "$cfg['Servers'][$i]['AllowNoPassword'] = true;\n";
    if (!config) fail(L"Could not write phpMyAdmin configuration.");
}

std::string utf8Path(const std::filesystem::path& path) {
    const auto wide = path.generic_wstring();
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
        static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) fail(L"Could not encode a path for Nginx.");
    std::string value(static_cast<size_t>(size), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
        static_cast<int>(wide.size()), value.data(), size, nullptr, nullptr))
        fail(L"Could not encode a path for Nginx.");
    return value;
}

void replaceAll(std::string& text, std::string_view token, std::string_view replacement) {
    size_t position = 0;
    while ((position = text.find(token, position)) != std::string::npos) {
        text.replace(position, token.size(), replacement);
        position += replacement.size();
    }
}

void enablePhpMyAdminAutoLogin(const std::filesystem::path& root) {
    const auto configPath = root / L"www" / L"phpmyadmin" / L"config.inc.php";
    std::error_code error;
    if (!std::filesystem::is_regular_file(configPath, error)) {
        if (error) fail(L"Could not inspect phpMyAdmin's configuration.");
        return;
    }
    std::ifstream input(configPath, std::ios::binary);
    std::string source((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (!input.good() && !input.eof()) fail(L"Could not read phpMyAdmin's configuration.");
    // Release the existing file handle before atomically replacing configPath.
    // MSVC's ifstream sharing mode can otherwise make MoveFileEx fail with
    // ERROR_ACCESS_DENIED even though the installer owns the destination.
    input.close();

    constexpr std::string_view marker = "// Yeet managed local phpMyAdmin login.";
    constexpr std::string_view oldAllowNoPassword = "$cfg['Servers'][$i]['AllowNoPassword'] = false;";
    const bool managed = source.find(marker) != std::string::npos ||
        (source.find("$cfg['blowfish_secret']") != std::string::npos &&
         source.find("$cfg['Servers'][$i]['host'] = '127.0.0.1';") != std::string::npos &&
         source.find(oldAllowNoPassword) != std::string::npos);
    if (!managed) return;

    replaceAll(source, "$cfg['Servers'][$i]['auth_type'] = 'cookie';",
        "$cfg['Servers'][$i]['auth_type'] = 'config';");
    replaceAll(source, oldAllowNoPassword,
        "$cfg['Servers'][$i]['AllowNoPassword'] = true;");
    const std::string authLine = "$cfg['Servers'][$i]['auth_type'] = 'config';";
    const auto authPosition = source.find(authLine);
    if (authPosition == std::string::npos) return;
    const auto afterAuth = authPosition + authLine.size();
    if (source.find("$cfg['Servers'][$i]['user'] = ") == std::string::npos)
        source.insert(afterAuth, "\n$cfg['Servers'][$i]['user'] = 'root';");
    if (source.find("$cfg['Servers'][$i]['password'] = ") == std::string::npos) {
        const auto passwordPosition = source.find(authLine) + authLine.size();
        source.insert(passwordPosition, "\n$cfg['Servers'][$i]['password'] = '';" );
    }
    if (source.find("$cfg['Servers'][$i]['AllowNoPassword'] = true;") == std::string::npos)
        source += "\n$cfg['Servers'][$i]['AllowNoPassword'] = true;\n";
    if (source.find(marker) == std::string::npos) {
        const auto opening = source.find("<?php");
        if (opening == std::string::npos)
            source.insert(0, "<?php\n" + std::string(marker) + "\n");
        else {
            const auto lineEnd = source.find('\n', opening);
            source.insert(lineEnd == std::string::npos ? source.size() : lineEnd + 1,
                std::string(marker) + "\n");
        }
    }

    auto temporary = configPath;
    temporary += L".yeet.tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) fail(L"Could not write phpMyAdmin's no-password local login configuration.");
    output.write(source.data(), static_cast<std::streamsize>(source.size()));
    output.close();
    if (!output) {
        std::filesystem::remove(temporary, error);
        fail(L"Could not write phpMyAdmin's no-password local login configuration.");
    }
    if (!MoveFileExW(temporary.c_str(), configPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::filesystem::remove(temporary, error);
        fail(L"Could not apply phpMyAdmin's local login configuration (Win32 error " +
            std::to_wstring(code) + L").");
    }
}

void patchPhpMyAdminPhpCompatibility(const std::filesystem::path& root) {
    const auto uriPath = root / L"www" / L"phpmyadmin" / L"vendor" / L"slim" / L"psr7" / L"src" / L"Uri.php";
    std::error_code error;
    if (!std::filesystem::is_regular_file(uriPath, error)) {
        if (error) fail(L"Could not inspect phpMyAdmin's bundled URI implementation.");
        return;
    }
    std::ifstream input(uriPath, std::ios::binary);
    std::string source((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (!input.good() && !input.eof()) fail(L"Could not read phpMyAdmin's bundled URI implementation.");
    const auto original = source;
    replaceAll(source, "is_integer($port)", "is_int($port)");
    if (source == original) return;

    auto temporary = uriPath;
    temporary += L".yeet.tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) fail(L"Could not write phpMyAdmin's PHP 8.6 compatibility fix.");
    output.write(source.data(), static_cast<std::streamsize>(source.size()));
    output.close();
    if (!output) {
        std::filesystem::remove(temporary, error);
        fail(L"Could not write phpMyAdmin's PHP 8.6 compatibility fix.");
    }
    if (!MoveFileExW(temporary.c_str(), uriPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::filesystem::remove(temporary, error);
        fail(L"Could not apply phpMyAdmin's PHP 8.6 compatibility fix (Win32 error " +
            std::to_wstring(code) + L").");
    }
}

void configureNginxRuntime(const std::filesystem::path& root, const std::filesystem::path& runtime,
                           const std::string& templateText, bool force) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(runtime / L"nginx.exe", error)) return;
    const auto configPath = runtime / L"conf" / L"nginx.conf";
    if (!force && std::filesystem::is_regular_file(configPath, error)) {
        std::ifstream current(configPath, std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(current)), std::istreambuf_iterator<char>());
        if (!current.good() && !current.eof()) fail(L"Could not inspect the installed Nginx configuration.");
        const bool managed = contents.find("# Yeet-managed configuration") != std::string::npos ||
            (contents.find("logs/yeet-nginx-error.log") != std::string::npos &&
             contents.find("generated/sites/*.conf") != std::string::npos);
        if (!managed) return;
    }

    std::string config = templateText;
    if (config.find("include mime.types;") == std::string::npos)
        replaceAll(config, "http {", "http {\n    include mime.types;\n    default_type application/octet-stream;");
    replaceAll(config, "@YEET_WEB_ROOT@", utf8Path(root / L"www"));
    replaceAll(config, "@YEET_CONFIG_ROOT@", utf8Path(root / L"config"));
    replaceAll(config, "@YEET_HTTP_PORT@", std::to_string(GetPrivateProfileIntW(
        L"ports", L"http", 8080, (root / L"yeet.ini").c_str())));
    replaceAll(config, "@YEET_FASTCGI_PORT@", std::to_string(GetPrivateProfileIntW(
        L"ports", L"fastcgi", 9000, (root / L"yeet.ini").c_str())));
    std::filesystem::create_directories(configPath.parent_path(), error);
    if (error) fail(L"Could not create the Nginx configuration folder.");
    std::ofstream output(configPath, std::ios::binary | std::ios::trunc);
    if (!output) fail(L"Could not write Nginx's Yeet configuration.");
    output.write(config.data(), static_cast<std::streamsize>(config.size()));
    if (!output) fail(L"Could not write Nginx's Yeet configuration.");
}

void configureNginx(const std::filesystem::path& root, bool force) {
    const auto templatePath = root / L"resources" / L"nginx.conf.example";
    std::ifstream input(templatePath, std::ios::binary);
    std::string templateText((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (!input.good() && !input.eof()) fail(L"Could not read Yeet's Nginx configuration template.");
    if (templateText.empty()) fail(L"Yeet's Nginx configuration template is empty.");
    const auto nginxRoot = root / L"bin" / L"nginx";
    configureNginxRuntime(root, nginxRoot, templateText, force);
    std::error_code error;
    if (!std::filesystem::is_directory(nginxRoot, error)) return;
    for (const auto& entry : std::filesystem::directory_iterator(nginxRoot, error)) {
        if (error) break;
        if (entry.is_directory(error)) configureNginxRuntime(root, entry.path(), templateText, force);
    }
    if (error) fail(L"Could not inspect installed Nginx runtimes.");
}

bool isWithin(const std::filesystem::path& child, const std::filesystem::path& parent) {
    auto childText = child.native();
    auto parentText = parent.native();
    if (!parentText.empty() && parentText.back() != L'\\') parentText.push_back(L'\\');
    if (childText.size() < parentText.size()) return false;
    return CompareStringOrdinal(childText.data(), static_cast<int>(parentText.size()),
        parentText.data(), static_cast<int>(parentText.size()), TRUE) == CSTR_EQUAL;
}

void installPackage(const std::filesystem::path& source, const std::filesystem::path& requestedTarget, bool installPhpMyAdmin, bool addYeetToPath, bool createDesktopShortcut) {
    std::error_code error;
    auto destination = std::filesystem::absolute(requestedTarget, error).lexically_normal();
    if (error || destination.empty() || !destination.has_parent_path())
        fail(L"Choose a valid installation folder.");
    auto package = std::filesystem::weakly_canonical(source, error);
    if (error) fail(L"Could not locate the installer package.");
    auto target = std::filesystem::weakly_canonical(destination, error);
    if (error) target = destination;
    if (target == package || isWithin(target, package) || isWithin(package, target))
        fail(L"Choose a folder outside the installer package folder.");

    const bool exists = std::filesystem::exists(destination, error);
    if (error) fail(L"Could not inspect the installation folder.");
    bool existingYeet = false;
    if (exists) {
        if (!std::filesystem::is_directory(destination, error))
            fail(L"The selected installation path is a file.");
        const auto existingExe = destination / L"yeet.exe";
        existingYeet = std::filesystem::is_regular_file(existingExe, error);
        if (error) fail(L"Could not inspect the existing Yeet installation.");
        if (!existingYeet) {
            std::filesystem::directory_iterator current(destination, error);
            if (error || current != std::filesystem::directory_iterator{})
                fail(L"Choose an empty folder or an existing Yeet installation.");
        }
    }

    std::filesystem::create_directories(destination, error);
    if (error) fail(L"Could not create the installation folder.");
    copyFile(package / L"yeet.exe", destination / L"yeet.exe", true);
    copyFile(package / L"yeet-hosts-helper.exe", destination / L"yeet-hosts-helper.exe", true);
    copyFile(package / L"yeet-uninstall.exe", destination / L"yeet-uninstall.exe", true);
    copyFile(package / L"yeet.ini", destination / L"yeet.ini", false);
    copyDirectory(package / L"bin", destination / L"bin", false);
    if (installPhpMyAdmin) {
        const auto phpMyAdmin = findPhpMyAdminPackage(package);
        if (phpMyAdmin.empty())
            fail(L"phpMyAdmin is missing from this installer package.");
        copyDirectory(phpMyAdmin, destination / L"www" / L"phpmyadmin", false);
        configurePhpMyAdminPhp(destination);
        configurePhpMyAdmin(destination);
    }
    enablePhpMyAdminAutoLogin(destination);
    patchPhpMyAdminPhpCompatibility(destination);
    copyDirectory(package / L"config" / L"templates", destination / L"config" / L"templates", true);
    copyFile(package / L"resources" / L"nginx.conf.example", destination / L"resources" / L"nginx.conf.example", true);
    copyFile(package / L"resources" / L"php.ini.example", destination / L"resources" / L"php.ini.example", true);
    for (const auto& folder : {L"bin", L"www", L"data", L"logs", L"config/generated/sites"}) {
        std::filesystem::create_directories(destination / folder, error);
        if (error) fail(L"Could not create Yeet's working folders.");
    }
    configureNginx(destination, !existingYeet);
    registerUninstallEntry(destination);
    setUserPathEntry(destination, addYeetToPath);
    setDesktopShortcut(destination, createDesktopShortcut);
}

void removePackage(const std::filesystem::path& root, bool removeUserData) {
    setUserPathEntry(root, false);
    setDesktopShortcut(root, false);
    std::error_code error;
    for (const auto& name : {L"yeet.exe", L"yeet-hosts-helper.exe"}) {
        std::filesystem::remove(root / name, error);
        if (error) fail(L"Could not remove " + (root / name).wstring() + L". Close Yeet and its services, then try again.");
    }
    if (removeUserData) {
        std::filesystem::directory_iterator current(root, std::filesystem::directory_options::skip_permission_denied, error);
        const std::filesystem::directory_iterator end;
        if (error) fail(L"Could not read Yeet's installation folder.");
        while (current != end) {
            if (current->path().filename() != L"yeet-uninstall.exe") {
                std::filesystem::remove_all(current->path(), error);
                if (error) fail(L"Could not remove " + current->path().wstring() + L". Close Yeet and its services, then try again.");
            }
            current.increment(error);
            if (error) fail(L"Could not finish removing Yeet's files.");
        }
    }
    constexpr wchar_t keyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Yeet";
    const LONG registryResult = RegDeleteTreeW(HKEY_CURRENT_USER, keyPath);
    if (registryResult != ERROR_SUCCESS && registryResult != ERROR_FILE_NOT_FOUND && registryResult != ERROR_PATH_NOT_FOUND)
        fail(L"Yeet was removed, but Windows could not remove its Installed apps entry.");
    const auto self = root / L"yeet-uninstall.exe";
    if (!MoveFileExW(self.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT))
        fail(L"Yeet was removed, but Windows will need a restart to finish removing the uninstaller.");
    if (removeUserData) MoveFileExW(root.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

HWND control(HWND parent, const wchar_t* type, const wchar_t* text, DWORD style,
    int id, int x, int y, int width, int height) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        x, y, width, height, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
}

LRESULT CALLBACK wizardButtonProc(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    static_cast<void>(subclassId);
    static_cast<void>(referenceData);
    if (message == WM_KEYDOWN && wParam == VK_RETURN) {
        if (!(lParam & (1L << 30))) SendMessageW(button, BM_CLICK, 0, 0);
        return 0;
    }
    return DefSubclassProc(button, message, wParam, lParam);
}

void updateControlFont(Installer& app, int dpi) {
    using namespace yeet::ui;
    const int height = MulDiv(static_cast<int>(fontSizes[regular] * 10), dpi, 960);
    HFONT font = CreateFontW(-height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, fontFamily);
    if (!font) return;
    for (HWND child : {app.location, app.removeData, app.phpMyAdmin, app.addToPath, app.desktopShortcut, app.launch})
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    if (app.contentFont) DeleteObject(app.contentFont);
    app.contentFont = font;
}

void layoutControls(Installer& app) {
    if (!app.window || !app.heading || !app.cancel) return;
    RECT client{};
    GetClientRect(app.window, &client);
    const int dpi = static_cast<int>(GetDpiForWindow(app.window));
    const auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
    const int left = px(230);
    const int right = static_cast<int>(client.right) - px(30);
    const int width = right - left;
    const int buttonY = static_cast<int>(client.bottom) - px(54);
    MoveWindow(app.heading, left, px(32), width, px(34), TRUE);
    MoveWindow(app.welcome, left, px(86), width, px(156), TRUE);
    MoveWindow(app.locationLabel, left, px(86), width, px(22), TRUE);
    MoveWindow(app.location, left, px(112), width - px(106), px(30), TRUE);
    MoveWindow(app.browse, right - px(96), px(112), px(96), px(30), TRUE);
    MoveWindow(app.hint, left, px(156), width, px(60), TRUE);
    MoveWindow(app.addToPath, left, px(216), width, px(30), TRUE);
    MoveWindow(app.phpMyAdmin, left, px(250), width, px(30), TRUE);
    MoveWindow(app.desktopShortcut, left, px(284), width, px(30), TRUE);
    MoveWindow(app.removeData, left, px(252), width, px(32), TRUE);
    MoveWindow(app.progress, left, px(106), width, px(12), TRUE);
    MoveWindow(app.status, left, px(136), width, px(96), TRUE);
    MoveWindow(app.launch, left, px(244), width, px(30), TRUE);
    MoveWindow(app.back, right - px(282), buttonY, px(84), px(32), TRUE);
    MoveWindow(app.cancel, right - px(84), buttonY, px(84), px(32), TRUE);
    for (HWND button : {app.next, app.install})
        MoveWindow(button, right - px(190), buttonY, px(90), px(32), TRUE);
    MoveWindow(app.finish, right - px(90), buttonY, px(90), px(32), TRUE);
}

void setPage(Installer& app, Page page) {
    app.page = page;
    const bool welcome = page == Page::Welcome;
    const bool location = page == Page::Location;
    const bool installing = page == Page::Installing;
    const bool finished = page == Page::Finished;
    ShowWindow(app.welcome, welcome ? SW_SHOW : SW_HIDE);
    ShowWindow(app.locationLabel, !uninstallMode && location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.location, !uninstallMode && location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.browse, !uninstallMode && location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.hint, !uninstallMode && location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.removeData, uninstallMode && welcome ? SW_SHOW : SW_HIDE);
    ShowWindow(app.phpMyAdmin, !uninstallMode && location && app.phpMyAdminAvailable ? SW_SHOW : SW_HIDE);
    ShowWindow(app.addToPath, !uninstallMode && location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.desktopShortcut, !uninstallMode && location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.progress, installing ? SW_SHOW : SW_HIDE);
    ShowWindow(app.status, installing || finished ? SW_SHOW : SW_HIDE);
    ShowWindow(app.launch, !uninstallMode && finished ? SW_SHOW : SW_HIDE);
    ShowWindow(app.back, !uninstallMode && location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.next, !uninstallMode && welcome ? SW_SHOW : SW_HIDE);
    ShowWindow(app.install, (uninstallMode ? welcome : location) ? SW_SHOW : SW_HIDE);
    ShowWindow(app.finish, finished ? SW_SHOW : SW_HIDE);
    ShowWindow(app.cancel, installing || finished ? SW_HIDE : SW_SHOW);
    if (welcome) {
        SetWindowTextW(app.heading, uninstallMode ? L"Uninstall Yeet" : L"Welcome to Yeet Setup");
        if constexpr (uninstallMode) SetWindowTextW(app.install, L"Uninstall");
        SetFocus(uninstallMode ? app.cancel : app.next);
    } else if (location) {
        SetWindowTextW(app.heading, L"Choose an installation folder");
        SetFocus(app.location);
    } else if (installing) {
        SetWindowTextW(app.heading, uninstallMode ? L"Removing Yeet" : L"Installing Yeet");
        const std::wstring message = (uninstallMode ? L"Removing Yeet from " : L"Copying Yeet and runtime files to ") +
            app.target.wstring() + L"…";
        SetWindowTextW(app.status, message.c_str());
        SendMessageW(app.progress, PBM_SETMARQUEE, TRUE, 45);
        SetFocus(app.progress);
    } else {
        SetWindowTextW(app.heading, uninstallMode ? L"Yeet was removed" : L"Yeet is ready");
        if constexpr (uninstallMode) {
            SetWindowTextW(app.status, app.removeUserData
                ? L"Yeet and its local files were removed. Windows will finish cleanup after restart."
                : L"Yeet was removed. Your local projects, runtimes and database files were kept.");
        } else {
            std::wstring message = L"Installed to: " + app.target.wstring();
            if (app.addYeetToPath) message += L"\r\nOpen a new CMD or PowerShell window to run yeet.";
            if (app.createDesktopShortcut) message += L"\r\nYeet shortcut added to your Desktop.";
            SetWindowTextW(app.status, message.c_str());
        }
        SetFocus(app.finish);
    }
    InvalidateRect(app.heading, nullptr, FALSE);
    InvalidateRect(app.status, nullptr, FALSE);
}

std::wstring controlText(HWND edit) {
    const int length = GetWindowTextLengthW(edit);
    std::wstring value(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(edit, value.data(), length + 1);
    value.resize(static_cast<size_t>(length));
    return value;
}

void browseForFolder(Installer& app) {
    BROWSEINFOW info{};
    info.hwndOwner = app.window;
    info.lpszTitle = L"Choose a folder for Yeet and its local runtime files.";
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
    if (!item) return;
    wchar_t path[32768]{};
    if (SHGetPathFromIDListW(item, path)) SetWindowTextW(app.location, path);
    CoTaskMemFree(item);
}

void startInstall(Installer& app) {
    if (app.worker.joinable()) return;
    const std::wstring folder = uninstallMode ? app.source.wstring() : controlText(GetDlgItem(app.window, idLocation));
    if (folder.empty()) {
        MessageBoxW(app.window, L"Choose an installation folder to continue.", L"Yeet Setup", MB_OK | MB_ICONINFORMATION);
        return;
    }
    app.target = std::filesystem::path(folder);
    app.installPhpMyAdmin = !uninstallMode && SendMessageW(app.phpMyAdmin, BM_GETCHECK, 0, 0) == BST_CHECKED;
    app.removeUserData = uninstallMode && SendMessageW(app.removeData, BM_GETCHECK, 0, 0) == BST_CHECKED;
    app.addYeetToPath = SendMessageW(app.addToPath, BM_GETCHECK, 0, 0) == BST_CHECKED;
    app.createDesktopShortcut = SendMessageW(app.desktopShortcut, BM_GETCHECK, 0, 0) == BST_CHECKED;
    {
        std::lock_guard lock(app.resultMutex);
        app.workerError.clear();
    }
    setPage(app, Page::Installing);
    EnableWindow(app.install, FALSE);
    RedrawWindow(app.window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!PostMessageW(app.window, installBegin, 0, 0)) {
        EnableWindow(app.install, TRUE);
        setPage(app, uninstallMode ? Page::Welcome : Page::Location);
        MessageBoxW(app.window, L"Could not start the installation task.", L"Yeet Setup", MB_OK | MB_ICONERROR);
    }
}

void beginInstall(Installer& app) {
    if (app.page != Page::Installing || app.worker.joinable()) return;
    const auto target = app.target;
    const bool removeUserData = app.removeUserData;
    const bool installPhpMyAdmin = app.installPhpMyAdmin;
    const bool addYeetToPath = app.addYeetToPath;
    const bool createDesktopShortcut = app.createDesktopShortcut;
    try {
        app.worker = std::thread([&app, target, removeUserData, installPhpMyAdmin, addYeetToPath, createDesktopShortcut] {
            std::wstring message;
            std::filesystem::path temporaryPackage;
            try {
                if constexpr (uninstallMode) removePackage(target, removeUserData);
                else {
                    temporaryPackage = extractEmbeddedPackage();
                    const auto& package = temporaryPackage.empty() ? app.source : temporaryPackage;
                    installPackage(package, target, installPhpMyAdmin, addYeetToPath, createDesktopShortcut);
                }
            } catch (const std::wstring& exception) {
                message = exception;
            } catch (...) {
                message = L"An unexpected error occurred during the Yeet operation.";
            }
            if (!temporaryPackage.empty()) {
                std::error_code error;
                std::filesystem::remove_all(temporaryPackage, error);
            }
            {
                std::lock_guard lock(app.resultMutex);
                app.workerError = std::move(message);
            }
            PostMessageW(app.window, installFinished, 0, 0);
        });
    } catch (...) {
        EnableWindow(app.install, TRUE);
        setPage(app, uninstallMode ? Page::Welcome : Page::Location);
        MessageBoxW(app.window, L"Could not start the Yeet operation.", L"Yeet Setup", MB_OK | MB_ICONERROR);
    }
}

LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<Installer*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        app = static_cast<Installer*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CREATE: {
        const int dpi = static_cast<int>(GetDpiForWindow(window));
        try {
            app->graphics.emplace();
        } catch (const std::exception&) {
            // Native drawing remains available if DirectWrite cannot initialize.
        }
        app->banner = LoadBitmapW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDB_SETUP_BANNER));
        app->heading = control(window, L"STATIC", L"Welcome to Yeet Setup", SS_OWNERDRAW, 0, 278, 46, 500, 46);
        const wchar_t* welcomeText = uninstallMode
            ? L"This removes Yeet from this computer. Close Yeet and stop its services before continuing.\r\n\r\n"
              L"Your project, database, runtime and settings files are kept unless you choose to remove them below."
            : L"Yeet keeps your web server, PHP, database, projects and settings in one local workspace.\r\n\r\n"
              L"Choose where to install it. You can add runtimes and services after setup.";
        app->welcome = control(window, L"STATIC", welcomeText, SS_OWNERDRAW, 0, 278, 144, 500, 176);
        app->locationLabel = control(window, L"STATIC", L"Installation folder", SS_OWNERDRAW, idLocationLabel, 32, 96, 540, 23);
        app->location = control(window, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, idLocation, 32, 124, 425, 29);
        app->browse = control(window, L"BUTTON", L"Browse…", BS_OWNERDRAW | WS_TABSTOP, idBrowse, 466, 123, 106, 31);
        app->hint = control(window, L"STATIC",
            L"Choose an empty folder, or an existing Yeet folder. Existing settings and project data are kept.",
            SS_OWNERDRAW, idHint, 32, 165, 540, 42);
        app->phpMyAdmin = control(window, L"BUTTON", L"Install phpMyAdmin (optional)",
            BS_AUTOCHECKBOX | WS_TABSTOP, idPhpMyAdmin, 32, 250, 540, 30);
        SendMessageW(app->phpMyAdmin, BM_SETCHECK, BST_UNCHECKED, 0);
        app->addToPath = control(window, L"BUTTON", L"Add Yeet to PATH (recommended)",
            BS_AUTOCHECKBOX | WS_TABSTOP, idAddToPath, 32, 216, 540, 30);
        SendMessageW(app->addToPath, BM_SETCHECK, BST_CHECKED, 0);
        app->desktopShortcut = control(window, L"BUTTON", L"Create a Desktop shortcut",
            BS_AUTOCHECKBOX | WS_TABSTOP, idDesktopShortcut, 32, 284, 540, 30);
        SendMessageW(app->desktopShortcut, BM_SETCHECK, BST_CHECKED, 0);
        app->removeData = control(window, L"BUTTON",
            L"Also delete projects, databases, runtimes, settings and logs", BS_AUTOCHECKBOX | WS_TABSTOP,
            idRemoveData, 32, 286, 540, 30);
        SendMessageW(app->removeData, BM_SETCHECK, BST_UNCHECKED, 0);
        app->progress = control(window, PROGRESS_CLASSW, L"", PBS_MARQUEE, idProgress, 32, 122, 540, 20);
        app->status = control(window, L"STATIC", L"", SS_OWNERDRAW, idStatus, 32, 157, 540, 45);
        app->launch = control(window, L"BUTTON", L"Launch Yeet when setup closes", BS_AUTOCHECKBOX | WS_TABSTOP,
            idLaunch, 32, 122, 540, 28);
        SendMessageW(app->launch, BM_SETCHECK, BST_CHECKED, 0);
        app->back = control(window, L"BUTTON", L"Back", BS_OWNERDRAW | WS_TABSTOP, idBack, 280, 328, 82, 30);
        app->next = control(window, L"BUTTON", L"Next", BS_OWNERDRAW | WS_TABSTOP, idNext, 370, 328, 92, 30);
        app->install = control(window, L"BUTTON", uninstallMode ? L"Uninstall" : L"Install",
            BS_OWNERDRAW | WS_TABSTOP, idInstall, 370, 328, 92, 30);
        app->finish = control(window, L"BUTTON", L"Finish", BS_OWNERDRAW | WS_TABSTOP, idFinish, 370, 328, 92, 30);
        app->cancel = control(window, L"BUTTON", L"Cancel", BS_OWNERDRAW | WS_TABSTOP, idCancel, 480, 328, 92, 30);
        for (HWND button : {app->browse, app->back, app->next, app->install, app->finish, app->cancel}) {
            SetWindowSubclass(button, wizardButtonProc, 1, 0);
        }
        app->phpMyAdminAvailable = !findPhpMyAdminPackage(app->source).empty();
#ifdef YEET_EMBEDDED_PAYLOAD
        app->phpMyAdminAvailable = true;
#endif
        if (app->phpMyAdminAvailable)
            SetWindowTextW(app->hint, L"phpMyAdmin will be available at /phpmyadmin. You can choose this optional component.");
        else
            EnableWindow(app->phpMyAdmin, FALSE);
        updateControlFont(*app, dpi);
        wchar_t windowsDirectory[MAX_PATH]{};
        const UINT windowsLength = GetWindowsDirectoryW(windowsDirectory, MAX_PATH);
        auto systemDrive = windowsLength > 0 && windowsLength < MAX_PATH
            ? std::filesystem::path(windowsDirectory).root_path() : std::filesystem::path{};
        if (systemDrive.empty()) systemDrive = L"C:\\";
        const auto defaultLocation = systemDrive / L"Yeet";
        SetWindowTextW(app->location, defaultLocation.c_str());
        layoutControls(*app);
        setPage(*app, Page::Welcome);
        return 0;
    }
    case WM_DPICHANGED: {
        const auto& rect = *reinterpret_cast<const RECT*>(lParam);
        updateControlFont(*app, LOWORD(wParam));
        SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SIZE:
        layoutControls(*app);
        InvalidateRect(window, nullptr, TRUE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        FillRect(dc, &client, GetSysColorBrush(COLOR_WINDOW));
        const int dpi = static_cast<int>(GetDpiForWindow(window));
        const auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
        const int bannerWidth = std::min(px(200), static_cast<int>(client.right));
        const int bannerHeight = static_cast<int>(client.bottom);
        if (app->banner && bannerWidth > 0 && bannerHeight > 0) {
            BITMAP bitmap{};
            GetObjectW(app->banner, sizeof(bitmap), &bitmap);
            HDC memory = CreateCompatibleDC(dc);
            if (memory) {
                const HGDIOBJ previous = SelectObject(memory, app->banner);
                const long long sourceAspect = static_cast<long long>(bitmap.bmWidth) * bannerHeight;
                const long long targetAspect = static_cast<long long>(bitmap.bmHeight) * bannerWidth;
                int sourceX = 0, sourceY = 0, sourceWidth = bitmap.bmWidth, sourceHeight = bitmap.bmHeight;
                if (sourceAspect > targetAspect) {
                    sourceWidth = static_cast<int>(targetAspect / bannerHeight);
                    sourceX = (bitmap.bmWidth - sourceWidth) / 2;
                } else {
                    sourceHeight = static_cast<int>(sourceAspect / bannerWidth);
                    sourceY = (bitmap.bmHeight - sourceHeight) / 2;
                }
                SetStretchBltMode(dc, HALFTONE);
                SetBrushOrgEx(dc, 0, 0, nullptr);
                StretchBlt(dc, 0, 0, bannerWidth, bannerHeight, memory, sourceX, sourceY,
                    sourceWidth, sourceHeight, SRCCOPY);
                SelectObject(memory, previous);
                DeleteDC(memory);
            }
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (!item || (item->CtlType != ODT_BUTTON && item->CtlType != ODT_STATIC)) break;
        const int dpi = static_cast<int>(GetDpiForWindow(window));
        const auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
        const auto text = controlText(item->hwndItem);
        const bool disabled = (item->itemState & ODS_DISABLED) != 0;
        if (!app->graphics || !app->graphics->draw(*item, static_cast<float>(dpi), text,
                                                   item->hwndItem == app->heading)) {
            const int saved = SaveDC(item->hDC);
            RECT bounds = item->rcItem;
            const bool button = item->CtlType == ODT_BUTTON;
            if (button) {
                DrawFrameControl(item->hDC, &bounds, DFC_BUTTON, DFCS_BUTTONPUSH |
                    ((item->itemState & ODS_SELECTED) ? DFCS_PUSHED : 0));
            } else {
                FillRect(item->hDC, &bounds, GetSysColorBrush(COLOR_WINDOW));
            }
            SelectObject(item->hDC, app->contentFont);
            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, GetSysColor(disabled ? COLOR_GRAYTEXT : COLOR_WINDOWTEXT));
            DrawTextW(item->hDC, text.c_str(), -1, &bounds, DT_NOPREFIX |
                (button ? DT_CENTER | DT_VCENTER | DT_SINGLELINE : DT_WORDBREAK));
            RestoreDC(item->hDC, saved);
        }
        if ((item->itemState & ODS_FOCUS) != 0 && !(item->itemState & ODS_NOFOCUSRECT) && !disabled) {
            RECT focus = item->rcItem;
            InflateRect(&focus, -px(5), -px(4));
            DrawFocusRect(item->hDC, &focus);
        }
        return TRUE;
    }
    case WM_CTLCOLORSTATIC: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND child = reinterpret_cast<HWND>(lParam);
        SetTextColor(dc, GetDlgCtrlID(child) == idHint ? yeet::ui::rgb(yeet::ui::light.muted) : yeet::ui::rgb(yeet::ui::light.ink));
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_CTLCOLOREDIT: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, yeet::ui::rgb(yeet::ui::light.ink));
        SetBkColor(dc, RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case installBegin:
        beginInstall(*app);
        return 0;
    case WM_COMMAND:
        // Focus changes and other control notifications are not activations.
        if (HIWORD(wParam) != BN_CLICKED || !lParam || app->page == Page::Installing ||
            !IsWindowVisible(reinterpret_cast<HWND>(lParam)) ||
            !IsWindowEnabled(reinterpret_cast<HWND>(lParam))) return 0;
        switch (LOWORD(wParam)) {
        case idNext: setPage(*app, Page::Location); return 0;
        case idBack: setPage(*app, Page::Welcome); return 0;
        case idBrowse: browseForFolder(*app); return 0;
        case idInstall: startInstall(*app); return 0;
        case idPhpMyAdmin: return 0;
        case idAddToPath: return 0;
        case idDesktopShortcut: return 0;
        case idCancel: DestroyWindow(window); return 0;
        case idFinish: {
            if constexpr (!uninstallMode) {
                if (SendMessageW(app->launch, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                    const auto target = std::filesystem::path(controlText(GetDlgItem(window, idLocation))) / L"yeet.exe";
                    ShellExecuteW(window, L"open", target.c_str(), nullptr, target.parent_path().c_str(), SW_SHOWNORMAL);
                }
            }
            DestroyWindow(window);
            return 0;
        }
        }
        break;
    case installFinished: {
        if (app->worker.joinable()) app->worker.join();
        std::wstring error;
        {
            std::lock_guard lock(app->resultMutex);
            error = app->workerError;
        }
        if (!error.empty()) {
            EnableWindow(app->cancel, TRUE);
            EnableWindow(app->install, TRUE);
            setPage(*app, uninstallMode ? Page::Welcome : Page::Location);
            MessageBoxW(window, error.c_str(), uninstallMode ? L"Yeet Uninstall could not finish" : L"Yeet Setup could not finish", MB_OK | MB_ICONERROR);
        } else {
            EnableWindow(app->launch, TRUE);
            setPage(*app, Page::Finished);
        }
        return 0;
    }
    case WM_CLOSE:
        if (app->page != Page::Installing) DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        if (app->worker.joinable()) app->worker.join();
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (app->contentFont) DeleteObject(app->contentFont);
        if (app->banner) DeleteObject(app->banner);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&controls);
    wchar_t module[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    if (!length || length >= std::size(module)) {
        MessageBoxW(nullptr, L"Could not locate the Yeet installer package.", L"Yeet Setup", MB_OK | MB_ICONERROR);
        return 1;
    }
    Installer app;
    app.source = std::filesystem::path(std::wstring_view(module, length)).parent_path();
    WNDCLASSEXW type{sizeof(type)};
    type.lpfnWndProc = windowProcedure;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_YEET));
    type.hIconSm = type.hIcon;
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    type.lpszClassName = windowClass;
    if (!RegisterClassExW(&type)) return 1;
    const int dpi = static_cast<int>(GetDpiForSystem());
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, windowClass, uninstallMode ? L"Uninstall Yeet" : L"Yeet Setup",
        WS_OVERLAPPED | WS_CLIPCHILDREN | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
        MulDiv(746, dpi, 96), MulDiv(452, dpi, 96),
        nullptr, nullptr, instance, &app);
    if (!window) return 1;
    ShowWindow(window, show);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_TAB) {
            const HWND next = GetNextDlgTabItem(window, GetFocus(), GetKeyState(VK_SHIFT) < 0);
            if (next) SetFocus(next);
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
