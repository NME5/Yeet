#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include "../../resources/resource.h"

#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace {
constexpr wchar_t windowClass[] = L"Yeet.SetupWindow";
constexpr UINT installFinished = WM_APP + 1;
constexpr int idLocationLabel = 102;
constexpr int idLocation = 103;
constexpr int idBrowse = 104;
constexpr int idHint = 105;
constexpr int idProgress = 106;
constexpr int idStatus = 107;
constexpr int idLaunch = 108;
constexpr int idBack = 201;
constexpr int idNext = 202;
constexpr int idInstall = 203;
constexpr int idFinish = 204;
constexpr int idCancel = 205;

enum class Page { Welcome, Location, Installing, Finished };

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
    HWND back = nullptr;
    HWND next = nullptr;
    HWND install = nullptr;
    HWND finish = nullptr;
    HWND cancel = nullptr;
    HFONT headingFont = nullptr;
    std::filesystem::path source;
    std::filesystem::path target;
    Page page = Page::Welcome;
    std::thread worker;
    std::mutex resultMutex;
    std::wstring workerError;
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
    copyFile(package / L"yeet.ini", destination / L"yeet.ini", false);
    copyDirectory(package / L"bin", destination / L"bin", false);
    copyDirectory(package / L"config" / L"templates", destination / L"config" / L"templates", true);
    copyFile(package / L"resources" / L"nginx.conf.example", destination / L"resources" / L"nginx.conf.example", true);
    copyFile(package / L"resources" / L"php.ini.example", destination / L"resources" / L"php.ini.example", true);
    for (const auto& folder : {L"bin", L"www", L"data", L"logs", L"config/generated/sites"}) {
        std::filesystem::create_directories(destination / folder, error);
        if (error) fail(L"Could not create Yeet's working folders.");
    }
}

HWND control(HWND parent, const wchar_t* type, const wchar_t* text, DWORD style,
    int id, int x, int y, int width, int height) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        x, y, width, height, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
}

void setPage(Installer& app, Page page) {
    app.page = page;
    const bool welcome = page == Page::Welcome;
    const bool location = page == Page::Location;
    const bool installing = page == Page::Installing;
    const bool finished = page == Page::Finished;
    ShowWindow(app.welcome, welcome ? SW_SHOW : SW_HIDE);
    ShowWindow(app.locationLabel, location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.location, location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.browse, location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.hint, location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.progress, installing ? SW_SHOW : SW_HIDE);
    ShowWindow(app.status, installing || finished ? SW_SHOW : SW_HIDE);
    ShowWindow(app.launch, finished ? SW_SHOW : SW_HIDE);
    ShowWindow(app.back, location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.next, welcome ? SW_SHOW : SW_HIDE);
    ShowWindow(app.install, location ? SW_SHOW : SW_HIDE);
    ShowWindow(app.finish, finished ? SW_SHOW : SW_HIDE);
    ShowWindow(app.cancel, installing || finished ? SW_HIDE : SW_SHOW);
    if (welcome) {
        SetWindowTextW(app.heading, L"Welcome to Yeet Setup");
        SetFocus(app.next);
    } else if (location) {
        SetWindowTextW(app.heading, L"Choose where to install Yeet");
        SetFocus(app.location);
    } else if (installing) {
        SetWindowTextW(app.heading, L"Installing Yeet");
        SetWindowTextW(app.status, (L"Copying Yeet and runtime files to " + app.target.wstring() + L"…").c_str());
        SendMessageW(app.progress, PBM_SETMARQUEE, TRUE, 45);
    } else {
        SetWindowTextW(app.heading, L"Yeet is ready");
        SetWindowTextW(app.status, (L"Installed to: " + app.target.wstring()).c_str());
        SetFocus(app.finish);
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
    const auto folder = selectedFolder(GetDlgItem(app.window, idLocation));
    if (folder.empty()) {
        MessageBoxW(app.window, L"Choose an installation folder to continue.", L"Yeet Setup", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (app.worker.joinable()) app.worker.join();
    app.target = std::filesystem::path(folder);
    {
        std::lock_guard lock(app.resultMutex);
        app.workerError.clear();
    }
    setPage(app, Page::Installing);
    EnableWindow(app.cancel, FALSE);
    try {
        app.worker = std::thread([&app, folder] {
            std::wstring message;
            try {
                installPackage(app.source, folder);
            } catch (const std::wstring& exception) {
                message = exception;
            } catch (...) {
                message = L"An unexpected error occurred while installing Yeet.";
            }
            {
                std::lock_guard lock(app.resultMutex);
                app.workerError = std::move(message);
            }
            PostMessageW(app.window, installFinished, 0, 0);
        });
    } catch (...) {
        EnableWindow(app.cancel, TRUE);
        setPage(app, Page::Location);
        MessageBoxW(app.window, L"Could not start the installation task.", L"Yeet Setup", MB_OK | MB_ICONERROR);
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
        app->headingFont = CreateFontW(-24, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        app->heading = control(window, L"STATIC", L"Welcome to Yeet Setup", SS_LEFT, 0, 30, 24, 560, 36);
        if (app->headingFont) SendMessageW(app->heading, WM_SETFONT, reinterpret_cast<WPARAM>(app->headingFont), TRUE);
        app->welcome = control(window, L"STATIC",
            L"This wizard installs Yeet in a folder you choose.\r\n\r\n"
            L"Yeet, its configuration, local projects, logs, and database files will live under that folder. "
            L"You can add or change runtimes later.", SS_LEFT, 0, 32, 102, 550, 145);
        app->locationLabel = control(window, L"STATIC", L"Installation folder", SS_LEFT, idLocationLabel, 32, 96, 540, 23);
        app->location = control(window, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, idLocation, 32, 124, 425, 29);
        app->browse = control(window, L"BUTTON", L"Browse…", BS_PUSHBUTTON | WS_TABSTOP, idBrowse, 466, 123, 106, 31);
        app->hint = control(window, L"STATIC",
            L"Choose an empty folder, or an existing Yeet folder. Existing settings and project data are kept.",
            SS_LEFT, idHint, 32, 165, 540, 42);
        app->progress = control(window, PROGRESS_CLASSW, L"", PBS_MARQUEE, idProgress, 32, 122, 540, 20);
        app->status = control(window, L"STATIC", L"", SS_LEFT, idStatus, 32, 157, 540, 45);
        app->launch = control(window, L"BUTTON", L"Launch Yeet when setup closes", BS_AUTOCHECKBOX | WS_TABSTOP,
            idLaunch, 32, 122, 540, 28);
        SendMessageW(app->launch, BM_SETCHECK, BST_CHECKED, 0);
        app->back = control(window, L"BUTTON", L"< Back", BS_PUSHBUTTON | WS_TABSTOP, idBack, 280, 328, 82, 30);
        app->next = control(window, L"BUTTON", L"Next >", BS_DEFPUSHBUTTON | WS_TABSTOP, idNext, 370, 328, 92, 30);
        app->install = control(window, L"BUTTON", L"Install", BS_DEFPUSHBUTTON | WS_TABSTOP, idInstall, 370, 328, 92, 30);
        app->finish = control(window, L"BUTTON", L"Finish", BS_DEFPUSHBUTTON | WS_TABSTOP, idFinish, 370, 328, 92, 30);
        app->cancel = control(window, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, idCancel, 480, 328, 92, 30);
        PWSTR profile = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profile)) && profile) {
            SetWindowTextW(app->location, (std::filesystem::path(profile) / L"Yeet").c_str());
            CoTaskMemFree(profile);
        } else {
            SetWindowTextW(app->location, L"C:\\Users\\Default\\Yeet");
        }
        setPage(*app, Page::Welcome);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case idNext: setPage(*app, Page::Location); return 0;
        case idBack: setPage(*app, Page::Welcome); return 0;
        case idBrowse: browseForFolder(*app); return 0;
        case idInstall: startInstall(*app); return 0;
        case idCancel: DestroyWindow(window); return 0;
        case idFinish: {
            if (SendMessageW(app->launch, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                const auto target = std::filesystem::path(selectedFolder(GetDlgItem(window, idLocation))) / L"yeet.exe";
                ShellExecuteW(window, L"open", target.c_str(), nullptr, target.parent_path().c_str(), SW_SHOWNORMAL);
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
            setPage(*app, Page::Location);
            MessageBoxW(window, error.c_str(), L"Yeet Setup could not finish", MB_OK | MB_ICONERROR);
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
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, windowClass, L"Yeet Setup",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 620, 420,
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
