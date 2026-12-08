#include "GadgetWindow.h"
#include "core/Types.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace qg {

void GadgetWindow::ensureTopmost() {
    if (!hwnd || closing || raisingTopmost || isTaskbarActive() || !model.config.alwaysOnTop || !IsWindowVisible(hwnd) ||
        menu.visible() || hoverBar.visible()) return;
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
    hideHoverBar();
    ShowWindow(hwnd, SW_HIDE);
    if (jobs.empty()) DestroyWindow(hwnd);
}

LRESULT GadgetWindow::message(UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbar && msg == taskbar) {
        failedAttachTray = nullptr;
        tray.reset();
        updateTray();
        if (isTaskbarActive()) syncTaskbar(true);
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
        bool ok = surface.paint(hwnd, layout, dpi);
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
            if (model.config.compact || model.config.taskbar || model.view.resetting || model.view.face == Face::Settings) arrange();
            else if (hoverBar.visible()) updateHoverBar();
        } else if (wp == hoverTimer) {
            if (hoverCheckPending) {
                cancelHoverCheck();
                if (!captured && !hoverWindow()) hideHoverBar();
            }
        } else if (wp == taskbarTimer) {
            if (isTaskbarActive()) syncTaskbar();
        } else if (wp == clockTimer) {
            if (isTaskbarActive()) {
                if (!model.config.hidden)
                    arrange();
                else
                    model.view.now = nowEpochSeconds();
            } else if (IsWindowVisible(hwnd)) {
                arrange();
                ensureTopmost();
            } else {
                model.view.now = nowEpochSeconds();
            }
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
            if (!isTaskbarActive()) ensureTopmost();
        }
        return msg == WM_POWERBROADCAST ? TRUE : 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        theme();
        arrange(isTaskbarActive());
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
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wp) == hwnd && LOWORD(lp) == HTCLIENT) {
            POINT p{};
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            const auto a = layout.hit(dips(p.x), dips(p.y)).action;
            SetCursor(LoadCursorW(nullptr, a == Action::ReorderAccount ? IDC_SIZEALL :
                a == Action::Surface || a == Action::Detail ? IDC_ARROW : IDC_HAND));
            return TRUE;
        }
        break;
    case WM_MOUSEHWHEEL:
        if (model.view.face != Face::Gadget || (!model.config.compact && !model.config.taskbar)) return 0;
        [[fallthrough]];
    case WM_MOUSEWHEEL: {
        if (layout.maxScroll <= 0) return 0;
        const float direction = msg == WM_MOUSEHWHEEL ? 1.0f : -1.0f;
        const auto next = std::clamp(model.view.scroll + direction * 36.0f * GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA,
                                     0.0f, layout.maxScroll);
        if (next == model.view.scroll) return 0;
        model.view.scroll = next;
        arrange();
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        const auto point = MAKELPARAM(p.x, p.y);
        if (model.view.reorder.dragging())
            moveRow(dips(p.y));
        else if (!captured && Rect{0, 0, layout.width, layout.height}.contains(dips(p.x), dips(p.y)))
            mouseMove(point);
        else if (captured)
            updatePointer(hit(point));
        else
            clearTip();
        return 0;
    }
    case WM_LBUTTONDOWN:
        clearTip();
        start = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd, &start);
        pressed = hit(lp);
        captured = true;
        moved = false;
        if (pressed.action == Action::SetOpacity) model.beginOpacity(dips(GET_X_LPARAM(lp)));
        if (pressed.action == Action::ReorderAccount && pressed.index >= 0)
            grabOffset =
                dips(GET_Y_LPARAM(lp)) - layout.cards.at(pressed.index).y - model.view.reorder.offset(pressed.index);
        GetWindowRect(hwnd, &atPress);
        SetCapture(hwnd);
        updatePointer(pressed);
        return 0;
    case WM_CONTEXTMENU:
        if (!captured) {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (point.x == -1 && point.y == -1) {
                RECT bounds{};
                GetWindowRect(hwnd, &bounds);
                point = {bounds.left + pixels(12), bounds.top + pixels(12)};
            }
            widgetMenu(point);
        }
        return 0;
    case WM_RBUTTONDOWN:
        clearTip();
        break;
    case WM_ACTIVATEAPP:
        if (!wp) {
            if (captured && pressed.action == Action::SetOpacity) cancelDrag();
            clearTip();
        }
        break;
    case WM_MOUSEMOVE:
        mouseMove(lp);
        return 0;
    case WM_MOUSEHOVER:
        if (!menu.visible() && !resetStatusAnchor) hover(lp, hit(lp));
        return 0;
    case WM_MOUSELEAVE:
        clearTip();
        model.view.hovered = false;
        hoverBarLeave();
        return 0;
    case WM_LBUTTONUP:
        mouseUp(lp);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (hit(lp).action == Action::SetOpacity) return message(WM_LBUTTONDOWN, wp, lp);
        if (layout.togglesOnDoubleClick(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp)), model.view.face))
            activate({Action::ToggleCompact, -1, {}});
        return 0;
    case WM_KEYDOWN:
        if (wp != VK_ESCAPE) return 0;
        if (!captured && model.view.face == Face::Settings) activate({Action::Done, -1, {}});
        [[fallthrough]];
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        if (captured) {
            cancelDrag();
            arrange();
            hoverBarLeave();
        }
        return 0;
    case trayEvent:
        if (lp == WM_LBUTTONUP)
            visibility(!widgetVisible());
        else if (lp == WM_RBUTTONUP)
            trayMenu();
        return 0;
    case HoverBarWindow::pointer:
        if (wp)
            cancelHoverCheck();
        else
            hoverBarLeave();
        return 0;
    case HoverBarWindow::selected:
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
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT GadgetWindow::taskbarMessage(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(window, &ps);
        taskbarSurface.paint(window, layout, taskbarDpi);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wp) == window && LOWORD(lp) == HTCLIENT) {
            POINT p{};
            GetCursorPos(&p);
            ScreenToClient(window, &p);
            const auto a = layout.hit(dips(p.x), dips(p.y)).action;
            SetCursor(LoadCursorW(nullptr, a == Action::Surface || a == Action::Detail ? IDC_ARROW : IDC_HAND));
            return TRUE;
        }
        break;
    case WM_MOUSEHWHEEL:
    case WM_MOUSEWHEEL: {
        if (layout.maxScroll <= 0) return 0;
        const float direction = msg == WM_MOUSEHWHEEL ? 1.0f : -1.0f;
        const auto next = std::clamp(model.view.scroll + direction * 36.0f * GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA,
                                     0.0f, layout.maxScroll);
        if (next == model.view.scroll) return 0;
        model.view.scroll = next;
        arrange();
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(window, &p);
        const auto point = MAKELPARAM(p.x, p.y);
        if (!captured && Rect{0, 0, layout.width, layout.height}.contains(dips(p.x), dips(p.y)))
            mouseMove(point);
        else if (captured)
            updatePointer(hit(point));
        else
            clearTip();
        return 0;
    }
    case WM_LBUTTONDOWN:
        clearTip();
        start = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(window, &start);
        pressed = hit(lp);
        captured = true;
        moved = false;
        GetWindowRect(window, &atPress);
        SetCapture(window);
        updatePointer(pressed);
        return 0;
    case WM_MOUSEMOVE:
        mouseMove(lp);
        return 0;
    case WM_MOUSEHOVER:
        if (!menu.visible() && !resetStatusAnchor) hover(lp, hit(lp));
        return 0;
    case WM_MOUSELEAVE:
        clearTip();
        model.view.hovered = false;
        return 0;
    case WM_LBUTTONUP:
        mouseUp(lp);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (layout.togglesOnDoubleClick(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp)), model.view.face))
            activate({Action::ModeNormal, -1, {}});
        return 0;
    case WM_RBUTTONDOWN:
        clearTip();
        break;
    case WM_CONTEXTMENU:
        if (!captured) {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (point.x == -1 && point.y == -1) {
                RECT bounds{};
                GetWindowRect(window, &bounds);
                point = {bounds.left + pixels(12), bounds.top + pixels(12)};
            }
            widgetMenu(point);
        }
        return 0;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        if (captured) {
            cancelDrag();
            arrange();
        }
        return 0;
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
            attachedTray = nullptr;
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
bool GadgetWindow::open(HINSTANCE module, const wchar_t* windowClass) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = module;
    wc.style = CS_DBLCLKS;
    wc.lpszClassName = windowClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(module, MAKEINTRESOURCEW(101));
    if (!RegisterClassExW(&wc)) return false;
    taskbarClassName = std::wstring(windowClass) + L".Taskbar";
    WNDCLASSEXW tbWc = wc;
    tbWc.lpszClassName = taskbarClassName.c_str();
    tbWc.hIcon = nullptr;
    if (!RegisterClassExW(&tbWc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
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
    if (!startHidden && !isTaskbarActive()) {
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
    updateTray();
}

} // namespace qg
