// ui — Own the Windows host, its surfaces, popup windows and worker queue.
// UI thread only. Window placement uses screen pixels. Pointer hit tests use client DIPs.

#pragma once
#include "Overlays.h"
#include "Workers.h"
#include "AppModel.h"
#include "platform/System.h"
#include "platform/Taskbar.h"

namespace qg {

namespace test {
void routedTaskbarInput();
}

// Both window procedures borrow this object. Keep it alive through destruction of the card and the strip.
class GadgetWindow {
public:
    explicit GadgetWindow(AppOptions);
    ~GadgetWindow();
    // Register both classes and create the main HWND. A false return precludes entering the message loop.
    bool open(HINSTANCE, const wchar_t* windowClass);
    // A second launch may ask an existing instance to reveal its widget without transferring a pointer.
    static constexpr UINT showWidgetMessage = WM_APP + 7;
    // Set only after an installed update. Relaunch after the message loop and instance lock have ended.
    bool relaunchOnExit = false;

private:
    friend void test::windowChrome();
    friend void test::routedTaskbarInput();
    friend void test::resetMenuFixture(const std::wstring&, const AccountSpec&);
    static constexpr UINT trayEvent = WM_APP + 2;
    static constexpr UINT initialRefresh = WM_APP + 3;
    static constexpr UINT outsidePress = WM_APP + 6;
    static constexpr UINT_PTR pollTimer = 1;
    static constexpr UINT_PTR clockTimer = 2;
    static constexpr UINT_PTR spinTimer = 3;
    static constexpr UINT_PTR reorderTimer = 4;
    static constexpr UINT_PTR appUpdateTimer = 5;
    static constexpr UINT_PTR taskbarTimer = 7;

    AppModel model;
    // Borrow the desktop operations so native tests can use a private tray and exercise Win32 failures.
    decltype(&getTaskbarBounds) taskbarBounds = getTaskbarBounds;
    decltype(&systemUsesLightTheme) readTheme = systemUsesLightTheme;
    decltype(&GetForegroundWindow) foregroundWindow = GetForegroundWindow;
    decltype(&SetForegroundWindow) requestForeground = SetForegroundWindow;
    decltype(&SetWindowsHookExW) installMouseHook = SetWindowsHookExW;
    decltype(&SetCapture) requestCapture = SetCapture;
    HWND hwnd{};
    HWND taskbarHwnd{};
    // Borrowed only during click dispatch. releasePoint is a signed client-pixel LPARAM for the rebuilt layout.
    HWND releaseWindow{};
    LPARAM releasePoint{};
    // Do not retry a failed child attachment every timer tick against the same Explorer window.
    HWND failedAttachTray{};
    UINT taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");
    TrayIcon tray;
    bool lightTray = false;
    bool closing = false;
    bool raisingTopmost = false;
    bool firstLaunch = false;
    bool attachedToTaskbar = false;
    bool autoHidden = false;
    bool taskbarTimerActive = false;
    bool hidingForStripDrag = false;
    bool flyoutActivated = false;
    UniqueHandle<HHOOK, UnhookWindowsHookEx> outsideHook;
    WPARAM outsideSession = 0;
    // WH_MOUSE_LL runs on the installing UI thread. The visible flyout and menu share its one listener.
    static thread_local GadgetWindow* watchedWidget;
    bool suppressDpiMove = false;
    Layout layout, taskbarLayout;
    View stripView;
    Surface surface;
    Surface taskbarSurface{true};
    std::wstring taskbarClassName;
    StatusWindow statusWindow;
    PopupMenuWindow menu;
    Hit pressed;
    POINT start{};
    RECT atPress{};
    // Virtual-screen pixels. Preserve the preferred origin separately from the work-area-clamped placement.
    std::optional<POINT> anchorOrigin;
    std::optional<POINT> placedOrigin;
    POINT statusAnchor{};

    // Pre-dock screen position. A flyout move must not overwrite it until the user undocks.
    std::optional<POINT> savedFloatingOrigin;
    HWND captured{};
    bool moved = false;
    bool animating = false;
    float grabOffset = 0;
    UINT dpi = 96;
    UINT taskbarDpi = 96;
    WorkerQueue jobs;

    static bool registerWindowClass(HINSTANCE module, const wchar_t* name, HICON icon);
    bool flyoutOpen() const;
    void updateOutsideHook(bool flyoutVisible) noexcept;
    void deactivateFlyout(HWND next);
    bool outsideWidget(POINT screenPoint) const;
    static LRESULT CALLBACK mouseHook(int, WPARAM, LPARAM) noexcept;
    void dismissFlyout();
    bool widgetVisible() const;
    // Select the target DPI independently for the strip and card. A null target selects the card.
    int pixels(float dip, HWND target = nullptr) const;
    float dips(int px, HWND target = nullptr) const;
    Hit hit(LPARAM, HWND target = nullptr) const;
    // Rebuild from one model snapshot. A transition forces presentation even at unchanged dimensions.
    void arrange(bool transition = false);
    void rebuildLayout();
    void prepareTaskbarLayout(const TaskbarBounds& taskbar);
    void presentTaskbar(const TaskbarBounds& taskbar, bool refreshLayout, bool commit);
    void destroyTaskbarWindow();
    void stopTaskbarMode();
    void moveToMonitor(POINT origin);
    void syncTaskbar(bool refreshLayout = false, bool commit = false);
    void theme();
    void updateTray();
    void visibility(bool);
    void ensureTopmost();
    void trayMenu();
    void widgetMenu(HWND target, POINT screenPoint);
    // Hide and request cancellation first. The last joined completion permits HWND destruction.
    void close();
    void clearFeedback(bool forceArrange = false);
    void showStatus(std::wstring_view text);
    void updatePointer(Hit target, bool forceArrange = false, HWND window = nullptr);
    void activate(const Hit&);
    void add(ProviderKind);
    void stopReorder();
    void animationFrame(uint64_t now);
    void cancelDrag();
    void moveRow(float clientY);
    void keyboard(HWND, WPARAM key, bool shift, bool alt);
    void mouseMove(HWND window, LPARAM);
    void mouseUp(HWND window, LPARAM);
    void releasePointer();
    void fetch(const AccountSpec&, bool manual);
    void refresh(bool manual);
    void scheduleAppUpdate();
    void checkAppUpdate(bool manual);
    // Both completion paths have joined the worker before applying any model changes.
    void done(WorkerResult&);
    LRESULT inputMessage(HWND, UINT, WPARAM, LPARAM);
    LRESULT message(UINT, WPARAM, LPARAM);
    LRESULT taskbarMessage(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM) noexcept;
};

} // namespace qg
