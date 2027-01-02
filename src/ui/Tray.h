#pragma once

#include "../core/ServiceManager.h"
#include "Dashboard.h"
#include "../core/Win32.h"
#include "../core/FileWatcher.h"
#include <shellapi.h>

namespace yeet {

class Tray {
public:
    Tray(HINSTANCE instance, ServiceManager& services) noexcept;
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;
    int run();
private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept;
    LRESULT handleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    bool addIcon();
    void removeIcon() noexcept;
    void showMenu(HWND window);
    void showResult(HWND window, ServiceResult result) const;
    void refreshSites();

    HINSTANCE instance_;
    ServiceManager& services_;
    Dashboard dashboard_;
    UniqueHandle instanceMutex_;
    HWND window_ = nullptr;
    ATOM windowClass_ = 0;
    UINT taskbarCreated_ = 0;
    NOTIFYICONDATAW icon_{};
    bool iconAdded_ = false;
    bool servicesStopped_ = false;
    bool siteChangePending_ = false;
    FileWatcher watcher_;
};

} // namespace yeet
