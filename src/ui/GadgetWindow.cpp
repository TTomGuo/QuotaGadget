#include "GadgetWindow.h"
#include "core/Types.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace qg {

void GadgetWindow::ensureTopmost() {
    if (!hwnd || closing || raisingTopmost || model.config.taskbar || !model.config.alwaysOnTop || !IsWindowVisible(hwnd) ||
        menu.visible()) return;
    // SetWindowPos can synchronously send WM_WINDOWPOSCHANGED even without WM_WINDOWPOSCHANGING.
    raisingTopmost = true;
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    raisingTopmost = false;
}

void GadgetWindow::close() {
    if (closing) return;
    closing = true;
    stopReorder();
    stopTaskbarMode();
    for (UINT_PTR id : {pollTimer, clockTimer, spinTimer, appUpdateTimer}) KillTimer(hwnd, id);
    jobs.cancelAll();
    menu.hide();
    clearTip();
    ShowWindow(hwnd, SW_HIDE);
    if (jobs.empty()) DestroyWindow(hwnd);
}

LRESULT GadgetWindow::message(UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbar && msg == taskbar) {
        failedAttachTray = nullptr;
        tray.reset();
        updateTray();
        if (model.config.taskbar) syncTaskbar(true, true);
        else ensureTopmost();
        return 0;
    }
    switch (msg) {
    case showWidgetMessage:
        if (!closing) {
            visibility(true);
            arrange(true);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        bool ok = surface.paint(hwnd, layout, dpi, surface.isLayered());
        EndPaint(hwnd, &ps);
        if (!ok) model.view.status = L"Graphics device unavailable.";
        return 0;
    }
    case initialRefresh:
        if (firstLaunch && !model.options.isolated) jobs.start(hwnd, DiscoverResult{});
        refresh(false);
        return 0;
    case WorkerQueue::finishedMessage:
        done(lp);
        return 0;
    case WM_TIMER:
        if (closing) return 0;
        if (wp == pollTimer)
            refresh(false);
        else if (wp == appUpdateTimer)
            checkAppUpdate(false);
        else if (wp == reorderTimer && animating)
            animationFrame(steadyMillis());
        else if (wp == spinTimer) {
            model.view.spin = std::fmod(model.view.spin + 12.f, 360.0f);
            arrange();
        } else if (wp == taskbarTimer) {
            syncTaskbar();
            // A denied foreground request leaves no future WA_INACTIVE to wait for.
            if (flyoutOpen() && !captured && !model.view.signingIn && !menu.visible() && GetForegroundWindow() != hwnd)
                dismissFlyout();
        } else if (wp == clockTimer) {
            if (widgetVisible()) {
                arrange();
                refreshQuotaTip();
                ensureTopmost();
            } else model.view.now = nowEpochSeconds();
            updateTray();
        }
        return 0;
    case WM_WINDOWPOSCHANGED:
        if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) ensureTopmost();
        break;
    case WM_POWERBROADCAST:
        if (wp != PBT_APMRESUMEAUTOMATIC && wp != PBT_APMRESUMESUSPEND) break;
        [[fallthrough]];
    case WM_DISPLAYCHANGE:
        if (!closing) {
            if (captured) cancelDrag();
            placedOrigin.reset();
            arrange(true); // Force a composition commit even when the size is unchanged.
            ensureTopmost();
        }
        return msg == WM_POWERBROADCAST ? TRUE : 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        theme();
        arrange(true);
        updateTray();
        return 0;
    case WM_DPICHANGED: {
        dpi = HIWORD(wp);
        if (suppressDpiMove) return 0;
        if (!captured) {
            auto* suggested = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            placedOrigin.reset();
        }
        arrange(true);
        updateTray();
        return 0;
    }
    case WM_ACTIVATE: {
        const auto next = reinterpret_cast<HWND>(lp);
        if (LOWORD(wp) != WA_INACTIVE || next == hwnd || menu.ownsPointWindow(next)) break;
        [[fallthrough]];
    }
    case PopupMenuWindow::outside:
        if (!model.view.signingIn) dismissFlyout();
        break;
    case WM_ACTIVATEAPP:
        if (!wp) {
            if (captured && pressed.action == Action::SetOpacity) cancelDrag();
            clearTip();
        }
        break;
    case trayEvent:
        if (lp == WM_LBUTTONUP)
            visibility(!widgetVisible());
        else if (lp == WM_RBUTTONUP)
            trayMenu();
        return 0;
    case PopupMenuWindow::selected:
        if (!closing) activate({static_cast<Action>(wp), -1, {}});
        return 0;
    case WM_CLOSE:
        close();
        return 0;
    case WM_DESTROY: {
        stopTaskbarMode();
        tray.remove(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    }
    return inputMessage(hwnd, msg, wp, lp);
}

LRESULT GadgetWindow::taskbarMessage(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(window, &ps);
        taskbarSurface.paint(window, taskbarLayout, taskbarDpi, true);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        // Activating a child strip activates Explorer's taskbar, dismissing the
        // card before mouse-up can toggle it. Leave focus on the open flyout.
        return flyoutOpen() ? MA_NOACTIVATE : MA_ACTIVATE;
    case WM_DPICHANGED:
        taskbarDpi = HIWORD(wp);
        arrange(true);
        return 0;
    case WM_CLOSE:
        close();
        return 0;
    case WM_DESTROY:
        taskbarSurface.detachWindow();
        if (window == taskbarHwnd) {
            taskbarHwnd = nullptr;
            attachedToTaskbar = false;
        }
        return 0;
    }
    return inputMessage(window, msg, wp, lp);
}

LRESULT GadgetWindow::inputMessage(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    const bool strip = window == taskbarHwnd;
    auto& state = strip ? stripView : model.view;
    const auto& drawing = strip ? taskbarLayout : layout;
    switch (msg) {
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wp) == window && LOWORD(lp) == HTCLIENT) {
            POINT p{};
            GetCursorPos(&p);
            ScreenToClient(window, &p);
            const auto a = drawing.hit(dips(p.x, window), dips(p.y, window)).action;
            SetCursor(LoadCursorW(nullptr, (moved || a == Action::ReorderAccount) ? IDC_SIZEALL : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEHWHEEL:
        if (!strip && (model.view.face != Face::Gadget || !model.config.compact)) return 0;
        [[fallthrough]];
    case WM_MOUSEWHEEL: {
        if (drawing.maxScroll <= 0) return 0;
        const float direction = msg == WM_MOUSEHWHEEL ? 1.0f : -1.0f;
        const bool across = strip || (state.face == Face::Gadget && model.config.compact);
        const float step = across ? compactPitch : 36.f;
        state.scrollBy(direction * step * GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA, across, drawing.maxScroll);
        if (state.scroll == drawing.scroll) return 0;
        state.focus = {};
        arrange();
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(window, &p);
        const auto point = MAKELPARAM(p.x, p.y);
        if (model.view.reorder.dragging())
            moveRow(dips(p.y, window));
        else if (!captured && Rect{0, 0, drawing.width, drawing.height}.contains(dips(p.x, window), dips(p.y, window)))
            mouseMove(window, point);
        else if (captured)
            updatePointer(hit(point, window), false, window);
        else
            clearTip();
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (strip && !flyoutOpen()) SetFocus(window);
        state.focus = {};
        clearTip();
        start = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(window, &start);
        pressed = hit(lp, window);
        captured = true;
        moved = false;
        if (pressed.action == Action::SetOpacity) model.beginOpacity(dips(GET_X_LPARAM(lp)));
        if (pressed.action == Action::ReorderAccount && pressed.index >= 0)
            grabOffset =
                dips(GET_Y_LPARAM(lp)) - drawing.cards.at(pressed.index).y - model.view.reorder.offset(pressed.index);
        GetWindowRect(window, &atPress);
        SetCapture(window);
        updatePointer(pressed, false, window);
        return 0;
    case WM_CONTEXTMENU:
        if (!captured) {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (point.x == -1 && point.y == -1) {
                RECT bounds{};
                GetWindowRect(window, &bounds);
                point = {bounds.left + pixels(12), bounds.top + pixels(12)};
            }
            widgetMenu(window, point);
        }
        return 0;
    case WM_RBUTTONDOWN:
        clearTip();
        break;
    case WM_MOUSEMOVE:
        mouseMove(window, lp);
        return 0;
    case WM_MOUSEHOVER:
        if (!menu.visible() && !resetStatusAnchor) hover(window, lp, hit(lp, window));
        return 0;
    case WM_MOUSELEAVE: {
        const bool wasHovered = state.hovered;
        state.hovered = false;
        tooltip.hide();
        resetStatusAnchor.reset();
        updatePointer({}, strip && wasHovered, window);
        return 0;
    }
    case WM_LBUTTONUP:
        mouseUp(window, lp);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (strip || hit(lp, window).action == Action::SetOpacity) return inputMessage(window, WM_LBUTTONDOWN, wp, lp);
        if (!model.view.barFlyout &&
            drawing.togglesOnDoubleClick(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp)), model.view.face))
            activate({Action::ToggleCompact, -1, {}});
        return 0;
    case WM_KILLFOCUS:
        if (state.focus.action != Action::Surface) {
            state.focus = {};
            tooltip.hide();
            arrange();
        }
        break;
    case WM_SYSKEYDOWN:
        if (wp != VK_UP && wp != VK_DOWN) break;
        [[fallthrough]];
    case WM_KEYDOWN:
        if (wp != VK_ESCAPE) {
            if (!captured) keyboard(window, wp, GetKeyState(VK_SHIFT) < 0, msg == WM_SYSKEYDOWN);
            return 0;
        }
        state.focus = {};
        clearTip(true);
        if (flyoutOpen()) dismissFlyout();
        else if (!captured && model.view.face == Face::Settings) activate({Action::Done, -1, {}});
        [[fallthrough]];
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        if (captured) {
            cancelDrag();
            arrange();
        }
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

LRESULT CALLBACK GadgetWindow::proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    auto self = reinterpret_cast<GadgetWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<GadgetWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        if (!self->hwnd) self->hwnd = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window, msg, wp, lp);
    try {
        return window == self->hwnd ? self->message(msg, wp, lp) : self->taskbarMessage(window, msg, wp, lp);
    } catch (...) {
        self->model.view.status = L"Could not complete this operation.";
        return 0;
    }
}

GadgetWindow::GadgetWindow(AppOptions opt)
    : model(std::move(opt)), firstLaunch(!fileExists(model.options.config)) {}
GadgetWindow::~GadgetWindow() {
    stopTaskbarMode();
}
bool GadgetWindow::registerWindowClass(HINSTANCE module, const wchar_t* name, HICON icon) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = module;
    wc.style = CS_DBLCLKS;
    wc.lpszClassName = name;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = icon;
    return RegisterClassExW(&wc) != 0;
}
bool GadgetWindow::open(HINSTANCE module, const wchar_t* windowClass) {
    if (!registerWindowClass(module, windowClass, LoadIconW(module, MAKEINTRESOURCEW(101)))) return false;
    taskbarClassName = std::wstring(windowClass) + L".Taskbar";
    if (!registerWindowClass(module, taskbarClassName.c_str(), nullptr) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    dpi = GetDpiForSystem();
    auto position = [&](std::optional<double> v, int fallback) {
        return v ? static_cast<int>(std::clamp(*v * dpi / 96.0, -1000000.0, 1000000.0)) : fallback;
    };
    const auto initial = makeLayout(model.config, model.view);
    const auto width = pixels(initial.width);
    DWORD style = WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP | (model.config.alwaysOnTop ? WS_EX_TOPMOST : 0);
    if (!CreateWindowExW(style, windowClass, L"QuotaGadget", WS_POPUP,
                         position(model.config.left, GetSystemMetrics(SM_CXSCREEN) - width - pixels(20)),
                         position(model.config.top, pixels(20)), width, pixels(initial.height), nullptr, nullptr, module,
                         this))
        return false;
    dpi = GetDpiForWindow(hwnd);
    theme();
    updateTray();
    const bool startHidden = model.options.startup && model.config.launchAtStartup && model.config.hidden && tray;
    if (!startHidden && model.config.hidden && !model.options.startup) {
        model.config.hidden = false;
        model.saveConfigChecked();
    }
    arrange();
    if (!startHidden && !model.config.taskbar) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        ensureTopmost();
        UpdateWindow(hwnd);
    }
    SetTimer(hwnd, pollTimer, 300000, nullptr);
    SetTimer(hwnd, clockTimer, 30000, nullptr);
    scheduleAppUpdate();
    PostMessageW(hwnd, initialRefresh, 0, 0);
    return true;
}

void GadgetWindow::fetch(const AccountSpec& a, bool manual) {
    if (model.options.isolated || closing || model.view.resetting == a) return;
    if (jobs.mergeRefresh(a, manual)) return;
    jobs.start(hwnd, FetchResult{a, model.home, manual, false, {}});
    SetTimer(hwnd, spinTimer, 33, nullptr);
}
void GadgetWindow::refresh(bool manual) {
    for (auto& row : model.config.rows) fetch(row.account, manual);
    arrange();
    refreshQuotaTip();
}
void GadgetWindow::scheduleAppUpdate() {
    KillTimer(hwnd, appUpdateTimer);
    if (!model.options.isolated && model.config.autoUpdateApp && !model.view.updatingApp) {
        const auto seconds = std::clamp<int64_t>(model.appDue - nowEpochSeconds(), 1, appUpdate::interval);
        SetTimer(hwnd, appUpdateTimer, static_cast<UINT>(seconds * 1000), nullptr);
    }
}
void GadgetWindow::checkAppUpdate(bool manual) {
    if (closing) return;
    const auto now = nowEpochSeconds();
    if (auto task = model.prepareAppUpdate(manual, now)) {
        try {
            jobs.start(hwnd, std::move(*task));
            SetTimer(hwnd, spinTimer, 33, nullptr);
        } catch (...) {
            WorkerResult failed = std::move(*task);
            model.acceptWorkerResult(failed, now);
        }
    }
    scheduleAppUpdate();
    if (model.view.face == Face::Settings) arrange();
}

void GadgetWindow::done(LPARAM message) {
    auto result = jobs.finish(message);
    if (!result) return;
    if (closing) {
        if (jobs.empty()) DestroyWindow(hwnd);
        return;
    }
    const bool reorder = model.view.reorder.lifted() >= 0 || (captured && pressed.action == Action::ReorderAccount);
    const auto effects = model.acceptWorkerResult(*result, nowEpochSeconds());
    if (effects.relaunch) {
        if (model.view.face == Face::Settings && model.view.manualUpdateFeedback) arrange(true);
        relaunchOnExit = true;
        close();
        return;
    }
    if (reorder && effects.cancelReorder) stopReorder();
    for (const auto& account : effects.fetch) fetch(account, effects.manual);
    if (std::holds_alternative<AppUpdateTaskResult>(*result)) scheduleAppUpdate();
    if (!jobs.fetching() && !model.view.resetting && !model.view.signingIn && !model.view.updatingApp) {
        KillTimer(hwnd, spinTimer);
        model.view.spin = 0;
    }
    arrange();
    if (std::holds_alternative<ConsumeResetTask>(*result)) showResetStatus();
    else if (std::holds_alternative<FetchResult>(*result)) refreshQuotaTip();
    updateTray();
}

} // namespace qg
