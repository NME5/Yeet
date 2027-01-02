#pragma once
#include "../core/ConfigManager.h"
#include "../core/ServiceManager.h"
#include <array>
#include <functional>
#include <memory>
#include <thread>

namespace yeet {
inline constexpr UINT dashboardOperationFinishedMessage = WM_APP + 22;

class Dashboard {
  public:
    Dashboard(HINSTANCE instance, ServiceManager& services) noexcept;
    ~Dashboard();
    Dashboard(const Dashboard&) = delete;
    Dashboard& operator=(const Dashboard&) = delete;

    bool show();
    bool showServiceSettings(std::wstring_view service);
    void refresh();
    void refreshLogs();
    void setSites(std::vector<ProjectSite> sites);
    bool busy() const noexcept { return busy_; }
    void setNotificationWindow(HWND window) noexcept { notificationWindow_ = window; }
    void waitForOperation();
    bool translate(const MSG& message);

  private:
    enum class Page {
        Services,
        Sites,
        Databases,
        Settings
    };
    enum class Action {
        None,
        Disabled,
        Navigate,
        Back,
        Forward,
        Refresh,
        Inspector,
        Search,
        Clear,
        Minimize,
        Maximize,
        Close,
        Folder,
        StartAll,
        StopAll,
        Row,
        Toggle,
        Restart,
        More,
        Open,
        Reveal,
        Scroll,
        LogScroll,
        ResizeLog,
        Report,
        SaveSettings,
        ToggleAccessLog
    };
    struct Target {
        Action action = Action::None;
        int index = 0;
        bool operator==(const Target&) const = default;
    };
    struct Item {
        std::wstring key, name, type, version, address, port, pid;
        std::filesystem::path directory;
        bool site = false, running = false, phpMyAdmin = false;
        std::wstring error;
    };
    struct View;
    struct Graphics;
    static LRESULT CALLBACK windowProc(HWND, UINT, WPARAM, LPARAM) noexcept;
    LRESULT handleMessage(HWND, UINT, WPARAM, LPARAM);
    void theme();
    void resize();
    void paint();
    void invalidate();
    void filter();
    struct Location {
        Page page;
        std::wstring selected, query;
        int first;
    };
    Location location() const;
    void restore(const Location& destination);
    void navigate(Page page);
    void select(int row);
    void scroll(int first);
    void scrollLogs(int first, bool animated = false);
    Target hit(POINT point) const;
    void activate(Target target);
    void menu(int row, POINT screen);
    void open(const std::wstring& path);
    void beginOperation(Operation operation, std::wstring service, std::wstring version = {});
    void finishOperation();
    void runOperation(std::wstring message, std::function<ServiceResult()> work);
    void saveSettings();
    void showSettingsValues();
    void updateSettingsControls();
    bool settingsEdit(HWND control) const noexcept;

    HINSTANCE instance_;
    ServiceManager& services_;
    HWND window_ = nullptr, notificationWindow_ = nullptr, search_ = nullptr;
    ATOM windowClass_ = 0;
    std::array<HWND, 6> settingsEdits_{};
    bool accessLogEdit_ = false;
    HFONT searchFont_ = nullptr;
    HBRUSH searchBrush_ = nullptr;
    UINT dpi_ = 96;
    bool dark_ = false, mica_ = false, inspector_ = true;
    std::unique_ptr<Graphics> graphics_;
    std::unique_ptr<View> view_;
    std::filesystem::path root_;
    AppSettings settings_;
    std::vector<Item> items_;
    std::vector<ProjectSite> sites_;
    std::vector<std::wstring> logLines_;
    std::vector<int> filtered_;
    Page page_ = Page::Services;
    std::vector<Location> back_, forward_;
    std::wstring selected_, query_, message_, report_;
    Target hover_, pressed_;
    int first_ = 0, wheel_ = 0, dragOffset_ = 0, activityHeight_ = 142;
    int logFirst_ = 0, logWheel_ = 0, logDragOffset_ = 0;
    float logScrollPosition_ = 0.0f;
    bool busy_ = false, savingSettings_ = false;
    std::wstring busyService_, progress_;
    std::thread operationThread_;
    ServiceResult result_{};
};
} // namespace yeet
