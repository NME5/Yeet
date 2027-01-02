#include "Tray.h"
#include "../../resources/resource.h"
#include "../core/ConfigManager.h"
#include "../core/Log.h"

#include <cwchar>
#include <filesystem>

namespace yeet {
namespace {
constexpr wchar_t windowClassName[] = L"Yeet.TrayWindow";
constexpr UINT trayMessage = WM_APP + 1;
constexpr UINT openDashboardMessage = WM_APP + 4;
constexpr UINT siteChangedMessage = WM_APP + 2;
constexpr UINT serviceExitMessage = WM_APP + 3;
constexpr UINT_PTR rotateLogTimer = 1;
constexpr UINT exitCommand = 1004;
constexpr UINT openWwwCommand = 1006;
constexpr UINT updateHostsCommand = 1007;
constexpr UINT quickSiteCommand = 2000;
constexpr UINT serviceActionCommand = 3000;
constexpr UINT versionActionCommand = 10000;
constexpr UINT serviceSettingsCommand = 15000;
constexpr UINT rescanCommand = 1008;
constexpr UINT openConfigCommand = 1009;
constexpr UINT openLogsCommand = 1010;
constexpr UINT openHostsCommand = 1011;
constexpr UINT openDashboardCommand = 1012;

void reportError(HWND window, const wchar_t* operation, DWORD code) {
    const std::wstring text = std::wstring(operation) + L"\n\n" + win32Error(code);
    MessageBoxW(window, text.c_str(), L"Yeet", MB_OK | MB_ICONERROR);
}

} // namespace

Tray::Tray(HINSTANCE instance, ServiceManager& services) noexcept
    : instance_(instance), services_(services), dashboard_(instance, services) {}

Tray::~Tray() {
    removeIcon();
    if (window_) DestroyWindow(window_);
    if (windowClass_) UnregisterClassW(windowClassName, instance_);
}

int Tray::run() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    instanceMutex_.reset(CreateMutexW(nullptr, FALSE, L"Local\\Yeet.Tray.0D66E6ED-3A3B-447E-8673-0182683A5238"));
    const DWORD mutexError = GetLastError();
    if (!instanceMutex_) {
        reportError(nullptr, L"Could not create the Yeet instance mutex.", mutexError);
        return 1;
    }
    if (mutexError == ERROR_ALREADY_EXISTS) {
        const HWND existing = FindWindowW(windowClassName, L"Yeet");
        if (existing) PostMessageW(existing, openDashboardMessage, 0, 0);
        return 0;
    }

    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (!taskbarCreated_) {
        reportError(nullptr, L"Could not register the taskbar notification.", GetLastError());
        return 1;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance_;
    wc.lpszClassName = windowClassName;
    windowClass_ = RegisterClassExW(&wc);
    if (!windowClass_) {
        reportError(nullptr, L"Could not register the Yeet window class.", GetLastError());
        return 1;
    }
    // Hidden top-level window: message-only windows do not receive TaskbarCreated broadcasts.
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, windowClassName, L"Yeet", WS_OVERLAPPED,
        0, 0, 0, 0, nullptr, nullptr, instance_, this);
    if (!window_) {
        reportError(nullptr, L"Could not create the Yeet message window.", GetLastError());
        return 1;
    }
    services_.setNotificationWindow(window_);
    dashboard_.setNotificationWindow(window_);
    icon_.cbSize = sizeof(icon_);
    icon_.hWnd = window_;
    icon_.uID = 1;
    icon_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    icon_.uCallbackMessage = trayMessage;
    icon_.hIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_YEET), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (!icon_.hIcon) {
        reportError(window_, L"Could not load the notification icon.", GetLastError());
        return 1;
    }
    wcscpy_s(icon_.szTip, L"Yeet - local development tools");
    if (!addIcon()) return 1;
    wchar_t module[32768]{};
    const DWORD moduleLength = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    if (moduleLength && moduleLength < std::size(module)) {
        const auto appDirectory = std::filesystem::path(std::wstring_view(module, moduleLength)).parent_path();
        std::error_code ignored;
        std::filesystem::create_directories(appDirectory / L"www", ignored);
        refreshSites();
        DWORD watchError = 0;
        watcher_.start(appDirectory / L"www", [window = window_] { PostMessageW(window, siteChangedMessage, 0, 0); }, watchError);
    }
    SetTimer(window_, rotateLogTimer, 8000, nullptr);
    logEvent(L"[INFO] Yeet tray is ready.");
    if (services_.settings().autoStart) showResult(window_, services_.startAll());
    if (!dashboard_.show()) reportError(window_, L"Could not open the Yeet dashboard.", GetLastError());

    MSG message{};
    for (;;) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result == -1) {
            reportError(window_, L"The Yeet message loop failed.", GetLastError());
            return 1;
        }
        if (result == 0) return static_cast<int>(message.wParam);
        if (dashboard_.translate(message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

bool Tray::addIcon() {
    // Shell_NotifyIcon does not promise a useful GetLastError value.
    if (!Shell_NotifyIconW(NIM_ADD, &icon_)) {
        MessageBoxW(window_, L"Could not add the Yeet notification icon. Check that Windows Explorer is running.",
            L"Yeet", MB_OK | MB_ICONERROR);
        return false;
    }
    iconAdded_ = true;
    icon_.uVersion = NOTIFYICON_VERSION_4;
    if (!Shell_NotifyIconW(NIM_SETVERSION, &icon_)) {
        removeIcon();
        MessageBoxW(window_, L"Could not set the notification icon protocol.", L"Yeet", MB_OK | MB_ICONERROR);
        return false;
    }
    return true;
}

void Tray::removeIcon() noexcept {
    if (iconAdded_) {
        // Best effort during shutdown: Explorer might already have removed the icon.
        Shell_NotifyIconW(NIM_DELETE, &icon_);
        iconAdded_ = false;
    }
}

void Tray::showResult(HWND window, ServiceResult result) const {
    const std::wstring text(result.message);
    MessageBoxW(window, text.c_str(), L"Yeet", MB_OK |
        (result.exitCode == 0 ? MB_ICONINFORMATION : MB_ICONWARNING));
}

void Tray::showMenu(HWND window) {
    if (dashboard_.busy()) {
        showResult(window, {1, L"Yeet is starting or stopping services. Please wait for the dashboard action to finish."});
        return;
    }
    UniqueMenu menu(CreatePopupMenu());
    wchar_t module[32768]{};
    const DWORD moduleLength = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    std::vector<ProjectSite> sites;
    const auto appDirectory = moduleLength && moduleLength < std::size(module)
        ? std::filesystem::path(std::wstring_view(module, moduleLength)).parent_path() : std::filesystem::path{};
    if (!appDirectory.empty()) sites = ConfigManager::discover(appDirectory, services_.settings().tld);
    UniqueMenu quickSites(CreatePopupMenu());
    if (quickSites && sites.empty()) AppendMenuW(quickSites.get(), MF_STRING | MF_GRAYED, 0, L"No project folders detected");
    for (size_t index = 0; quickSites && index < sites.size() && index < 500; ++index) {
        const auto label = sites[index].phpMyAdmin ? sites[index].name : sites[index].domain;
        AppendMenuW(quickSites.get(), MF_STRING, quickSiteCommand + static_cast<UINT>(index), label.c_str());
    }
    struct Action { UINT id; Operation operation; std::wstring service; };
    std::vector<Action> actions;
    UniqueMenu servicesMenu(CreatePopupMenu());
    UINT nextAction = serviceActionCommand;
    struct ServiceMenu { const wchar_t* key; const wchar_t* label; const wchar_t* emptyVersions; };
    constexpr ServiceMenu serviceMenus[] = {
        {L"nginx", L"Nginx", L"No Nginx runtime found"},
        {L"php", L"PHP", L"No PHP runtime found"},
        {L"mysql", L"MySQL", L"No MySQL runtime found"},
    };
    struct VersionChoice { UINT id; std::wstring service, version; };
    std::vector<VersionChoice> versions;
    struct ServiceSettingsChoice { UINT id; std::wstring service; };
    std::vector<ServiceSettingsChoice> serviceSettings;
    UINT nextVersion = versionActionCommand;
    const auto appendVersions = [&](HMENU target, const std::vector<const wchar_t*>& names, const wchar_t* emptyLabel) {
        bool found = false;
        for (const auto* name : names) {
            const auto available = services_.availableVersions(name);
            if (available.empty()) continue;
            if (found) AppendMenuW(target, MF_SEPARATOR, 0, nullptr);
            found = true;
            for (const auto& version : available) {
                if (nextVersion >= versionActionCommand + 5000) break;
                const auto active = services_.settings().activeVersions.find(name);
                const bool selected = active != services_.settings().activeVersions.end() && active->second == version.version;
                const UINT id = nextVersion++;
                const std::wstring label = version.version == L"default" ? L"default (flat install)" : version.version;
                AppendMenuW(target, MF_STRING | (selected ? MF_CHECKED : MF_UNCHECKED), id, label.c_str());
                versions.push_back({id, name, version.version});
            }
        }
        if (!found) AppendMenuW(target, MF_STRING | MF_GRAYED, 0, emptyLabel);
    };
    if (!servicesMenu) {
        reportError(window, L"Could not create the Yeet services menu.", GetLastError());
        return;
    }
    for (const auto& service : serviceMenus) {
        UniqueMenu submenu(CreatePopupMenu());
        UniqueMenu versionMenu(CreatePopupMenu());
        if (!submenu || !versionMenu) {
            reportError(window, L"Could not create a Yeet service submenu.", GetLastError());
            return;
        }
        for (const auto [operation, label] : {std::pair{Operation::Start, L"Start"},
                                              {Operation::Stop, L"Stop"},
                                              {Operation::Status, L"Status"}}) {
            const UINT id = nextAction++;
            if (!AppendMenuW(submenu.get(), MF_STRING, id, label)) {
                reportError(window, L"Could not add a Yeet service action.", GetLastError());
                return;
            }
            actions.push_back({id, operation, service.key});
        }
        AppendMenuW(submenu.get(), MF_SEPARATOR, 0, nullptr);
        appendVersions(versionMenu.get(), {service.key}, service.emptyVersions);
        if (!AppendMenuW(submenu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(versionMenu.get()), L"Version")) {
            reportError(window, L"Could not add a Yeet service version menu.", GetLastError());
            return;
        }
        versionMenu.release();
        const UINT settingsId = serviceSettingsCommand + static_cast<UINT>(serviceSettings.size());
        if (!AppendMenuW(submenu.get(), MF_STRING, settingsId, L"Settings...")) {
            reportError(window, L"Could not add Yeet service settings.", GetLastError());
            return;
        }
        serviceSettings.push_back({settingsId, service.key});
        if (!AppendMenuW(servicesMenu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(submenu.get()), service.label)) {
            reportError(window, L"Could not add a Yeet service submenu.", GetLastError());
            return;
        }
        submenu.release();
    }
    UniqueMenu toolsMenu(CreatePopupMenu());
    AppendMenuW(toolsMenu.get(), MF_STRING, rescanCommand, L"Rescan runtimes and www");
    const auto hostsLabel = L"Update ." + services_.settings().tld + L" Hosts (Administrator)";
    AppendMenuW(toolsMenu.get(), MF_STRING, updateHostsCommand, hostsLabel.c_str());
    AppendMenuW(toolsMenu.get(), MF_STRING, openHostsCommand, L"Open Windows hosts file");
    AppendMenuW(toolsMenu.get(), MF_STRING, openConfigCommand, L"Open Yeet Config");
    AppendMenuW(toolsMenu.get(), MF_STRING, openLogsCommand, L"Open Logs Folder");
    if (!menu ||
        !AppendMenuW(menu.get(), MF_STRING, openDashboardCommand, L"Open Yeet") ||
        !AppendMenuW(menu.get(), MF_STRING, openWwwCommand, L"Open www Folder") ||
        !AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(servicesMenu.get()), L"Services") ||
        !AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(toolsMenu.get()), L"Tools") ||
        !AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(quickSites.get()), L"Quick Sites") ||
        !AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr) ||
        !AppendMenuW(menu.get(), MF_STRING, exitCommand, L"Exit Yeet")) {
        reportError(window, L"Could not create the Yeet menu.", GetLastError());
        return;
    }
    servicesMenu.release();
    toolsMenu.release();
    quickSites.release();
    POINT position{};
    if (!GetCursorPos(&position)) {
        reportError(window, L"Could not locate the notification menu.", GetLastError());
        return;
    }
    SetForegroundWindow(window); // May be denied by foreground activation policy.
    const auto command = static_cast<UINT>(TrackPopupMenuEx(menu.get(),
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        position.x, position.y, window, nullptr));
    PostMessageW(window, WM_NULL, 0, 0); // Allow dismissal when clicking outside the menu.
    switch (command) {
    case openDashboardCommand:
        if (!dashboard_.show()) reportError(window, L"Could not open the Yeet dashboard.", GetLastError());
        break;
    case openWwwCommand: {
        wchar_t currentModule[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, currentModule, static_cast<DWORD>(std::size(currentModule)));
        if (!length || length >= std::size(currentModule)) { reportError(window, L"Could not locate the www folder.", GetLastError()); break; }
        const auto folder = (std::filesystem::path(std::wstring_view(currentModule, length)).parent_path() / L"www").wstring();
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            MessageBoxW(window, (L"Could not open " + folder).c_str(), L"Yeet", MB_OK | MB_ICONWARNING);
        break;
    }
    case updateHostsCommand: {
        std::wstring message;
        const bool ok = ConfigManager::updateHosts(sites, message);
        showResult(window, {ok ? 0 : 1, std::move(message)});
        break;
    }
    case rescanCommand: {
        const auto registry = services_.rescan();
        if (registry.exitCode) { showResult(window, registry); break; }
        refreshSites();
        const auto reload = services_.reloadNginx();
        showResult(window, {reload.exitCode, registry.message + L"\n" + reload.message});
        break;
    }
    case openConfigCommand:
    case openLogsCommand: {
        const auto path = appDirectory / (command == openConfigCommand ? L"yeet.ini" : L"logs");
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            MessageBoxW(window, (L"Could not open " + path.wstring()).c_str(), L"Yeet", MB_OK | MB_ICONWARNING);
        break;
    }
    case openHostsCommand: {
        wchar_t windows[MAX_PATH]{};
        const UINT length = GetWindowsDirectoryW(windows, static_cast<UINT>(std::size(windows)));
        if (!length || length >= std::size(windows)) { reportError(window, L"Could not locate the Windows hosts file.", GetLastError()); break; }
        const auto path = (std::filesystem::path(windows) / L"System32/drivers/etc/hosts").wstring();
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            MessageBoxW(window, (L"Could not open " + path).c_str(), L"Yeet", MB_OK | MB_ICONWARNING);
        break;
    }
    case exitCommand: {
        const auto stopped = services_.shutdown();
        if (stopped.exitCode == 2) { showResult(window, stopped); break; }
        servicesStopped_ = true;
        if (stopped.exitCode) showResult(window, stopped);
        DestroyWindow(window);
        break;
    }
    default: break; // Menu dismissed.
    }
    for (const auto& action : actions) if (command == action.id) {
        showResult(window, services_.command(action.operation, action.service));
        dashboard_.refresh();
        break;
    }
    for (const auto& version : versions) if (command == version.id) {
        showResult(window, services_.switchVersion(version.service, version.version));
        dashboard_.refresh();
        break;
    }
    for (const auto& setting : serviceSettings) if (command == setting.id) {
        if (!dashboard_.showServiceSettings(setting.service))
            reportError(window, L"Could not open Yeet service settings.", GetLastError());
        break;
    }
    if (command >= quickSiteCommand && command < quickSiteCommand + sites.size()) {
        const auto& site = sites[command - quickSiteCommand];
        const auto url = L"http://" + ConfigManager::siteAddress(site, services_.settings().httpPort) + L"/";
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            MessageBoxW(window, L"Could not open the local project URL.", L"Yeet", MB_OK | MB_ICONWARNING);
    }
}

void Tray::refreshSites() {
    try {
        dashboard_.setSites(ConfigManager::discover(ConfigLoader::defaultPath().parent_path(), services_.settings().tld));
    } catch (const ConfigError& error) {
        logEvent(L"[ERROR] " + error.message);
    }
}

LRESULT Tray::handleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == dashboardOperationFinishedMessage) {
        refreshSites();
        if (siteChangePending_) {
            siteChangePending_ = false;
            PostMessageW(window, siteChangedMessage, 0, 0);
        }
        return 0;
    }
    if (message == openDashboardMessage) {
        if (!dashboard_.show()) reportError(window, L"Could not open the Yeet dashboard.", GetLastError());
        return 0;
    }
    if (message == taskbarCreated_) {
        iconAdded_ = false; // Explorer lost all previous notification icons.
        if (!addIcon()) {
            DestroyWindow(window);
            PostQuitMessage(1);
        }
        return 0;
    }
    if (message == siteChangedMessage) {
        if (dashboard_.busy()) {
            siteChangePending_ = true;
            return 0;
        }
        wchar_t currentModule[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, currentModule, static_cast<DWORD>(std::size(currentModule)));
        if (length && length < std::size(currentModule)) {
            const auto appDirectory = std::filesystem::path(std::wstring_view(currentModule, length)).parent_path();
            refreshSites();
            const auto reload = services_.reloadNginx();
            icon_.uFlags = NIF_INFO;
            wcscpy_s(icon_.szInfoTitle, L"Yeet sites updated");
            const std::wstring notice = reload.exitCode == 0 ? reload.message :
                L"Check the activity log for the Nginx reload error.";
            wcsncpy_s(icon_.szInfo, notice.c_str(), _TRUNCATE);
            icon_.dwInfoFlags = NIIF_INFO;
            Shell_NotifyIconW(NIM_MODIFY, &icon_);
            icon_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        }
        return 0;
    }
    if (message == serviceExitMessage) {
        dashboard_.refresh();
        icon_.uFlags = NIF_INFO;
        wcscpy_s(icon_.szInfoTitle, L"Yeet service stopped");
        wcscpy_s(icon_.szInfo, L"A managed process exited. Open Status to inspect the service.");
        icon_.dwInfoFlags = NIIF_WARNING;
        Shell_NotifyIconW(NIM_MODIFY, &icon_);
        icon_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        return 0;
    }
    switch (message) {
    case WM_TIMER:
        if (wParam == rotateLogTimer && !dashboard_.busy()) services_.rotateAccessLog();
        return 0;
    case trayMessage:
        if (HIWORD(lParam) != icon_.uID) return 0;
        if (LOWORD(lParam) == WM_CONTEXTMENU) showMenu(window);
        else if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT)
            if (!dashboard_.show()) reportError(window, L"Could not open the Yeet dashboard.", GetLastError());
        return 0;
    case WM_CLOSE:
        dashboard_.waitForOperation();
        if (!servicesStopped_) {
            const auto stopped = services_.shutdown();
            if (stopped.exitCode == 2) { showResult(window, stopped); return 0; }
            servicesStopped_ = true;
        }
        DestroyWindow(window);
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam) {
            dashboard_.waitForOperation();
            const auto stopped = services_.shutdown();
            servicesStopped_ = true;
            if (stopped.exitCode) logEvent(L"[ERROR] Session ended while service shutdown was incomplete.");
            DestroyWindow(window);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(window, rotateLogTimer);
        watcher_.stop();
        dashboard_.waitForOperation();
        if (!servicesStopped_) {
            const auto stopped = services_.shutdown();
            servicesStopped_ = true;
            if (stopped.exitCode) logEvent(L"[ERROR] Yeet exited with one or more services still active.");
        }
        removeIcon();
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        window_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK Tray::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept {
    auto* self = reinterpret_cast<Tray*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<Tray*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    try {
        return self->handleMessage(window, message, wParam, lParam);
    } catch (...) {
        // Never allow C++ exceptions to escape across the Win32 callback boundary.
        MessageBoxW(window, L"Yeet encountered an unexpected error and will close.",
            L"Yeet", MB_OK | MB_ICONERROR);
        PostQuitMessage(1);
        return 0;
    }
}

} // namespace yeet
