#include "Dashboard.h"
#include "../../resources/resource.h"
#include "Graphics.h"
#include "../core/Log.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <stdexcept>

namespace yeet {
namespace {
using namespace ui;
using std::to_wstring;
using std::wstring;
using std::wstring_view;
constexpr wchar_t className[] = L"Yeet.DashboardWindow";
constexpr UINT finished = WM_APP + 21;
constexpr UINT_PTR spinner = 1, activityTimer = 2, logScrollTimer = 3;
constexpr int side = 184, bar = 58, footer = 32, rowHeight = 46;
constexpr int activityLines = 4;
constexpr int settingsTop = bar + 45, settingsRow = 34, settingsFieldWidth = 88;
constexpr const wchar_t* settingLabels[] = {L"Nginx HTTP port", L"PHP FastCGI port", L"MySQL port",
    L"Upload request limit (MiB)", L"FastCGI read timeout (seconds)", L"PHP workers"};
constexpr const wchar_t* pages[] = {L"Services", L"Sites", L"Databases", L"Settings"};
constexpr const wchar_t* symbols[] = {L"\uE950", L"\uE774", L"\uEEDA", L"\uE713"};
constexpr const wchar_t* locations[] = {L"www", L"config", L"logs"};
constexpr const wchar_t* labels[] = {L"Projects", L"Config", L"Logs"};

Box box(int x, int y, int w, int h) {
    return D2D1::RectF(float(x), float(y), float(x + w), float(y + h));
}
struct Runtime {
    const wchar_t* key;
    const wchar_t* name;
    const wchar_t* type;
    unsigned short AppSettings::* port;
    Color tint;
};
constexpr Runtime runtimes[] = {{L"nginx", L"Nginx", L"Web server", &AppSettings::httpPort, 0x159b66},
                                {L"php", L"PHP", L"FastCGI", &AppSettings::fastcgiPort, 0x7161ce},
                                {L"mysql", L"MySQL", L"Database", &AppSettings::mysqlPort, 0x087dce},
                                {L"mariadb", L"MariaDB", L"Database", &AppSettings::mariaDbPort, 0x14848c},
                                {L"postgresql", L"PostgreSQL", L"Database", &AppSettings::postgresqlPort, 0x4764ac}};
bool contains(const wstring& value, const wstring& term) {
    return term.empty() || (!value.empty() &&
                            FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE, value.c_str(),
                                            -1, term.c_str(), -1, nullptr, nullptr, nullptr, 0) >= 0);
}
} // namespace

struct Dashboard::Graphics : GraphicsBase<ID2D1HwndRenderTarget> {
    void release() {
        logo.Reset();
        brush.Reset();
        canvas.Reset();
    }
    ComPtr<ID2D1Bitmap> logo;

    void loadLogo(HWND hwnd) {
        constexpr int size = 64;
        const auto image = static_cast<HICON>(LoadImageW(
            reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE)),
            MAKEINTRESOURCEW(IDI_YEET), IMAGE_ICON, size, size, LR_SHARED));
        if (!image) return;

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size;
        info.bmiHeader.biHeight = -size;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* pixels = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        if (!dc) return;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (bitmap) {
            const auto previous = SelectObject(dc, bitmap);
            ZeroMemory(pixels, size * size * 4);
            if (DrawIconEx(dc, 0, 0, image, size, size, 0, nullptr, DI_NORMAL)) {
                GdiFlush();
                canvas->CreateBitmap(D2D1::SizeU(size, size), pixels, size * 4,
                    D2D1::BitmapProperties(D2D1::PixelFormat(
                        DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                    logo.GetAddressOf());
            }
            SelectObject(dc, previous);
            DeleteObject(bitmap);
        }
        DeleteDC(dc);
    }

    void begin(HWND hwnd, UINT dpi, bool glass) {
        if (!canvas) {
            RECT r{};
            GetClientRect(hwnd, &r);
            const auto props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                  glass ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
                float(dpi), float(dpi));
            check(factory->CreateHwndRenderTarget(
                props, D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(UINT(r.right), UINT(r.bottom))),
                canvas.GetAddressOf()));
            check(canvas->CreateSolidColorBrush(D2D1::ColorF(p.ink), brush.GetAddressOf()));
            loadLogo(hwnd);
        }
        canvas->BeginDraw();
        canvas->Clear(D2D1::ColorF(p.paper));
    }
    void database(Box rect, Color c) {
        const float cx = (rect.left + rect.right) * .5f, cy = (rect.top + rect.bottom) * .5f;
        const float scale = (rect.bottom - rect.top) / 26;
        const float rx = 6 * scale, ry = 2.3f * scale;
        const float stroke = 1.45f * scale;
        canvas->DrawEllipse(D2D1::Ellipse({cx, cy - 5 * scale}, rx, ry), ink(c), stroke);
        for (float sign : {-1.f, 1.f})
            canvas->DrawLine({cx + sign * rx, cy - 5 * scale}, {cx + sign * rx, cy + 5 * scale}, ink(c), stroke);
        for (float y : {cy, cy + 5 * scale}) {
            canvas->PushAxisAlignedClip({cx - rx - stroke, y, cx + rx + stroke, y + ry + stroke},
                                        D2D1_ANTIALIAS_MODE_ALIASED);
            canvas->DrawEllipse(D2D1::Ellipse({cx, y}, rx, ry), ink(c), stroke);
            canvas->PopAxisAlignedClip();
        }
    }
    void polygon(std::initializer_list<D2D1_POINT_2F> points, Color color) {
        if (points.size() < 3) return;
        ComPtr<ID2D1PathGeometry> shape;
        check(factory->CreatePathGeometry(shape.GetAddressOf()));
        ComPtr<ID2D1GeometrySink> sink;
        check(shape->Open(sink.GetAddressOf()));
        auto point = points.begin();
        sink->BeginFigure(*point++, D2D1_FIGURE_BEGIN_FILLED);
        for (; point != points.end(); ++point)
            sink->AddLine(*point);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close());
        canvas->FillGeometry(shape.Get(), ink(color));
    }
    void sailboat(Box rect) {
        const float width = rect.right - rect.left, height = rect.bottom - rect.top;
        if (width < 2 || height < 2) return;
        const float mastX = rect.left + width * .69f;
        const float smallMastX = rect.left + width * .34f;
        const float topY = rect.top + height * .05f;
        const float smallTopY = rect.top + height * .34f;
        const float deckY = rect.top + height * .77f;
        const float hullY = rect.top + height * .91f;
        polygon({{mastX, topY}, {mastX, deckY}, {rect.left + width * .27f, deckY}}, 0xd8e3f5);
        polygon({{mastX, topY}, {rect.right - width * .05f, deckY - height * .03f}, {mastX, deckY}}, 0x7185c1);
        polygon({{smallMastX, smallTopY}, {rect.left + width * .15f, deckY}, {smallMastX, deckY}}, 0xf4a019);
        polygon({{rect.left + width * .14f, deckY}, {rect.right - width * .08f, deckY},
                 {rect.right - width * .22f, hullY}, {rect.left + width * .27f, hullY}}, 0x263d68);
        const float stroke = std::max(.8f, std::min(width, height) * .055f);
        canvas->DrawLine({mastX, topY}, {mastX, deckY}, ink(0x273b62), stroke);
        canvas->DrawLine({smallMastX, smallTopY}, {smallMastX, deckY}, ink(0x273b62), stroke);
        canvas->DrawLine({rect.left + width * .14f, deckY},
                         {rect.right - width * .08f, deckY}, ink(0x273b62), stroke);
    }
    void tile(int x, int y, int size, const Item& item) {
        if (item.site) {
            if (item.phpMyAdmin) {
                fill(box(x, y, size, size), 0x086bdc, size * .22f);
                const int inset = std::max(3, size / 6);
                const int headerHeight = std::max(3, size / 7);
                fill(box(x + inset, y + inset, size - inset * 2, size - inset * 2), 0xffffff, size * .10f);
                fill(box(x + inset, y + inset, size - inset * 2, headerHeight), 0xdceafc, size * .08f);
                sailboat(box(x + inset + 2, y + inset + headerHeight + 2,
                             size - inset * 2 - 4, size - inset * 2 - headerHeight - 4));
            } else {
                fill(box(x, y + size / 6, size / 2, size / 2), 0x318fe0, size * .09f);
                fill(box(x, y + size / 4, size, 2 * size / 3), 0x50b3fb, size * .10f);
                fill(box(x + 1, y + size / 4, size - 2, 2), 0x96dafa, 1);
            }
            return;
        }
        for (const auto& runtime : runtimes)
            if (item.key == runtime.key) {
                auto rect = box(x, y, size, size);
                fill(rect, runtime.tint, size * .25f);
                if (item.type == L"Database") {
                    database(rect, 0xffffff);
                } else
                    center(rect, item.key == L"php" ? L"\uE943" : L"\uE774", 0xffffff, size > 32 ? largeIcon : icon);
            }
    }
    void spin(int x, int y) {
        const int phase = int((GetTickCount64() / 80) % 12);
        for (int i = 0; i < 12; ++i) {
            const float a = float(i + phase) * .523599f;
            const float dx = std::cos(a), dy = std::sin(a);
            canvas->DrawLine({float(x) + dx * 4, float(y) + dy * 4}, {float(x) + dx * 7, float(y) + dy * 7},
                             ink(p.accent, .12f + .08f * float(i)), 1.8f);
        }
    }
};

struct Dashboard::View {
    struct Area {
        Box rect;
        Target target;
    };
    std::vector<Area> areas;
    int width = 0, height = 0, top = 0, capacity = 1, thumbY = 0, travel = 0, logTop = 0;
    Box search{}, logTrack{};
    int logThumbY = 0, logThumbHeight = 0, logTravel = 0, logVisibleLines = activityLines;
    bool details = false;
    int end = 0;
};

Dashboard::Dashboard(HINSTANCE instance, ServiceManager& services) noexcept
    : instance_(instance), services_(services) {}
Dashboard::~Dashboard() {
    waitForOperation();
    if (window_)
        DestroyWindow(window_);
    if (windowClass_)
        UnregisterClassW(className, instance_);
    if (searchFont_)
        DeleteObject(searchFont_);
    if (searchBrush_)
        DeleteObject(searchBrush_);
}

void Dashboard::theme() {
    DWORD value = 1, bytes = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &bytes);
    dark_ = value == 0;
    graphics_->p = dark_ ? night : light;
    const BOOL dark = dark_;
    DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_MAINWINDOW;
    MARGINS margins{MulDiv(side, dpi_, 96), 0, 0, 0};
    mica_ = SUCCEEDED(DwmSetWindowAttribute(window_, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop))) &&
            SUCCEEDED(DwmExtendFrameIntoClientArea(window_, &margins));
    graphics_->release();
    if (searchBrush_)
        DeleteObject(searchBrush_);
    searchBrush_ = CreateSolidBrush(rgb(graphics_->p.field));
    HFONT font = CreateFontW(-MulDiv(14, dpi_, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SendMessageW(search_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    for (HWND edit : settingsEdits_) SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    if (searchFont_)
        DeleteObject(searchFont_);
    searchFont_ = font;
    resize();
}

bool Dashboard::show() {
    if (!window_) {
        root_ = ConfigLoader::defaultPath().parent_path();
        graphics_ = std::make_unique<Graphics>();
        view_ = std::make_unique<View>();
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance_;
        wc.lpfnWndProc = windowProc;
        wc.lpszClassName = className;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_YEET));
        if (!windowClass_)
            windowClass_ = RegisterClassExW(&wc);
        if (!windowClass_)
            return false;
        dpi_ = GetDpiForSystem();
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int w = std::min<int>(work.right - work.left, MulDiv(1110, dpi_, 96));
        const int h = std::min<int>(work.bottom - work.top, MulDiv(680, dpi_, 96));
        window_ = CreateWindowExW(0, className, L"Yeet", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2, w, h, nullptr,
                                  nullptr, instance_, this);
        if (!window_)
            return false;
        dpi_ = GetDpiForWindow(window_);
        search_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 1, 1, window_,
                                  nullptr, instance_, nullptr);
        if (!search_) {
            DestroyWindow(window_);
            return false;
        }
        for (auto& edit : settingsEdits_) {
            edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_RIGHT | ES_AUTOHSCROLL,
                0, 0, 1, 1, window_, nullptr, instance_, nullptr);
            if (!edit) {
                DestroyWindow(window_);
                return false;
            }
            SendMessageW(edit, EM_SETLIMITTEXT, 5, 0);
            SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(4, 4));
        }
        settings_ = services_.settings();
        showSettingsValues();
        SetWindowPos(window_, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(search_, EM_SETLIMITTEXT, 128, 0);
        theme();
    }
    refresh();
    refreshLogs();
    ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window_);
    UpdateWindow(window_);
    return true;
}

bool Dashboard::showServiceSettings(std::wstring_view service) {
    const size_t portIndex = service == L"nginx" ? 0 : service == L"php" ? 1 : service == L"mysql" ? 2 : settingsEdits_.size();
    if (portIndex >= settingsEdits_.size() || !show())
        return false;
    navigate(Page::Settings);
    settings_ = services_.settings();
    showSettingsValues();
    SetFocus(settingsEdits_[portIndex]);
    SendMessageW(settingsEdits_[portIndex], EM_SETSEL, 0, -1);
    return true;
}

void Dashboard::invalidate() {
    if (window_)
        InvalidateRect(window_, nullptr, FALSE);
}

void Dashboard::resize() {
    if (!window_ || !search_ || IsIconic(window_))
        return;
    RECT r{};
    GetClientRect(window_, &r);
    auto& v = *view_;
    v.width = MulDiv(r.right, 96, dpi_);
    v.height = MulDiv(r.bottom, 96, dpi_);
    if (graphics_->canvas && FAILED(graphics_->canvas->Resize(D2D1::SizeU(UINT(r.right), UINT(r.bottom)))))
        graphics_->release();
    const int sw = std::clamp(v.width - 650, 138, 228);
    v.search = box(v.width - 112 - sw, 14, sw, 30);
    const auto px = [this](int n) { return MulDiv(n, dpi_, 96); };
    MoveWindow(search_, px(int(v.search.left) + 29), px(20), px(sw - 54), px(19), TRUE);
    v.details = inspector_ && v.width >= 966 && page_ != Page::Settings && v.height >= 526;
    v.end = v.width - (v.details ? 236 : 0);
    for (size_t i = 0; i < settingsEdits_.size(); ++i) {
        const int y = settingsTop + static_cast<int>(i) * settingsRow;
        MoveWindow(settingsEdits_[i], px(v.end - 24 - settingsFieldWidth), px(y + 7),
            px(settingsFieldWidth), px(19), TRUE);
    }
    updateSettingsControls();
    v.top = bar + 64 + 32;
    if (page_ == Page::Services) {
        constexpr int minimumLogHeight = 96;
        constexpr int minimumServiceHeight = rowHeight + 70;
        const int maximumLogHeight = std::max(minimumLogHeight,
            v.height - footer - v.top - minimumServiceHeight);
        activityHeight_ = std::clamp(activityHeight_, minimumLogHeight, maximumLogHeight);
        v.logTop = v.height - footer - activityHeight_;
        v.logVisibleLines = std::max(1, (activityHeight_ - 46) / 20);
        const int maximumLogFirst = std::max(0, int(logLines_.size()) - v.logVisibleLines);
        logFirst_ = std::clamp(logFirst_, 0, maximumLogFirst);
        logScrollPosition_ = std::clamp(logScrollPosition_, 0.0f, float(maximumLogFirst));
    } else {
        v.logTop = v.height - footer;
    }
    v.capacity = std::max(1, (v.logTop - v.top - 5) / rowHeight);
    first_ = std::clamp(first_, 0, std::max(0, int(filtered_.size()) - v.capacity));
    v.areas.clear();
    invalidate();
}

void Dashboard::setSites(std::vector<ProjectSite> sites) {
    sites_ = std::move(sites);
    if (window_)
        refresh();
}

void Dashboard::refresh() {
    if (busy_ || !window_)
        return;
    const auto current = services_.settings();
    const bool settingsChanged = current.httpPort != settings_.httpPort || current.fastcgiPort != settings_.fastcgiPort ||
        current.mysqlPort != settings_.mysqlPort || current.web != settings_.web;
    settings_ = current;
    if (settingsChanged) showSettingsValues();
    items_.clear();
    const auto names = services_.serviceNames();
    for (const auto& runtime : runtimes) {
        if (std::find(names.begin(), names.end(), runtime.key) == names.end())
            continue;
        Item item;
        item.key = runtime.key;
        item.name = runtime.name;
        item.type = runtime.type;
        item.port = to_wstring(settings_.*runtime.port);
        item.address = L"127.0.0.1:" + item.port;
        item.version = settings_.activeVersions[item.key];
        item.directory = root_ / L"bin" / item.key;
        if (item.version == L"default")
            item.version = L"Default";
        else
            item.directory /= item.version;
        const auto state = services_.command(Operation::Status, item.key);
        if (state.exitCode)
            item.error = state.message;
        else if (const auto pos = state.message.find(L" PID "); pos != wstring::npos) {
            item.pid = state.message.substr(pos + 5);
            item.pid = item.pid.substr(0, item.pid.find_first_not_of(L"0123456789"));
            item.running = true;
        }
        items_.push_back(std::move(item));
    }
    for (const auto& s : sites_) {
        Item item;
        item.site = true;
        item.key = s.phpMyAdmin ? L"tool/phpmyadmin" : L"site/" + s.domain;
        item.phpMyAdmin = s.phpMyAdmin;
        item.name = s.name;
        item.type = item.phpMyAdmin ? L"Database manager" :
            s.documentRoot == s.directory ? L"Project" : L"Public folder";
        item.address = ConfigManager::siteAddress(s, settings_.httpPort);
        item.directory = s.directory;
        items_.push_back(std::move(item));
    }
    filter();
}

void Dashboard::refreshLogs() {
    auto lines = recentLogLines(64);
    if (lines == logLines_)
        return;
    const int visibleLines = view_ ? view_->logVisibleLines : activityLines;
    const int previousMaximum = std::max(0, int(logLines_.size()) - visibleLines);
    const bool followedTail = logFirst_ >= previousMaximum;
    logLines_ = std::move(lines);
    const int maximum = std::max(0, int(logLines_.size()) - visibleLines);
    logFirst_ = followedTail ? maximum : std::clamp(logFirst_, 0, maximum);
    if (followedTail) {
        logScrollPosition_ = float(logFirst_);
        if (window_) KillTimer(window_, logScrollTimer);
    } else {
        logScrollPosition_ = std::clamp(logScrollPosition_, 0.0f, float(maximum));
        if (window_ && std::abs(logScrollPosition_ - float(logFirst_)) > .025f)
            SetTimer(window_, logScrollTimer, 16, nullptr);
    }
    invalidate();
}

void Dashboard::filter() {
    filtered_.clear();
    int current = -1;
    for (int i = 0; i < int(items_.size()); ++i) {
        const auto& a = items_[i];
        if (page_ == Page::Settings || (page_ == Page::Sites) != a.site ||
            (page_ == Page::Databases && a.type != L"Database"))
            continue;
        if (!query_.empty() && !contains(a.name, query_) && !contains(a.address, query_) &&
            !contains(a.version, query_) && !contains(a.type, query_) && !contains(a.pid, query_))
            continue;
        if (a.key == selected_)
            current = int(filtered_.size());
        filtered_.push_back(i);
    }
    if (current < 0)
        current = 0;
    select(current);
}

void Dashboard::scroll(int first) {
    first_ = std::clamp(first, 0, std::max(0, int(filtered_.size()) - view_->capacity));
    invalidate();
}
void Dashboard::scrollLogs(int first, bool animated) {
    const int visibleLines = view_ ? view_->logVisibleLines : activityLines;
    const int maximum = std::max(0, int(logLines_.size()) - visibleLines);
    const int next = std::clamp(first, 0, maximum);
    if (next != logFirst_) {
        logFirst_ = next;
        if (animated && window_)
            SetTimer(window_, logScrollTimer, 16, nullptr);
        else {
            logScrollPosition_ = float(logFirst_);
            if (window_) KillTimer(window_, logScrollTimer);
        }
        invalidate();
    }
}
void Dashboard::select(int row) {
    if (filtered_.empty()) {
        selected_.clear();
        scroll(0);
        return;
    }
    row = std::clamp(row, 0, int(filtered_.size()) - 1);
    selected_ = items_[filtered_[row]].key;
    scroll(std::clamp(first_, row - view_->capacity + 1, row));
}
Dashboard::Location Dashboard::location() const {
    return {page_, selected_, query_, first_};
}

void Dashboard::navigate(Page page) {
    if (page_ == page)
        return;
    if (back_.size() >= 64)
        back_.erase(back_.begin());
    back_.push_back(location());
    forward_.clear();
    restore({page, {}, {}, 0});
}

void Dashboard::restore(const Location& destination) {
    SetFocus(window_);
    page_ = destination.page;
    wheel_ = 0;
    // SetWindowText sends EN_CHANGE synchronously, resetting the selection and scroll.
    SetWindowTextW(search_, destination.query.c_str());
    query_ = destination.query;
    ShowWindow(search_, query_.empty() ? SW_HIDE : SW_SHOWNA);
    resize();
    selected_ = destination.selected;
    filter();
    scroll(destination.first);
}

void Dashboard::paint() {
    PAINTSTRUCT ps{};
    BeginPaint(window_, &ps);
    struct End {
        HWND w;
        PAINTSTRUCT& ps;
        ~End() { EndPaint(w, &ps); }
    } endPaint{window_, ps};
    if (!search_ || IsIconic(window_) || !IsWindowVisible(window_))
        return;
    auto& v = *view_;
    auto& g = *graphics_;
    const auto& p = g.p;
    const int w = v.width, h = v.height, right = v.end, left = side + 20, edge = right - 20;
    const int count = int(filtered_.size());
    const bool sites = page_ == Page::Sites, settings = page_ == Page::Settings;
    int running = 0, total = 0;
    const Item* selected = nullptr;
    int selectedIndex = -1;
    for (const auto& item : items_)
        if (!item.site) {
            ++total;
            if (item.running)
                ++running;
        }
    for (int i = 0; i < count; ++i)
        if (items_[filtered_[i]].key == selected_) {
            selected = &items_[filtered_[i]];
            selectedIndex = i;
            break;
        }
    g.begin(window_, dpi_, mica_);
    v.areas.clear();
    auto area = [&](Box b, Target t) { v.areas.push_back({b, t}); };
    auto tool = [&](Box b, Target t, wstring_view glyph, bool enabled = true, bool active = false, int glyphFont = icon) {
        if (enabled) {
            area(b, t);
            if (hover_ == t || active)
                g.fill(b, active ? p.selection : p.hover, 6);
        }
        g.center(b, glyph, !enabled ? p.line : active ? p.accent : p.ink, glyphFont);
    };
    auto historyTool = [&](Box b, Action action, wstring_view glyph, bool enabled) {
        // Reserve disabled buttons too, so they never act as a draggable caption.
        if (!enabled)
            area(b, {Action::Disabled});
        tool(b, {action}, glyph, enabled);
    };
    auto button = [&](Box b, Target t, wstring_view s, bool primary = false, bool enabled = true,
                      bool loading = false) {
        if (enabled)
            area(b, t);
        const bool hot = enabled && hover_ == t;
        g.buttonBackground(b, primary, enabled, hot);
        if (loading) {
            g.spin(int(b.left) + 14, int((b.top + b.bottom) / 2));
            b.left += 17;
        }
        g.buttonLabel(b, s, primary, enabled);
    };
    auto rule = [&](int x, int y, int width) { g.fill(box(x, y, width, 1), p.line); };
    if (mica_) {
        g.canvas->PushAxisAlignedClip(box(0, 0, side, h), D2D1_ANTIALIAS_MODE_ALIASED);
        g.canvas->Clear(D2D1::ColorF(p.sidebar, .58f));
        g.canvas->PopAxisAlignedClip();
    } else
        g.fill(box(0, 0, side, h), p.sidebar);
    g.fill(box(side - 1, 0, 1, h), p.line);
    if (g.logo) g.canvas->DrawBitmap(g.logo.Get(), box(16, 10, 38, 38));
    g.label(box(59, 11, 112, 34), L"Yeet", p.ink, title);
    g.label(box(21, bar + 5, 145, 24), L"Favorites", p.muted, captionFont);
    auto nav = [&](int y, Target t, wstring_view glyph, wstring_view label, bool active) {
        const Box b = box(10, y, side - 20, 34);
        area(b, t);
        if (active || hover_ == t)
            g.fill(b, active ? p.selection : p.hover, 7);
        if (t == Target{Action::Navigate, 2})
            g.database(box(18, y + 3, 25, 28), p.accent);
        else
            g.center(box(18, y, 25, 34), glyph, p.accent, icon);
        g.label(box(50, y, 121, 34), label, p.ink, active ? medium : regular);
    };
    for (int i = 0; i < 3; ++i)
        nav(90 + i * 36, {Action::Navigate, i}, symbols[i], pages[i], int(page_) == i);
    g.label(box(21, 213, 145, 24), L"Locations", p.muted, captionFont);
    for (int i = 0; i < 3; ++i)
        nav(240 + i * 36, {Action::Folder, i}, L"\uE8B7", labels[i], false);
    nav(h - 49, {Action::Navigate, 3}, symbols[3], pages[3], settings);

    g.fill(box(side, 0, w - side, bar), p.panel);
    rule(side, bar - 1, w - side);
    historyTool(box(side + 10, 14, 28, 30), Action::Back, L"\uE76B", !back_.empty());
    historyTool(box(side + 39, 14, 28, 30), Action::Forward, L"\uE76C", !forward_.empty());
    g.label(box(side + 81, 0, 143, bar), pages[int(page_)], p.ink, title);
    const int sx = settings ? w - 82 : int(v.search.left);
    tool(box(sx - 78, 14, 32, 30), {Action::Refresh}, L"\uE72C", !busy_);
    if (!settings && w >= 966 && h >= 526)
        tool(box(sx - 41, 14, 32, 30), {Action::Inspector}, L"\uE8A1", true, v.details);
    if (!settings) {
        g.fill(v.search, p.field, 8);
        area(v.search, {Action::Search});
        g.center(box(sx + 3, 14, 25, 30), L"\uE721", p.muted, icon);
        if (!IsWindowVisible(search_))
            g.label(box(sx + 30, 14, 100, 30), L"Search", p.muted);
        if (!query_.empty())
            tool(box(int(v.search.right) - 25, 16, 24, 26), {Action::Clear}, L"\uE711");
        if (GetFocus() == search_)
            g.canvas->DrawRoundedRectangle(D2D1::RoundedRect(v.search, 8, 8), g.ink(p.accent), 1.6f);
    }
    constexpr int controlSize = 28;
    constexpr int controlTop = (bar - controlSize) / 2;
    tool(box(w - 97, controlTop, controlSize, controlSize), {Action::Minimize}, L"\uE921", true, false, windowIcon);
    tool(box(w - 67, controlTop, controlSize, controlSize), {Action::Maximize}, IsZoomed(window_) ? L"\uE923" : L"\uE922", true, false, windowIcon);
    tool(box(w - 37, controlTop, controlSize, controlSize), {Action::Close}, L"\uE8BB", true, false, windowIcon);

    const wstring summary = to_wstring(running) + L" of " + to_wstring(total) + L" running";
    const auto projectCount = std::count_if(sites_.begin(), sites_.end(), [](const auto& site) { return !site.phpMyAdmin; });
    const wstring projects = to_wstring(projectCount) + (projectCount == 1 ? L" site" : L" sites");
    if (settings) {
        g.label(box(left, bar + 8, 350, 32), L"Local environment", p.ink, title);
        const auto environment = L"." + settings_.tld + (settings_.autoStart ? L"   ·   Auto start on" : L"   ·   Auto start off");
        g.label(box(left + 360, bar + 8, edge - left - 360, 32), environment, p.muted, captionFont,
            DWRITE_TEXT_ALIGNMENT_TRAILING);
        for (int i = 0; i < int(std::size(settingLabels)); ++i) {
            const int y = settingsTop + i * settingsRow;
            g.label(box(left, y, 340, settingsRow), settingLabels[i], p.ink);
            const auto field = box(edge - settingsFieldWidth - 8, y + 3, settingsFieldWidth + 8, 27);
            g.fill(field, p.field, 5);
            rule(left, y + settingsRow - 1, edge - left);
        }
        const int logY = settingsTop + int(settingsEdits_.size()) * settingsRow;
        g.label(box(left, logY, 340, settingsRow), L"Nginx access log", p.ink);
        button(box(edge - 96, logY + 3, 96, 27), {Action::ToggleAccessLog}, accessLogEdit_ ? L"On" : L"Off",
            accessLogEdit_, !busy_);
        g.label(box(left, logY + 33, edge - left, 23), L"Stop the affected services before saving changes.", p.muted, captionFont);
        const int buttonY = logY + 59;
        button(box(left, buttonY, 136, 32), {Action::Folder, 3}, L"Open yeet.ini", false, !busy_);
        button(box(left + 147, buttonY, 108, 32), {Action::Folder, 2}, L"Open logs");
        button(box(edge - 132, buttonY, 132, 32), {Action::SaveSettings},
            savingSettings_ ? L"Saving…" : L"Save settings", true, !busy_, savingSettings_);
        const wstring boldCredit = L"Yeet v" YEET_VERSION;
        const wstring credit = boldCredit + L" by Timothy Juwono";
        ComPtr<IDWriteTextLayout> creditLayout;
        if (SUCCEEDED(g.write->CreateTextLayout(credit.c_str(), UINT32(credit.size()),
                g.fonts[regular].Get(), float(edge - left), 30.0f, creditLayout.GetAddressOf()))) {
            const DWRITE_TEXT_RANGE boldRange{0, UINT32(boldCredit.size())};
            if (SUCCEEDED(creditLayout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, boldRange)))
                g.canvas->DrawTextLayout(D2D1::Point2F(float(left), float(buttonY + 32)), creditLayout.Get(),
                                         g.ink(p.muted), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else {
        const int y = v.top - 96;
        const bool all = busy_ && busyService_.empty();
        if (sites) {
            g.label(box(left, y, edge - left - 150, 64), projects + L" in www", p.ink, medium);
            button(box(edge - 112, y + 16, 112, 31), {Action::Folder, 0}, L"Open www");
        } else {
            g.label(box(left, y, edge - left - 221, 64), page_ == Page::Databases ? L"Database servers" : summary,
                    p.ink, medium);
            if (page_ == Page::Databases) {
                const auto databaseTool = std::find_if(sites_.begin(), sites_.end(), [](const auto& site) { return site.phpMyAdmin; });
                if (databaseTool != sites_.end())
                    button(box(edge - 137, y + 16, 137, 31), {Action::Open, -1}, L"Open phpMyAdmin", true);
            } else {
                button(box(edge - 215, y + 16, 104, 31), {Action::StopAll},
                       all && progress_ == L"Stopping" ? L"Stopping…" : L"Stop all", false, !busy_ && running > 0,
                       all && progress_ == L"Stopping");
                button(box(edge - 103, y + 16, 103, 31), {Action::StartAll},
                       all && progress_ == L"Starting" ? L"Starting…" : L"Start all", true, !busy_ && running < total,
                       all && progress_ == L"Starting");
            }
        }
        const int usable = edge - left;
        const int version = left + usable * 34 / 100, port = left + usable * 54 / 100,
                  status = edge - usable * 32 / 100;
        const int top = v.top;
        const int addr = left + usable * 43 / 100;
        rule(left, top - 32, usable);
        rule(left, top - 1, usable);
        g.label(box(left + 11, top - 32, 120, 32), L"Name", p.muted, captionFont);
        if (!sites) {
            g.label(box(version, top - 32, 90, 32), L"Version", p.muted, captionFont);
            g.label(box(port, top - 32, 60, 32), L"Port", p.muted, captionFont);
            g.label(box(status, top - 32, 85, 32), L"Status", p.muted, captionFont);
        } else
            g.label(box(addr, top - 32, 160, 32), L"Local address", p.muted, captionFont);
        for (int i = first_; i < std::min(count, first_ + v.capacity); ++i) {
            const auto& item = items_[filtered_[i]];
            const int ry = top + 4 + (i - first_) * rowHeight;
            const Box row = box(left, ry, usable, rowHeight - 2);
            const Target t{Action::Row, i};
            area(row, t);
            const bool chosen = i == selectedIndex;
            if (chosen || hover_ == t || i % 2)
                g.fill(row, chosen ? p.selection : hover_ == t ? p.field : p.stripe, 6);
            const int rh = rowHeight - 2;
            g.tile(left + 10, ry + 9, 26, item);
            g.label(box(left + 46, ry, (sites ? addr : version) - left - 54, rh), item.name, p.ink, medium);
            if (sites) {
                g.label(box(addr, ry, edge - addr - 46, rh), item.address, p.accent);
                tool(box(edge - 36, ry + 7, 30, 30), {Action::Open, i}, L"\uE8A7");
            } else {
                g.label(box(version, ry, port - version - 4, rh), item.version, p.muted);
                g.label(box(port, ry, status - port - 2, rh), item.port, p.muted);
                const bool pending = busy_ && !savingSettings_ && (all || busyService_ == item.key);
                if (pending)
                    g.spin(status + 6, ry + 22);
                else
                    g.dot(float(status + 5), float(ry + 22), 4,
                          !item.error.empty() ? p.red
                          : item.running      ? p.green
                                              : p.muted);
                g.label(box(status + 19, ry, edge - status - 58, rh),
                        pending               ? progress_
                        : !item.error.empty() ? L"Unknown"
                        : item.running        ? L"Running"
                                              : L"Stopped",
                        p.ink, captionFont);
                tool(box(edge - 36, ry + 7, 30, 30), {Action::More, i}, L"\uE712", !busy_);
            }
        }
        if (count == 0) {
            const int emptyBottom = page_ == Page::Services ? v.logTop : h - footer;
            const int cy = top + std::max(52, (emptyBottom - top) / 2 - 25);
            g.center(box(left, cy - 36, usable, 35), query_.empty() ? symbols[int(page_)] : L"\uE721", p.muted,
                     largeIcon);
            g.center(box(left, cy + 4, usable, 27),
                     !query_.empty() ? L"No matches"
                     : sites         ? L"No sites yet"
                                     : L"No services found",
                     p.ink, medium);
            g.center(box(left, cy + 30, usable, 22),
                     !query_.empty() ? L"Try another name or port."
                     : sites         ? L"Add a project folder to www."
                                     : L"Add a runtime to bin and rescan from the tray.",
                     p.muted, captionFont);
        }
        if (count > v.capacity) {
            const int track = v.capacity * rowHeight;
            const int thumb = std::max(22, track * v.capacity / count);
            v.travel = track - thumb;
            v.thumbY = top + 4 + first_ * v.travel / (count - v.capacity);
            g.fill(box(right - 10, v.thumbY, 5, thumb), p.muted, 2.5f, .65f);
            area(box(right - 17, v.thumbY, 16, thumb), {Action::Scroll});
        }

        if (page_ == Page::Services) {
            const Target splitter{Action::ResizeLog};
            area(box(side, v.logTop - 5, right - side, 10), splitter);
            const int logHeight = h - footer - v.logTop;
            g.fill(box(side, v.logTop, right - side, logHeight), p.panel, 8);
            g.fill(box(side, v.logTop, right - side, 1), p.line);
            g.label(box(left + 12, v.logTop + 5, usable - 130, 28), L"Activity log", p.ink, medium);
            button(box(edge - 104, v.logTop + 5, 104, 28), {Action::Folder, 2}, L"Open logs");
            if (logLines_.empty()) {
                g.label(box(left + 12, v.logTop + 35, usable - 24, 22),
                        L"No service activity yet.", p.muted, captionFont);
            } else {
                const int maximum = std::max(0, int(logLines_.size()) - v.logVisibleLines);
                const float scrollPosition = std::clamp(logScrollPosition_, 0.0f, float(maximum));
                const int firstLine = static_cast<int>(scrollPosition);
                const float offsetY = (scrollPosition - float(firstLine)) * 20.0f;
                const int visible = std::min(v.logVisibleLines + 1, int(logLines_.size()) - firstLine);
                const int lineWidth = usable - (logLines_.size() > v.logVisibleLines ? 40 : 24);
                const Box textArea = box(left + 12, v.logTop + 34, lineWidth,
                    h - footer - 8 - (v.logTop + 34));
                g.canvas->PushAxisAlignedClip(textArea, D2D1_ANTIALIAS_MODE_ALIASED);
                for (int i = 0; i < visible; ++i) {
                    const auto& line = logLines_[firstLine + i];
                    const Color color = line.find(L"[ERROR]") != wstring::npos ? p.red
                                      : line.find(L"[WARN]") != wstring::npos ? p.accent
                                      : line.find(L"[OK]") != wstring::npos ? p.green
                                                                            : p.muted;
                    g.label(box(left + 12, int(float(v.logTop + 34 + i * 20) - offsetY), lineWidth, 20),
                            line, color, captionFont);
                }
                g.canvas->PopAxisAlignedClip();
            }
            if (logLines_.size() > v.logVisibleLines) {
                const int trackTop = v.logTop + 35;
                const int trackHeight = h - footer - 8 - trackTop;
                const int maximum = int(logLines_.size()) - v.logVisibleLines;
                v.logThumbHeight = std::max(18, trackHeight * v.logVisibleLines / int(logLines_.size()));
                v.logTravel = trackHeight - v.logThumbHeight;
                const float scrollPosition = std::clamp(logScrollPosition_, 0.0f, float(maximum));
                v.logThumbY = trackTop + (maximum > 0
                    ? static_cast<int>(scrollPosition * float(v.logTravel) / float(maximum)) : 0);
                v.logTrack = box(edge - 9, trackTop, 5, trackHeight);
                g.fill(v.logTrack, p.line, 2.5f);
                const Box thumb = box(edge - 9, v.logThumbY, 5, v.logThumbHeight);
                g.fill(thumb, p.muted, 2.5f, hover_.action == Action::LogScroll ? .95f : .7f);
                area(box(edge - 15, v.logThumbY, 17, v.logThumbHeight), {Action::LogScroll});
            } else {
                v.logTravel = 0;
                v.logThumbY = 0;
                v.logThumbHeight = 0;
                v.logTrack = {};
            }
        }

        if (v.details) {
            g.fill(box(right, bar, w - right, h - footer - bar), p.panel);
            g.fill(box(right, bar, 1, h - footer - bar), p.line);
            const int x = right + 20, width = w - x - 20;
            if (!selected)
                g.center(box(x, bar, width, h - bar - footer), L"No selection", p.muted);
            else {
                const auto& item = *selected;
                const bool pending = busy_ && !sites && !savingSettings_ && (all || busyService_ == item.key);
                g.tile(x, bar + 24, 48, item);
                g.label(box(x, bar + 81, width, 30), item.name, p.ink, title);
                g.label(box(x, bar + 111, width, 22), item.type, p.muted);
                rule(x, bar + 148, width);
                int line = bar + 159;
                auto detail = [&](wstring_view name, wstring_view value) {
                    g.label(box(x, line, 67, 30), name, p.muted, captionFont);
                    g.label(box(x + 68, line, width - 68, 30), value, p.ink, captionFont,
                            DWRITE_TEXT_ALIGNMENT_TRAILING);
                    line += 30;
                };
                if (sites) {
                    g.label(box(x, line, width, 28), L"Local address", p.muted, captionFont);
                    g.label(box(x, line + 25, width, 30), item.address, p.ink);
                    line += 65;
                    g.label(box(x, line, width, 28), L"Folder", p.muted, captionFont);
                    g.label(box(x, line + 24, width, 30), L"www\\" + item.directory.filename().wstring(), p.ink);
                    line += 73;
                    button(box(x, line, width, 32), {Action::Open, selectedIndex}, L"Open in browser", true);
                } else {
                    detail(L"Status", pending               ? progress_
                                      : !item.error.empty() ? L"Unknown"
                                      : item.running        ? L"Running"
                                                            : L"Stopped");
                    detail(L"Version", item.version);
                    detail(L"Address", item.address);
                    detail(L"PID", item.pid.empty() ? L"—" : item.pid);
                    line += 14;
                    if (!item.error.empty())
                        button(box(x, line, width, 32), {Action::Report, selectedIndex}, L"Show error");
                    else
                        button(box(x, line, width, 32), {Action::Toggle, selectedIndex},
                               pending ? progress_ + L"…" : (item.running ? L"Stop " : L"Start ") + item.name,
                               !item.running, !busy_, pending);
                    line += 40;
                    button(box(x, line, width - 44, 32), {Action::Restart, selectedIndex}, L"Restart", false,
                           !busy_ && item.running);
                    button(box(x + width - 37, line, 37, 32), {Action::More, selectedIndex}, L"•••", false, !busy_);
                }
                line += 40;
                button(box(x, line, width, 32), {Action::Reveal, selectedIndex}, L"Show in Explorer");
            }
        }
    }
    rule(side, h - footer, w - side);
    g.fill(box(side, h - footer + 1, w - side, footer - 1), p.panel);
    g.dot(float(left + 3), float(h - 16), 3.5f, running ? p.green : p.muted);
    g.label(box(left + 15, h - footer, 218, footer), summary + L"   ·   " + projects, p.muted, captionFont);
    if ((hover_.action == Action::Back && !back_.empty()) ||
        (hover_.action == Action::Forward && !forward_.empty())) {
        const bool back = hover_.action == Action::Back;
        const auto& destination = back ? back_.back() : forward_.back();
        const wstring hint = wstring(back ? L"Back to " : L"Forward to ") + pages[int(destination.page)];
        g.label(box(left + 235, h - footer, w - left - 252, footer), hint, p.ink, captionFont,
                DWRITE_TEXT_ALIGNMENT_TRAILING);
    } else if (!message_.empty()) {
        const auto b = box(left + 235, h - footer, w - left - 252, footer);
        g.label(b, message_, report_.empty() ? p.muted : p.accent, captionFont, DWRITE_TEXT_ALIGNMENT_TRAILING);
        if (!report_.empty())
            area(b, {Action::Report, -1});
    }
    if (FAILED(g.canvas->EndDraw())) {
        g.release();
        invalidate();
    }
    if (IsWindowVisible(search_))
        InvalidateRect(search_, nullptr, TRUE);
}

Dashboard::Target Dashboard::hit(POINT pt) const {
    if (!view_)
        return {};
    for (auto it = view_->areas.rbegin(); it != view_->areas.rend(); ++it) {
        const auto& b = it->rect;
        if (float(pt.x) >= b.left && float(pt.x) < b.right && float(pt.y) >= b.top && float(pt.y) < b.bottom)
            return it->target;
    }
    return {};
}

void Dashboard::open(const wstring& path) {
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <=
        32)
        MessageBoxW(window_, path.c_str(), L"Yeet could not open this location", MB_OK | MB_ICONWARNING);
}

void Dashboard::activate(Target t) {
    const int i = t.index;
    switch (t.action) {
    case Action::Navigate:
        navigate(Page(i));
        return;
    case Action::Back:
    case Action::Forward: {
        auto& from = t.action == Action::Back ? back_ : forward_;
        auto& to = t.action == Action::Back ? forward_ : back_;
        if (!from.empty()) {
            to.push_back(location());
            restore(from.back());
            from.pop_back();
        }
        return;
    }
    case Action::Minimize:
        ShowWindow(window_, SW_MINIMIZE);
        return;
    case Action::Maximize:
        ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    case Action::Close:
        ShowWindow(window_, SW_HIDE);
        return;
    case Action::Search:
        if (page_ != Page::Settings) {
            ShowWindow(search_, SW_SHOW);
            SetFocus(search_);
            SendMessageW(search_, EM_SETSEL, 0, -1);
        }
        return;
    case Action::Clear:
        SetWindowTextW(search_, L"");
        ShowWindow(search_, SW_HIDE);
        SetFocus(window_);
        return;
    case Action::Inspector:
        inspector_ = !inspector_;
        resize();
        return;
    case Action::Folder:
        open((root_ / (i == 3 ? L"yeet.ini" : locations[i])).wstring());
        return;
    case Action::SaveSettings:
        saveSettings();
        return;
    case Action::ToggleAccessLog:
        if (!busy_) {
            accessLogEdit_ = !accessLogEdit_;
            invalidate();
        }
        return;
    case Action::Open:
        if (i == -1) {
            const auto databaseTool = std::find_if(sites_.begin(), sites_.end(), [](const auto& site) { return site.phpMyAdmin; });
            if (databaseTool != sites_.end())
                open(L"http://" + ConfigManager::siteAddress(*databaseTool, settings_.httpPort) + L"/");
            return;
        }
        break;
    case Action::Refresh:
        refresh();
        return;
    case Action::StartAll:
        beginOperation(Operation::Start, {});
        return;
    case Action::StopAll:
        beginOperation(Operation::Stop, {});
        return;
    case Action::Report:
        if (i < 0) {
            MessageBoxW(window_, report_.c_str(), L"Yeet", MB_OK);
            return;
        }
        break;
    case Action::None:
    case Action::Disabled:
    case Action::ResizeLog:
    case Action::Scroll:
    case Action::LogScroll:
        return;
    default:
        break;
    }
    if (i < 0 || i >= int(filtered_.size()))
        return;
    select(i);
    const auto item = items_[filtered_[i]];
    switch (t.action) {
    case Action::More: {
        POINT pt{};
        GetCursorPos(&pt);
        menu(i, pt);
        break;
    }
    case Action::Open:
        if (item.site)
            open(L"http://" + item.address + L"/");
        break;
    case Action::Reveal:
        open(item.directory.wstring());
        break;
    case Action::Report:
        MessageBoxW(window_, item.error.c_str(), L"Service status", MB_OK | MB_ICONWARNING);
        break;
    case Action::Toggle:
        if (!item.site && item.error.empty())
            beginOperation(item.running ? Operation::Stop : Operation::Start, item.key);
        break;
    case Action::Restart:
        if (item.running)
            beginOperation(Operation::Restart, item.key);
        break;
    default:
        break;
    }
}

void Dashboard::menu(int row, POINT screen) {
    if (row < 0 || row >= int(filtered_.size()) || busy_)
        return;
    select(row);
    UpdateWindow(window_);
    const auto item = items_[filtered_[row]];
    UniqueMenu popup(CreatePopupMenu());
    if (!popup)
        return;
    std::vector<ServiceConfig> versions;
    if (item.site)
        AppendMenuW(popup.get(), MF_STRING, 1, L"Open in browser");
    else {
        AppendMenuW(popup.get(), item.error.empty() ? MF_STRING : MF_GRAYED, 1, item.running ? L"Stop" : L"Start");
        AppendMenuW(popup.get(), item.running ? MF_STRING : MF_GRAYED, 2, L"Restart");
        versions = services_.availableVersions(item.key);
        UniqueMenu submenu(CreatePopupMenu());
        if (submenu && !versions.empty()) {
            for (size_t i = 0; i < versions.size(); ++i) {
                const auto& version = versions[i].version;
                const bool active = settings_.activeVersions[item.key] == version;
                AppendMenuW(submenu.get(), active ? MF_CHECKED | MF_GRAYED : MF_STRING, 100 + i,
                            version == L"default" ? L"Default" : version.c_str());
            }
            if (AppendMenuW(popup.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(submenu.get()), L"Version"))
                submenu.release();
        }
    }
    AppendMenuW(popup.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup.get(), MF_STRING, 3, L"Show in Explorer");
    const UINT choice =
        UINT(TrackPopupMenuEx(popup.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, window_, nullptr));
    if (!choice || busy_ || row >= int(filtered_.size()) || items_[filtered_[row]].key != item.key)
        return;
    if (choice == 1)
        activate({item.site ? Action::Open : Action::Toggle, row});
    else if (choice == 2)
        activate({Action::Restart, row});
    else if (choice == 3)
        activate({Action::Reveal, row});
    else if (choice >= 100 && choice - 100 < versions.size())
        beginOperation(Operation::Restart, item.key, versions[choice - 100].version);
}

bool Dashboard::settingsEdit(HWND control) const noexcept {
    return control && std::find(settingsEdits_.begin(), settingsEdits_.end(), control) != settingsEdits_.end();
}

void Dashboard::showSettingsValues() {
    const unsigned values[] = {settings_.httpPort, settings_.fastcgiPort, settings_.mysqlPort, settings_.web.maxBodyMb,
        settings_.web.fastcgiReadTimeout, settings_.web.phpWorkers};
    for (size_t i = 0; i < settingsEdits_.size(); ++i)
        SetWindowTextW(settingsEdits_[i], to_wstring(values[i]).c_str());
    accessLogEdit_ = settings_.web.accessLog;
}

void Dashboard::updateSettingsControls() {
    const bool visible = page_ == Page::Settings;
    for (HWND edit : settingsEdits_) {
        SendMessageW(edit, EM_SETREADONLY, busy_, 0);
        ShowWindow(edit, visible ? SW_SHOWNA : SW_HIDE);
    }
}

void Dashboard::saveSettings() {
    if (busy_ || page_ != Page::Settings) return;
    auto requested = settings_;
    const auto read = [this](size_t index, unsigned maximum) {
        wchar_t text[8]{};
        GetWindowTextW(settingsEdits_[index], text, static_cast<int>(std::size(text)));
        return parseSettingNumber(text, settingLabels[index], 1, maximum);
    };
    try {
        requested.httpPort = static_cast<unsigned short>(read(0, 65535));
        requested.fastcgiPort = static_cast<unsigned short>(read(1, 65535));
        requested.mysqlPort = static_cast<unsigned short>(read(2, 65535));
        requested.web.maxBodyMb = read(3, 2048);
        requested.web.fastcgiReadTimeout = read(4, 3600);
        requested.web.phpWorkers = read(5, 8);
    } catch (const ConfigError& error) {
        MessageBoxW(window_, error.message.c_str(), L"Yeet Settings", MB_OK | MB_ICONWARNING);
        return;
    }
    requested.web.accessLog = accessLogEdit_;
    savingSettings_ = true;
    runOperation(L"Saving settings…", [this, requested] { return services_.saveSettings(requested); });
}

void Dashboard::beginOperation(Operation operation, wstring service, wstring version) {
    if (busy_) return;
    progress_ = !version.empty()                ? L"Switching"
                : operation == Operation::Start ? L"Starting"
                : operation == Operation::Stop  ? L"Stopping"
                                                : L"Restarting";
    busyService_ = service;
    auto work = [this, operation, service, version] {
        return version.empty() ? services_.command(operation, service) : services_.switchVersion(service, version);
    };
    runOperation(progress_ + L" " + (service.empty() ? L"services" : service) + L"…", std::move(work));
}

void Dashboard::runOperation(wstring message, std::function<ServiceResult()> work) {
    report_.clear();
    message_ = std::move(message);
    busy_ = true;
    updateSettingsControls();
    SetTimer(window_, spinner, 80, nullptr);
    invalidate();
    const HWND hwnd = window_;
    try {
        operationThread_ = std::thread([this, hwnd, work = std::move(work)] {
            try {
                result_ = work();
            } catch (...) {
                result_ = {1, L"Yeet could not complete the operation."};
            }
            PostMessageW(hwnd, finished, 0, 0);
        });
    } catch (...) {
        busy_ = savingSettings_ = false;
        updateSettingsControls();
        KillTimer(window_, spinner);
        message_ = L"Could not start the service worker.";
        invalidate();
    }
}
void Dashboard::waitForOperation() {
    if (operationThread_.joinable())
        operationThread_.join();
}
void Dashboard::finishOperation() {
    if (!busy_)
        return;
    // Join before reading the result or accessing the live runtime registry.
    waitForOperation();
    KillTimer(window_, spinner);
    busy_ = false;
    const bool savedSettings = savingSettings_;
    savingSettings_ = false;
    updateSettingsControls();
    report_ = std::move(result_.message);
    message_ = result_.exitCode ? L"Action failed   ·   Show details" : L"Done   ·   Show details";
    if (notificationWindow_)
        PostMessageW(notificationWindow_, dashboardOperationFinishedMessage, 0, 0);
    refresh();
    if (savedSettings && result_.exitCode)
        MessageBoxW(window_, report_.c_str(), L"Yeet Settings", MB_OK | MB_ICONWARNING);
    else if (savedSettings) {
        showSettingsValues();
        message_ = report_;
        invalidate();
    }
}

bool Dashboard::translate(const MSG& msg) {
    if (!window_ || (msg.hwnd != window_ && msg.hwnd != search_ && !settingsEdit(msg.hwnd)))
        return false;
    if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN)
        return false;
    const auto key = msg.wParam;
    if (GetKeyState(VK_CONTROL) < 0 && key == 'F') {
        activate({Action::Search});
        return true;
    }
    if (GetKeyState(VK_MENU) < 0 && (key == VK_LEFT || key == VK_RIGHT)) {
        activate({key == VK_LEFT ? Action::Back : Action::Forward});
        return true;
    }
    if (key == VK_ESCAPE && (!query_.empty() || msg.hwnd == search_)) {
        activate({Action::Clear});
        return true;
    }
    if (page_ == Page::Settings) {
        if ((GetKeyState(VK_CONTROL) < 0 && key == 'S') || (key == VK_RETURN && settingsEdit(msg.hwnd))) {
            saveSettings();
            return true;
        }
        if (key == VK_TAB && !busy_) {
            const auto current = std::find(settingsEdits_.begin(), settingsEdits_.end(), msg.hwnd);
            const bool backward = GetKeyState(VK_SHIFT) < 0;
            const auto index = current == settingsEdits_.end() ? (backward ? settingsEdits_.size() - 1 : 0)
                : (static_cast<size_t>(current - settingsEdits_.begin()) + settingsEdits_.size() +
                    (backward ? settingsEdits_.size() - 1 : 1)) % settingsEdits_.size();
            SetFocus(settingsEdits_[index]);
            SendMessageW(settingsEdits_[index], EM_SETSEL, 0, -1);
            return true;
        }
        if (settingsEdit(msg.hwnd)) return false;
    }
    if (msg.hwnd == search_) {
        if (key == VK_RETURN || key == VK_DOWN || key == VK_TAB) {
            SetFocus(window_);
            return true;
        }
        return false;
    }
    if (key == VK_TAB && page_ != Page::Settings) {
        activate({Action::Search});
        return true;
    }
    if (key == VK_F5) {
        refresh();
        return true;
    }
    if (GetKeyState(VK_CONTROL) < 0 && key >= '1' && key <= '4') {
        navigate(Page(key - '1'));
        return true;
    }
    int i = 0;
    for (int id : filtered_) {
        if (items_[id].key == selected_)
            break;
        ++i;
    }
    if (key == VK_UP || key == VK_DOWN) {
        select(i + (key == VK_UP ? -1 : 1));
        return true;
    }
    if (key == VK_HOME || key == VK_END) {
        select(key == VK_HOME ? 0 : int(filtered_.size()) - 1);
        return true;
    }
    if (key == VK_RETURN && i < int(filtered_.size())) {
        if (page_ == Page::Sites)
            activate({Action::Open, i});
        else
            PostMessageW(window_, WM_CONTEXTMENU, 0, -1);
        return true;
    }
    return false;
}

LRESULT Dashboard::handleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const auto logical = [this](POINT pt) { return POINT{MulDiv(pt.x, 96, dpi_), MulDiv(pt.y, 96, dpi_)}; };
    POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) {
            auto& r = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0];
            if (IsZoomed(hwnd)) {
                const int inset =
                    GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi_) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi_);
                InflateRect(&r, -inset, -inset);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        ScreenToClient(hwnd, &point);
        RECT r{};
        GetClientRect(hwnd, &r);
        if (!IsZoomed(hwnd)) {
            const int grip = MulDiv(5, dpi_, 96);
            const bool l = point.x < grip, rt = point.x >= r.right - grip;
            if (point.y < grip)
                return l ? HTTOPLEFT : rt ? HTTOPRIGHT : HTTOP;
            if (point.y >= r.bottom - grip)
                return l ? HTBOTTOMLEFT : rt ? HTBOTTOMRIGHT : HTBOTTOM;
            if (l || rt)
                return l ? HTLEFT : HTRIGHT;
        }
        point = logical(point);
        if (point.y < bar && hit(point).action == Action::None)
            return HTCAPTION;
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {MulDiv(816, dpi_, 96), MulDiv(462, dpi_, 96)};
        return 0;
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wp);
        const auto& r = *reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (search_)
            theme();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        if (search_)
            theme();
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED)
            graphics_->release();
        else
            resize();
        return 0;
    case WM_PAINT:
        paint();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLORSTATIC:
        if (!settingsEdit(reinterpret_cast<HWND>(lp))) break;
        [[fallthrough]];
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, rgb(graphics_->p.ink));
        SetBkColor(dc, rgb(graphics_->p.field));
        return reinterpret_cast<LRESULT>(searchBrush_);
    }
    case WM_COMMAND:
        if (search_ && reinterpret_cast<HWND>(lp) == search_) {
            if (HIWORD(wp) == EN_CHANGE) {
                wchar_t buf[129]{};
                GetWindowTextW(search_, buf, 129);
                query_ = buf;
                first_ = 0;
                filter();
            }
            if (HIWORD(wp) == EN_KILLFOCUS && query_.empty())
                ShowWindow(search_, SW_HIDE);
            invalidate();
            return 0;
        }
        break;
    case WM_TIMER:
        if (wp == spinner) {
            if (busy_ && IsWindowVisible(hwnd) && !IsIconic(hwnd))
                invalidate();
        } else if (wp == activityTimer) {
            refreshLogs();
        } else if (wp == logScrollTimer) {
            const float distance = float(logFirst_) - logScrollPosition_;
            if (std::abs(distance) < .025f) {
                logScrollPosition_ = float(logFirst_);
                KillTimer(hwnd, logScrollTimer);
            } else {
                logScrollPosition_ += distance * .32f;
            }
            invalidate();
        }
        return 0;
    case finished:
        finishOperation();
        return 0;
    case WM_MOUSEWHEEL: {
        POINT cursor{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &cursor);
        cursor = logical(cursor);
        if (page_ == Page::Services && cursor.y >= view_->logTop && cursor.y < view_->height - footer &&
            cursor.x >= side && cursor.x < view_->end) {
            logWheel_ += GET_WHEEL_DELTA_WPARAM(wp);
            scrollLogs(logFirst_ - 3 * (logWheel_ / WHEEL_DELTA), true);
            logWheel_ %= WHEEL_DELTA;
        } else {
            wheel_ += GET_WHEEL_DELTA_WPARAM(wp);
            scroll(first_ - 3 * (wheel_ / WHEEL_DELTA));
            wheel_ %= WHEEL_DELTA;
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        point = logical(point);
        if (pressed_.action == Action::ResizeLog) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
            constexpr int minimumLogHeight = 96;
            constexpr int minimumServiceHeight = rowHeight + 70;
            const int maximumLogHeight = std::max(minimumLogHeight,
                view_->height - footer - view_->top - minimumServiceHeight);
            const int nextHeight = std::clamp(view_->height - footer - int(point.y),
                minimumLogHeight, maximumLogHeight);
            if (nextHeight != activityHeight_) {
                activityHeight_ = nextHeight;
                resize();
            }
            return 0;
        }
        if (pressed_.action == Action::Scroll && view_->travel > 0) {
            const int distance = point.y - view_->top - 4 - dragOffset_;
            scroll(MulDiv(distance, int(filtered_.size()) - view_->capacity, view_->travel));
            return 0;
        }
        if (pressed_.action == Action::LogScroll && view_->logTravel > 0) {
            const int distance = std::clamp<int>(int(point.y) - int(view_->logTrack.top) - logDragOffset_,
                                            0, view_->logTravel);
            const int maximum = std::max(0, int(logLines_.size()) - view_->logVisibleLines);
            scrollLogs(MulDiv(distance, maximum, view_->logTravel));
            return 0;
        }
        const auto next = hit(point);
        const bool history = next.action == Action::Back || next.action == Action::Forward;
        SetCursor(LoadCursorW(nullptr, next.action == Action::ResizeLog ? IDC_SIZENS : history ? IDC_HAND : IDC_ARROW));
        if (next != hover_) {
            hover_ = next;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            invalidate();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        hover_ = {};
        invalidate();
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        point = logical(point);
        pressed_ = hit(point);
        if (pressed_.action == Action::Scroll)
            dragOffset_ = point.y - view_->thumbY;
        if (pressed_.action == Action::LogScroll) {
            logDragOffset_ = point.y - view_->logThumbY;
            logScrollPosition_ = float(logFirst_);
            KillTimer(hwnd, logScrollTimer);
        }
        if (pressed_.action != Action::None)
            SetCapture(hwnd);
        return 0;
    case WM_CAPTURECHANGED:
        pressed_ = {};
        return 0;
    case WM_LBUTTONUP: {
        const auto previous = pressed_;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        pressed_ = {};
        if (previous == hit(logical(point)))
            activate(previous);
        return 0;
    }
    case WM_CONTEXTMENU: {
        if (reinterpret_cast<HWND>(wp) == search_)
            break;
        if (busy_ || !search_)
            return 0;
        if (lp == -1) {
            for (int i = 0; i < int(filtered_.size()); ++i)
                if (items_[filtered_[i]].key == selected_) {
                    select(i);
                    point = {MulDiv(side + 125, dpi_, 96),
                             MulDiv(view_->top + (i - first_) * rowHeight + 30, dpi_, 96)};
                    ClientToScreen(hwnd, &point);
                    menu(i, point);
                    break;
                }
        } else {
            POINT local = point;
            ScreenToClient(hwnd, &local);
            const auto t = hit(logical(local));
            if (t.action == Action::Row || t.action == Action::More || t.action == Action::Open)
                menu(t.index, point);
        }
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_SHOWWINDOW:
        if (!wp) {
            KillTimer(hwnd, activityTimer);
            graphics_->release();
        } else {
            SetTimer(hwnd, activityTimer, 700, nullptr);
            refreshLogs();
            invalidate();
        }
        break;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        window_ = search_ = nullptr;
        settingsEdits_.fill(nullptr);
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
LRESULT CALLBACK Dashboard::windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    auto* self = reinterpret_cast<Dashboard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<Dashboard*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->window_ = hwnd;
    }
    if (!self)
        return DefWindowProcW(hwnd, msg, wp, lp);
    try {
        return self->handleMessage(hwnd, msg, wp, lp);
    } catch (...) {
        if (msg == WM_PAINT) {
            self->graphics_->release();
            ShowWindow(hwnd, SW_HIDE);
        }
        MessageBoxW(nullptr, L"Could not update the dashboard. You can reopen it from the tray.", L"Yeet",
                    MB_ICONWARNING);
        return 0;
    }
}
} // namespace yeet
