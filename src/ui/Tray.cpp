#include "Tray.h"

#include <cwchar>

namespace yeet {
namespace {
constexpr wchar_t windowClassName[] = L"Yeet.TrayWindow";
constexpr UINT trayMessage = WM_APP + 1;
constexpr UINT startCommand = 1001;
constexpr UINT stopCommand = 1002;
constexpr UINT statusCommand = 1003;
constexpr UINT exitCommand = 1004;
constexpr UINT restartCommand = 1005;

void reportError(HWND window, const wchar_t* operation, DWORD code) {
    const std::wstring text = std::wstring(operation) + L"\n\n" + win32Error(code);
    MessageBoxW(window, text.c_str(), L"Yeet", MB_OK | MB_ICONERROR);
}
} // namespace

Tray::Tray(HINSTANCE instance, const ServiceManager& services) noexcept
    : instance_(instance), services_(services) {}

Tray::~Tray() {
    removeIcon();
    if (window_) DestroyWindow(window_);
    if (windowClass_) UnregisterClassW(windowClassName, instance_);
}

int Tray::run() {
    instanceMutex_.reset(CreateMutexW(nullptr, FALSE, L"Local\\Yeet.Tray.0D66E6ED-3A3B-447E-8673-0182683A5238"));
    const DWORD mutexError = GetLastError();
    if (!instanceMutex_) {
        reportError(nullptr, L"Could not create the Yeet instance mutex.", mutexError);
        return 1;
    }
    if (mutexError == ERROR_ALREADY_EXISTS) return 0;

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
    icon_.cbSize = sizeof(icon_);
    icon_.hWnd = window_;
    icon_.uID = 1;
    icon_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    icon_.uCallbackMessage = trayMessage;
    icon_.hIcon = LoadIconW(nullptr, IDI_APPLICATION); // Shared icon; no DestroyIcon.
    if (!icon_.hIcon) {
        reportError(window_, L"Could not load the notification icon.", GetLastError());
        return 1;
    }
    wcscpy_s(icon_.szTip, L"Yeet - local development tools");
    if (!addIcon()) return 1;

    MSG message{};
    for (;;) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result == -1) {
            reportError(window_, L"The Yeet message loop failed.", GetLastError());
            return 1;
        }
        if (result == 0) return static_cast<int>(message.wParam);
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
    UniqueMenu menu(CreatePopupMenu());
    if (!menu ||
        !AppendMenuW(menu.get(), MF_STRING, startCommand, L"Start Services") ||
        !AppendMenuW(menu.get(), MF_STRING, stopCommand, L"Stop Services") ||
        !AppendMenuW(menu.get(), MF_STRING, restartCommand, L"Restart Services") ||
        !AppendMenuW(menu.get(), MF_STRING, statusCommand, L"Status") ||
        !AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr) ||
        !AppendMenuW(menu.get(), MF_STRING, exitCommand, L"Exit Yeet")) {
        reportError(window, L"Could not create the Yeet menu.", GetLastError());
        return;
    }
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
    case startCommand: showResult(window, services_.startAll()); break;
    case stopCommand: showResult(window, services_.stopAll()); break;
    case restartCommand: showResult(window, services_.restartAll()); break;
    case statusCommand: showResult(window, services_.status()); break;
    case exitCommand: DestroyWindow(window); break;
    default: break; // Menu dismissed.
    }
}

LRESULT Tray::handleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == taskbarCreated_) {
        iconAdded_ = false; // Explorer lost all previous notification icons.
        if (!addIcon()) {
            DestroyWindow(window);
            PostQuitMessage(1);
        }
        return 0;
    }
    switch (message) {
    case trayMessage:
        if (HIWORD(lParam) != icon_.uID) return 0;
        if (LOWORD(lParam) == WM_CONTEXTMENU) showMenu(window);
        else if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT)
            showResult(window, services_.status());
        return 0;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam) DestroyWindow(window);
        return 0;
    case WM_DESTROY:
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
