#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include "../../resources/resource.h"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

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
    HWND back = nullptr;
    HWND next = nullptr;
    HWND install = nullptr;
    HWND finish = nullptr;
    HWND cancel = nullptr;
    HFONT headingFont = nullptr;
    HFONT contentFont = nullptr;
    HFONT buttonFont = nullptr;
    HFONT bannerFont = nullptr;
    HFONT bannerCaptionFont = nullptr;
    HBITMAP banner = nullptr;
    HICON brandIcon = nullptr;
    std::filesystem::path source;
    std::filesystem::path target;
    Page page = Page::Welcome;
    std::thread worker;
    std::mutex resultMutex;
    std::wstring workerError;
    bool removeUserData = false;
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

bool isWithin(const std::filesystem::path& child, const std::filesystem::path& parent) {
    auto childText = child.native();
    auto parentText = parent.native();
    if (!parentText.empty() && parentText.back() != L'\\') parentText.push_back(L'\\');
    if (childText.size() < parentText.size()) return false;
    return CompareStringOrdinal(childText.data(), static_cast<int>(parentText.size()),
        parentText.data(), static_cast<int>(parentText.size()), TRUE) == CSTR_EQUAL;
}

void installPackage(const std::filesystem::path& source, const std::filesystem::path& requestedTarget) {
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
    if (exists) {
        if (!std::filesystem::is_directory(destination, error))
            fail(L"The selected installation path is a file.");
        const auto existingExe = destination / L"yeet.exe";
        if (!std::filesystem::is_regular_file(existingExe, error)) {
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
    copyDirectory(package / L"config" / L"templates", destination / L"config" / L"templates", true);
    copyFile(package / L"resources" / L"nginx.conf.example", destination / L"resources" / L"nginx.conf.example", true);
    copyFile(package / L"resources" / L"php.ini.example", destination / L"resources" / L"php.ini.example", true);
    for (const auto& folder : {L"bin", L"www", L"data", L"logs", L"config/generated/sites"}) {
        std::filesystem::create_directories(destination / folder, error);
        if (error) fail(L"Could not create Yeet's working folders.");
    }
    registerUninstallEntry(destination);
}

void removePackage(const std::filesystem::path& root, bool removeUserData) {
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
        SendMessageW(button, BM_CLICK, 0, 0);
        return 0;
    }
    return DefSubclassProc(button, message, wParam, lParam);
}

void layoutControls(Installer& app) {
    if (!app.window || !app.heading || !app.cancel) return;
    RECT client{};
    GetClientRect(app.window, &client);
    const int dpi = static_cast<int>(GetDpiForWindow(app.window));
    const auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
    const int left = px(278);
    const int right = static_cast<int>(client.right) - px(36);
    const int width = right - left;
    const int editWidth = width - px(128);
    const int buttonY = static_cast<int>(client.bottom) - px(48);
    MoveWindow(app.heading, left, px(46), width, px(46), TRUE);
    MoveWindow(app.welcome, left, px(144), width, px(uninstallMode ? 128 : 176), TRUE);
    MoveWindow(app.locationLabel, left, px(142), width, px(24), TRUE);
    MoveWindow(app.location, left, px(177), editWidth, px(32), TRUE);
    MoveWindow(app.browse, left + editWidth + px(12), px(176), px(116), px(34), TRUE);
    MoveWindow(app.hint, left, px(222), width, px(54), TRUE);
    MoveWindow(app.removeData, left, px(286), width, px(30), TRUE);
    MoveWindow(app.progress, left, px(177), width, px(22), TRUE);
    MoveWindow(app.status, left, px(213), width, px(70), TRUE);
    MoveWindow(app.launch, left, px(177), width, px(30), TRUE);
    MoveWindow(app.back, static_cast<int>(client.right) - px(324), buttonY, px(82), px(30), TRUE);
    MoveWindow(app.next, static_cast<int>(client.right) - px(232), buttonY, px(92), px(30), TRUE);
    MoveWindow(app.install, static_cast<int>(client.right) - px(232), buttonY, px(92), px(30), TRUE);
    MoveWindow(app.finish, static_cast<int>(client.right) - px(232), buttonY, px(92), px(30), TRUE);
    MoveWindow(app.cancel, static_cast<int>(client.right) - px(124), buttonY, px(92), px(30), TRUE);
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
        SetFocus(uninstallMode ? app.install : app.next);
    } else if (location) {
        SetWindowTextW(app.heading, L"Choose where to install Yeet");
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
            SetWindowTextW(app.status, (L"Installed to: " + app.target.wstring()).c_str());
            SetFocus(app.finish);
        }
    }
}

std::wstring selectedFolder(HWND edit) {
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
    const std::wstring folder = uninstallMode ? app.source.wstring() : selectedFolder(GetDlgItem(app.window, idLocation));
    if (folder.empty()) {
        MessageBoxW(app.window, L"Choose an installation folder to continue.", L"Yeet Setup", MB_OK | MB_ICONINFORMATION);
        return;
    }
    app.target = std::filesystem::path(folder);
    app.removeUserData = uninstallMode && SendMessageW(app.removeData, BM_GETCHECK, 0, 0) == BST_CHECKED;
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
    try {
        app.worker = std::thread([&app, target, removeUserData] {
            std::wstring message;
            try {
                if constexpr (uninstallMode) removePackage(target, removeUserData);
                else installPackage(app.source, target);
            } catch (const std::wstring& exception) {
                message = exception;
            } catch (...) {
                message = L"An unexpected error occurred during the Yeet operation.";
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
        app->headingFont = CreateFontW(-MulDiv(25, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        app->contentFont = CreateFontW(-MulDiv(14, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        app->buttonFont = CreateFontW(-MulDiv(12, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        app->bannerFont = CreateFontW(-MulDiv(28, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        app->bannerCaptionFont = CreateFontW(-MulDiv(10, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        app->banner = LoadBitmapW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDB_SETUP_BANNER));
        app->brandIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_YEET),
            IMAGE_ICON, MulDiv(88, dpi, 96), MulDiv(88, dpi, 96), LR_DEFAULTCOLOR));
        app->heading = control(window, L"STATIC", L"Welcome to Yeet Setup", SS_LEFT, 0, 278, 46, 500, 46);
        if (app->headingFont) SendMessageW(app->heading, WM_SETFONT, reinterpret_cast<WPARAM>(app->headingFont), TRUE);
        const wchar_t* welcomeText = uninstallMode
            ? L"This removes Yeet from this computer. Close Yeet and stop its services before continuing.\r\n\r\n"
              L"Your project, database, runtime and settings files are kept unless you choose to remove them below."
            : L"Yeet keeps your web server, PHP, database, projects and settings in one local workspace.\r\n\r\n"
              L"Choose where to install it. You can add runtimes and services after setup.";
        app->welcome = control(window, L"STATIC", welcomeText, SS_LEFT, 0, 278, 144, 500, 176);
        app->locationLabel = control(window, L"STATIC", L"Installation folder", SS_LEFT, idLocationLabel, 32, 96, 540, 23);
        app->location = control(window, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, idLocation, 32, 124, 425, 29);
        app->browse = control(window, L"BUTTON", L"Browse…", BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, idBrowse, 466, 123, 106, 31);
        app->hint = control(window, L"STATIC",
            L"Choose an empty folder, or an existing Yeet folder. Existing settings and project data are kept.",
            SS_LEFT, idHint, 32, 165, 540, 42);
        app->removeData = control(window, L"BUTTON",
            L"Also delete projects, databases, runtimes, settings and logs", BS_AUTOCHECKBOX | WS_TABSTOP,
            idRemoveData, 32, 286, 540, 30);
        SendMessageW(app->removeData, BM_SETCHECK, BST_UNCHECKED, 0);
        app->progress = control(window, PROGRESS_CLASSW, L"", PBS_MARQUEE, idProgress, 32, 122, 540, 20);
        app->status = control(window, L"STATIC", L"", SS_LEFT, idStatus, 32, 157, 540, 45);
        app->launch = control(window, L"BUTTON", L"Launch Yeet when setup closes", BS_AUTOCHECKBOX | WS_TABSTOP,
            idLaunch, 32, 122, 540, 28);
        SendMessageW(app->launch, BM_SETCHECK, BST_CHECKED, 0);
        app->back = control(window, L"BUTTON", L"< Back", BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, idBack, 280, 328, 82, 30);
        app->next = control(window, L"BUTTON", L"Next >", BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, idNext, 370, 328, 92, 30);
        app->install = control(window, L"BUTTON", uninstallMode ? L"Uninstall" : L"Install",
            BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, idInstall, 370, 328, 92, 30);
        app->finish = control(window, L"BUTTON", L"Finish", BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, idFinish, 370, 328, 92, 30);
        app->cancel = control(window, L"BUTTON", L"Cancel", BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, idCancel, 480, 328, 92, 30);
        SendMessageW(app->browse, WM_SETFONT, reinterpret_cast<WPARAM>(app->buttonFont), TRUE);
        SendMessageW(app->back, WM_SETFONT, reinterpret_cast<WPARAM>(app->buttonFont), TRUE);
        SendMessageW(app->next, WM_SETFONT, reinterpret_cast<WPARAM>(app->buttonFont), TRUE);
        SendMessageW(app->install, WM_SETFONT, reinterpret_cast<WPARAM>(app->buttonFont), TRUE);
        SendMessageW(app->finish, WM_SETFONT, reinterpret_cast<WPARAM>(app->buttonFont), TRUE);
        SendMessageW(app->cancel, WM_SETFONT, reinterpret_cast<WPARAM>(app->buttonFont), TRUE);
        SetWindowSubclass(app->browse, wizardButtonProc, 1, reinterpret_cast<DWORD_PTR>(app));
        SetWindowSubclass(app->back, wizardButtonProc, 1, reinterpret_cast<DWORD_PTR>(app));
        SetWindowSubclass(app->next, wizardButtonProc, 1, reinterpret_cast<DWORD_PTR>(app));
        SetWindowSubclass(app->install, wizardButtonProc, 1, reinterpret_cast<DWORD_PTR>(app));
        SetWindowSubclass(app->finish, wizardButtonProc, 1, reinterpret_cast<DWORD_PTR>(app));
        SetWindowSubclass(app->cancel, wizardButtonProc, 1, reinterpret_cast<DWORD_PTR>(app));
        SendMessageW(app->welcome, WM_SETFONT, reinterpret_cast<WPARAM>(app->contentFont), TRUE);
        SendMessageW(app->locationLabel, WM_SETFONT, reinterpret_cast<WPARAM>(app->contentFont), TRUE);
        SendMessageW(app->location, WM_SETFONT, reinterpret_cast<WPARAM>(app->contentFont), TRUE);
        SendMessageW(app->hint, WM_SETFONT, reinterpret_cast<WPARAM>(app->contentFont), TRUE);
        SendMessageW(app->status, WM_SETFONT, reinterpret_cast<WPARAM>(app->contentFont), TRUE);
        SendMessageW(app->removeData, WM_SETFONT, reinterpret_cast<WPARAM>(app->contentFont), TRUE);
        SetWindowTextW(app->location, L"C:\\Yeet");
        layoutControls(*app);
        setPage(*app, Page::Welcome);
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
        const int bannerWidth = std::min(px(240), static_cast<int>(client.right));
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
        if (app->brandIcon) {
            const int iconSize = std::min(px(88), bannerWidth - px(48));
            if (iconSize > 0)
                DrawIconEx(dc, (bannerWidth - iconSize) / 2, px(38), app->brandIcon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
        }
        if (bannerWidth > 40 && bannerHeight > 80) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            HGDIOBJ oldFont = nullptr;
            if (app->bannerFont) oldFont = SelectObject(dc, app->bannerFont);
            RECT brand{px(22), bannerHeight - px(78), bannerWidth - px(18), bannerHeight - px(42)};
            DrawTextW(dc, L"Yeet", -1, &brand, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            if (app->bannerCaptionFont) SelectObject(dc, app->bannerCaptionFont);
            RECT caption{px(24), bannerHeight - px(42), bannerWidth - px(18), bannerHeight - px(18)};
            DrawTextW(dc, L"LOCAL DEVELOPMENT", -1, &caption, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            if (oldFont) SelectObject(dc, oldFont);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (!item || item->CtlType != ODT_BUTTON) break;

        const int dpi = static_cast<int>(GetDpiForWindow(window));
        const auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
        const bool primary = item->CtlID == idNext || item->CtlID == idInstall || item->CtlID == idFinish;
        const bool disabled = (item->itemState & ODS_DISABLED) != 0;
        const bool pressed = (item->itemState & ODS_SELECTED) != 0;
        const bool hot = (item->itemState & ODS_HOTLIGHT) != 0;
        COLORREF fill = primary ? RGB(9, 110, 220) : RGB(237, 240, 244);
        if (disabled) fill = RGB(237, 240, 244);
        else if (pressed || hot) fill = primary ? RGB(0, 94, 198) : RGB(225, 229, 236);
        const COLORREF border = fill;
        const COLORREF text = disabled ? RGB(100, 105, 116) : (primary ? RGB(255, 255, 255) : RGB(27, 29, 34));

        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, std::max(1, px(1)), border);
        const HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
        const HGDIOBJ oldPen = SelectObject(item->hDC, pen);
        const RECT bounds = item->rcItem;
        const int radius = px(7);
        RoundRect(item->hDC, bounds.left, bounds.top, bounds.right, bounds.bottom, radius * 2, radius * 2);
        SelectObject(item->hDC, oldPen);
        SelectObject(item->hDC, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);

        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, text);
        HGDIOBJ oldFont = nullptr;
        if (app->buttonFont) oldFont = SelectObject(item->hDC, app->buttonFont);
        wchar_t label[128]{};
        GetWindowTextW(item->hwndItem, label, static_cast<int>(std::size(label)));
        RECT textBounds = item->rcItem;
        DrawTextW(item->hDC, label, -1, &textBounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if ((item->itemState & ODS_FOCUS) != 0 && !disabled) {
            RECT focus = item->rcItem;
            InflateRect(&focus, -px(5), -px(4));
            DrawFocusRect(item->hDC, &focus);
        }
        if (oldFont) SelectObject(item->hDC, oldFont);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND child = reinterpret_cast<HWND>(lParam);
        SetTextColor(dc, GetDlgCtrlID(child) == idHint ? RGB(104, 110, 120) : RGB(37, 42, 50));
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_CTLCOLOREDIT: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(37, 42, 50));
        SetBkColor(dc, RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case installBegin:
        beginInstall(*app);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case idNext: setPage(*app, Page::Location); return 0;
        case idBack: setPage(*app, Page::Welcome); return 0;
        case idBrowse: browseForFolder(*app); return 0;
        case idInstall: startInstall(*app); return 0;
        case idCancel: DestroyWindow(window); return 0;
        case idFinish: {
            if constexpr (!uninstallMode) {
                if (SendMessageW(app->launch, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                    const auto target = std::filesystem::path(selectedFolder(GetDlgItem(window, idLocation))) / L"yeet.exe";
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
        if (app->headingFont) DeleteObject(app->headingFont);
        if (app->contentFont) DeleteObject(app->contentFont);
        if (app->buttonFont) DeleteObject(app->buttonFont);
        if (app->bannerFont) DeleteObject(app->bannerFont);
        if (app->bannerCaptionFont) DeleteObject(app->bannerCaptionFont);
        if (app->banner) DeleteObject(app->banner);
        if (app->brandIcon) DestroyIcon(app->brandIcon);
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
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, windowClass, L"Yeet Setup",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
        MulDiv(840, dpi, 96), MulDiv(560, dpi, 96),
        nullptr, nullptr, instance, &app);
    if (!window) return 1;
    ShowWindow(window, show);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
