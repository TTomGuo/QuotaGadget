#pragma once
#include "Overlays.h"
#include "Workers.h"
#include "AppModel.h"
#include "platform/System.h"
#include "platform/Taskbar.h"

namespace qg {

namespace test { void windowChrome(); }

class GadgetWindow {
public:
    explicit GadgetWindow(AppOptions);
    ~GadgetWindow();
    bool open(HINSTANCE, const wchar_t* windowClass);
    static constexpr UINT showWidgetMessage = WM_APP + 7;
    bool relaunchOnExit = false;

private:
    friend void test::windowChrome();
    friend void test::resetMenuFixture(const std::wstring&, const AccountSpec&);
    static constexpr UINT trayEvent = WM_APP + 2;
    static constexpr UINT initialRefresh = WM_APP + 3;
    static constexpr UINT_PTR pollTimer = 1;
    static constexpr UINT_PTR clockTimer = 2;
    static constexpr UINT_PTR spinTimer = 3;
    static constexpr UINT_PTR reorderTimer = 4;
    static constexpr UINT_PTR appUpdateTimer = 5;
    static constexpr UINT_PTR hoverTimer = 6;
    static constexpr UINT_PTR taskbarTimer = 7;

    AppModel model;
    HWND hwnd{};
    HWND taskbarHwnd{};
    HWND releaseWindow{};
    LPARAM releasePoint{};
    HWND failedAttachTray{};
    UINT taskbar = RegisterWindowMessageW(L"TaskbarCreated");
    TrayIcon tray;
    bool lightTray = false;
    bool closing = false;
    bool raisingTopmost = false;
    bool firstLaunch = false;
    bool attachedToTaskbar = false;
    bool autoHidden = false;
    bool taskbarTimerActive = false;
    bool suppressDpiMove = false;
    Layout layout, taskbarLayout;
    View stripView;
    Surface surface;
    Surface taskbarSurface{true};
    std::wstring taskbarClassName;
    TooltipWindow tooltip;
    HoverBarWindow hoverBar{tooltip};
    PopupMenuWindow menu;
    Hit pressed;
    POINT start{};
    RECT atPress{};
    std::optional<POINT> anchorOrigin;
    std::optional<POINT> placedOrigin;
    std::optional<POINT> resetStatusAnchor;

    std::optional<POINT> savedFloatingOrigin;
    bool captured = false;
    bool moved = false;
    bool animating = false;
    bool hoverCheckPending = false;
    float grabOffset = 0;
    UINT dpi = 96;
    UINT taskbarDpi = 96;
    WorkerQueue jobs;

    static bool registerWindowClass(HINSTANCE module, const wchar_t* name, HICON icon);
    bool flyoutOpen() const;
    void dismissFlyout();
    bool widgetVisible() const;
    int pixels(float dip, HWND target = nullptr) const;
    float dips(int px, HWND target = nullptr) const;
    Hit hit(LPARAM, HWND target = nullptr) const;
    void arrange(bool transition = false);
    void rebuildLayout();
    void prepareTaskbarLayout(const TaskbarBounds& tb);
    void presentTaskbar(const TaskbarBounds& tb, bool refreshLayout, bool commit);
    void destroyTaskbarWindow();
    void stopTaskbarMode();
    void restoreSavedFloatingOrigin();
    void syncTaskbar(bool refreshLayout = false, bool commit = false);
    void theme();
    void updateTray();
    void visibility(bool);
    void ensureTopmost();
    void trayMenu();
    void widgetMenu(HWND target, POINT screenPoint);
    void close();
    void clearTip(bool forceArrange = false);
    void showResetStatus();
    void updatePointer(Hit target, bool forceArrange = false, HWND window = nullptr);
    void hover(HWND target, LPARAM, const Hit&);
    void activate(const Hit&);
    void add(ProviderKind);
    void stopReorder();
    void animationFrame(uint64_t now);
    void cancelDrag();
    void moveRow(float clientY);
    bool showsHoverControls() const;
    void updateHoverBar();
    void hideHoverBar();
    void cancelHoverCheck();
    void hoverBarLeave();
    HWND hoverWindow() const;
    bool movable(Action) const;
    void mouseMove(HWND window, LPARAM);
    void mouseUp(HWND window, LPARAM);
    void releasePointer();
    void fetch(const AccountSpec&, bool manual);
    void refresh(bool manual);
    void scheduleAppUpdate();
    void checkAppUpdate(bool manual);
    void done(LPARAM);
    LRESULT inputMessage(HWND, UINT, WPARAM, LPARAM);
    LRESULT message(UINT, WPARAM, LPARAM);
    LRESULT taskbarMessage(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM) noexcept;
};

} // namespace qg
