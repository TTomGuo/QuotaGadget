// ui — Dispatch Win32 events and worker completions for both widget HWNDs.
// The UI thread owns model mutation. Native message points arrive in pixels, including negative coordinates.

#include "GadgetWindow.h"
#include "core/Types.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace qg {

thread_local GadgetWindow* GadgetWindow::watchedWidget{};

void GadgetWindow::updateOutsideHook(bool flyoutVisible) noexcept {
    if (!flyoutVisible) flyoutActivated = false;
    if (closing || (!flyoutVisible && !menu.visible())) {
        if (watchedWidget == this) watchedWidget = nullptr;
        outsideHook.close();
    } else if (!outsideHook) {
        outsideHook.value = installMouseHook(WH_MOUSE_LL, mouseHook, GetModuleHandleW(nullptr), 0);
        if (outsideHook) {
            ++outsideSession;
            watchedWidget = this;
        }
    }
}

bool GadgetWindow::outsideWidget(POINT point) const {
    const auto contains = [&](HWND window) {
        RECT bounds{};
        return IsWindowVisible(window) && GetWindowRect(window, &bounds) && PtInRect(&bounds, point);
    };
    return !captured && (!model.view.signingIn || menu.visible()) && !menu.contains(point) && !contains(hwnd) &&
           !contains(taskbarHwnd);
}

LRESULT CALLBACK GadgetWindow::mouseHook(int code, WPARAM button, LPARAM data) noexcept {
    auto* card = watchedWidget;
    if (code == HC_ACTION && card &&
        (button == WM_LBUTTONDOWN || button == WM_RBUTTONDOWN || button == WM_MBUTTONDOWN ||
         button == WM_XBUTTONDOWN) &&
        card->outsideWidget(reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt)) {
        // Never paint, close windows or consume input in the hook. Ignore queued presses from a prior opening.
        PostMessageW(card->hwnd, outsidePress, card->outsideSession, 0);
    }
    return CallNextHookEx(nullptr, code, button, data);
}

void GadgetWindow::deactivateFlyout(HWND next) {
    if (!flyoutActivated || !next || next == hwnd || next == taskbarHwnd || menu.ownsPointWindow(next) ||
        menu.visible() || captured || model.view.signingIn || next == taskbarBounds().trayWindow)
        return;
    dismissFlyout();
}

void GadgetWindow::ensureTopmost() {
    if (!hwnd || closing || raisingTopmost || model.config.isDocked() || !model.config.alwaysOnTop ||
        !IsWindowVisible(hwnd) || menu.visible())
        return;
    // SetWindowPos can synchronously send WM_WINDOWPOSCHANGED even without WM_WINDOWPOSCHANGING.
    raisingTopmost = true;
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    raisingTopmost = false;
}

void GadgetWindow::close() {
    if (closing) return;
    closing = true;
    stopReorder();
    stopTaskbarMode();
    for (UINT_PTR id : {pollTimer, clockTimer, spinTimer, appUpdateTimer})
        KillTimer(hwnd, id);
    jobs.cancelAll();
    menu.hide();
    clearFeedback();
    ShowWindow(hwnd, SW_HIDE);
    if (jobs.empty()) DestroyWindow(hwnd);
}

LRESULT GadgetWindow::message(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (taskbarCreatedMessage && msg == taskbarCreatedMessage) {
        failedAttachTray = nullptr;
        tray.reset();
        updateTray();
        if (model.config.isDocked())
            syncTaskbar(true, true);
        else
            ensureTopmost();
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
    case WM_SHOWWINDOW:
        if (!wParam) updateOutsideHook(false);
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        bool ok = surface.paint(hwnd, layout, dpi, surface.isLayered());
        EndPaint(hwnd, &ps);
        if (!ok) model.view.status = L"Graphics device unavailable.";
        return 0;
    }
    case initialRefresh:
        if (closing) return 0;
        if (firstLaunch && !model.options.isolated) jobs.start(hwnd, DiscoverResult{});
        refresh(false);
        return 0;
    case WorkerQueue::finishedMessage:
        if (auto result = jobs.finish(reinterpret_cast<WorkerQueue::Job*>(lParam))) done(*result);
        return 0;
    case WM_TIMER:
        // Quit keeps this timer and the hidden window alive until the last worker hands off.
        if (wParam == WorkerQueue::drainTimer) {
            while (auto result = jobs.finishFailed())
                done(*result);
            return 0;
        }
        if (closing) return 0;
        if (wParam == pollTimer)
            refresh(false);
        else if (wParam == appUpdateTimer)
            checkAppUpdate(false);
        else if (wParam == reorderTimer && animating)
            animationFrame(steadyMillis());
        else if (wParam == spinTimer) {
            model.view.spin = std::fmod(model.view.spin + 12.f, 360.0f);
            arrange();
        } else if (wParam == taskbarTimer) {
            syncTaskbar();
        } else if (wParam == clockTimer) {
            if (widgetVisible()) {
                arrange();
                ensureTopmost();
            } else
                model.view.now = nowEpochSeconds();
            updateTray();
        }
        return 0;
    case WM_WINDOWPOSCHANGED:
        if (lParam && (reinterpret_cast<const WINDOWPOS*>(lParam)->flags & SWP_HIDEWINDOW))
            updateOutsideHook(false);
        if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) ensureTopmost();
        break;
    case WM_POWERBROADCAST:
        if (wParam != PBT_APMRESUMEAUTOMATIC && wParam != PBT_APMRESUMESUSPEND) break;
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
        dpi = HIWORD(wParam);
        if (suppressDpiMove) return 0;
        if (!captured) {
            auto* suggested = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            placedOrigin.reset();
        }
        arrange(true);
        updateTray();
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE)
            deactivateFlyout(reinterpret_cast<HWND>(lParam));
        else if (flyoutOpen() && foregroundWindow() == hwnd)
            flyoutActivated = true;
        break;
    case PopupMenuWindow::visibilityChanged:
        // A newly opened menu must not inherit a queued press from the card or its previous menu.
        if (menu.visible() && outsideHook) ++outsideSession;
        updateOutsideHook(flyoutOpen() && IsWindowVisible(hwnd));
        return outsideHook ? static_cast<LRESULT>(outsideSession) : 0;
    case outsidePress:
        if (outsideHook && wParam == outsideSession && !captured) {
            menu.hide();
            if (!model.view.signingIn) dismissFlyout();
        }
        return 0;
    case PopupMenuWindow::outside:
        if (!wParam)
            deactivateFlyout(reinterpret_cast<HWND>(lParam));
        else if (flyoutOpen() && outsideWidget({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}))
            dismissFlyout();
        return 0;
    case WM_ACTIVATEAPP:
        if (!wParam) {
            if (captured && pressed.action == Action::SetOpacity) cancelDrag();
            clearFeedback();
        }
        break;
    case trayEvent:
        if (lParam == WM_LBUTTONUP)
            visibility(!widgetVisible());
        else if (lParam == WM_RBUTTONUP)
            trayMenu();
        return 0;
    case PopupMenuWindow::selected:
        if (!closing) activate({static_cast<Action>(wParam), -1, {}});
        return 0;
    case WM_CLOSE:
        close();
        return 0;
    case WM_DESTROY: {
        menu.hide();
        stopTaskbarMode();
        tray.remove(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    }
    return inputMessage(hwnd, msg, wParam, lParam);
}

LRESULT GadgetWindow::taskbarMessage(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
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
        // Pass the press through without activating Explorer through its child.
        return MA_NOACTIVATE;
    case WM_DPICHANGED:
        taskbarDpi = HIWORD(wParam);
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
    return inputMessage(window, msg, wParam, lParam);
}

LRESULT GadgetWindow::inputMessage(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
    const bool strip = window == taskbarHwnd;
    auto& state = strip ? stripView : model.view;
    const auto& drawing = strip ? taskbarLayout : layout;
    switch (msg) {
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wParam) == window && LOWORD(lParam) == HTCLIENT) {
            POINT clientPoint{};
            GetCursorPos(&clientPoint);
            ScreenToClient(window, &clientPoint);
            const auto action = drawing.hit(dips(clientPoint.x, window), dips(clientPoint.y, window)).action;
            SetCursor(LoadCursorW(nullptr, (moved || action == Action::ReorderAccount) ? IDC_SIZEALL
                                           : action == Action::Freshness               ? IDC_HAND
                                                                                       : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEHWHEEL:
        if (!strip && (model.view.face != Face::Gadget || !model.config.isCompact())) return 0;
        [[fallthrough]];
    case WM_MOUSEWHEEL: {
        if (drawing.maxScroll <= 0) return 0;
        const float direction = msg == WM_MOUSEHWHEEL ? 1.0f : -1.0f;
        const bool across = strip || (state.face == Face::Gadget && model.config.isCompact());
        const float step = across ? compactPitch : 36.f;
        state.scrollBy(direction * step * GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA, across, drawing.maxScroll);
        if (state.scroll == drawing.scroll) return 0;
        state.focus = {};
        arrange();
        POINT clientPoint{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(window, &clientPoint);
        const auto point = MAKELPARAM(clientPoint.x, clientPoint.y);
        if (model.view.reorder.dragging())
            moveRow(dips(clientPoint.y, window));
        else if (!captured && Rect{0, 0, drawing.width, drawing.height}.contains(dips(clientPoint.x, window),
                                                                                 dips(clientPoint.y, window)))
            mouseMove(window, point);
        else if (captured)
            updatePointer(hit(point, window), false, window);
        else
            clearFeedback();
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (captured) cancelDrag();
        state.focus = {};
        clearFeedback();
        // SetCapture returns the previous owner. Only GetCapture confirms the new one.
        requestCapture(window);
        if (GetCapture() != window) return 0;
        captured = window;
        start = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(window, &start);
        pressed = hit(lParam, window);
        moved = false;
        if (pressed.action == Action::SetOpacity) model.beginOpacity(dips(GET_X_LPARAM(lParam)));
        if (pressed.action == Action::ReorderAccount && pressed.index >= 0)
            grabOffset = dips(GET_Y_LPARAM(lParam)) - drawing.cards.at(pressed.index).y -
                         model.view.reorder.offset(pressed.index);
        GetWindowRect(window, &atPress);
        updatePointer(pressed, false, window);
        return 0;
    case WM_CONTEXTMENU:
        if (!captured) {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (point.x == -1 && point.y == -1) {
                RECT bounds{};
                GetWindowRect(window, &bounds);
                point = {bounds.left + pixels(12), bounds.top + pixels(12)};
            }
            widgetMenu(window, point);
        }
        return 0;
    case WM_RBUTTONDOWN:
        clearFeedback();
        break;
    case WM_MOUSEMOVE:
        if (captured && (GetCapture() != captured || !(wParam & MK_LBUTTON))) {
            cancelDrag();
            arrange();
        }
        if (!captured || captured == window) mouseMove(window, lParam);
        return 0;
    case WM_MOUSEHOVER: {
        // Re-hit queued hover notifications. A delayed hint must never replace explicit feedback.
        const auto target = hit(lParam, window);
        if (!captured && !statusWindow.visible() && !menu.visible() && target.action == Action::Freshness &&
            state.hover.sameTarget(target))
            showStatus(state.tooltip(target));
        return 0;
    }
    case WM_MOUSELEAVE: {
        const bool wasHovered = state.hovered;
        state.hovered = false;
        statusWindow.hide();
        updatePointer({}, strip && wasHovered, window);
        return 0;
    }
    case WM_LBUTTONUP:
        if (captured && (window != captured || GetCapture() != captured)) {
            cancelDrag();
            arrange();
        } else
            mouseUp(window, lParam);
        return 0;
    case WM_LBUTTONDBLCLK:
        // Treat a strip double-click as another press. Only a floating Gadget surface or detail may switch mode.
        if (strip || hit(lParam, window).action == Action::SetOpacity)
            return inputMessage(window, WM_LBUTTONDOWN, wParam, lParam);
        if (!model.view.barFlyout &&
            drawing.togglesOnDoubleClick(dips(GET_X_LPARAM(lParam)), dips(GET_Y_LPARAM(lParam)), model.view.face))
            activate({Action::ToggleCompact, -1, {}});
        return 0;
    case WM_KILLFOCUS:
        if (state.focus.action != Action::Surface) {
            state.focus = {};
            statusWindow.hide();
            arrange();
        }
        break;
    case WM_SYSKEYDOWN:
        if (wParam != VK_UP && wParam != VK_DOWN) break;
        [[fallthrough]];
    case WM_KEYDOWN:
        if (wParam != VK_ESCAPE) {
            if (!captured) keyboard(window, wParam, GetKeyState(VK_SHIFT) < 0, msg == WM_SYSKEYDOWN);
            return 0;
        }
        state.focus = {};
        clearFeedback(true);
        if (flyoutOpen())
            dismissFlyout();
        else if (!captured && model.view.face == Face::Settings)
            activate({Action::Done, -1, {}});
        [[fallthrough]];
    case WM_CANCELMODE:
        if (strip && hidingForStripDrag) return 0;
        [[fallthrough]];
    case WM_CAPTURECHANGED:
        if (captured) {
            cancelDrag();
            arrange();
        }
        return 0;
    }
    return DefWindowProcW(window, msg, wParam, lParam);
}

LRESULT CALLBACK GadgetWindow::proc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    auto self = reinterpret_cast<GadgetWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    // Both HWNDs borrow the same live GadgetWindow. The first creation binds the primary dispatch target.
    if (msg == WM_NCCREATE) {
        self = static_cast<GadgetWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        if (!self->hwnd) self->hwnd = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window, msg, wParam, lParam);
    try {
        return window == self->hwnd ? self->message(msg, wParam, lParam)
                                    : self->taskbarMessage(window, msg, wParam, lParam);
    } catch (...) {
        self->model.view.status = L"Could not complete this operation.";
        return 0;
    }
}

GadgetWindow::GadgetWindow(AppOptions opt)
    : model(std::move(opt)), firstLaunch(!fileExists(model.options.config)) {}

GadgetWindow::~GadgetWindow() {
    menu.hide();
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
    if (!registerWindowClass(module, taskbarClassName.c_str(), nullptr) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    // Saved origins use system-scale DIPs across the virtual desktop. Switch to monitor DPI after creation.
    dpi = GetDpiForSystem();
    auto position = [&](std::optional<double> savedDip, int fallback) {
        return savedDip ? static_cast<int>(std::clamp(*savedDip * dpi / 96.0, -1000000.0, 1000000.0)) : fallback;
    };
    const auto initial = makeLayout(model.config, model.view);
    const auto width = pixels(initial.width);
    DWORD style = WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP | (model.config.alwaysOnTop ? WS_EX_TOPMOST : 0);
    if (!CreateWindowExW(style, windowClass, L"QuotaGadget", WS_POPUP,
                         position(model.config.left, GetSystemMetrics(SM_CXSCREEN) - width - pixels(20)),
                         position(model.config.top, pixels(20)), width, pixels(initial.height), nullptr, nullptr,
                         module, this))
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
    if (!startHidden && !model.config.isDocked()) {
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

void GadgetWindow::fetch(const AccountSpec& account, bool manual) {
    if (model.options.isolated || closing || model.view.resetting == account) return;
    if (jobs.mergeRefresh(account, manual)) return;
    jobs.start(hwnd, FetchResult{account, model.home, manual, false, {}});
    SetTimer(hwnd, spinTimer, 33, nullptr);
}

void GadgetWindow::refresh(bool manual) {
    for (auto& row : model.config.rows)
        fetch(row.account, manual);
    arrange();
}

void GadgetWindow::scheduleAppUpdate() {
    KillTimer(hwnd, appUpdateTimer);
    if (!model.options.isolated && model.config.autoUpdateApp && !model.view.updatingApp) {
        const auto seconds =
            std::clamp<uint64_t>(elapsedSeconds(model.appDue, nowEpochSeconds()), 1, appUpdate::interval);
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

void GadgetWindow::done(WorkerResult& result) {
    if (closing) {
        if (jobs.empty()) DestroyWindow(hwnd);
        return;
    }
    const bool reorder =
        model.view.reorder.lifted() >= 0 || (captured && pressed.action == Action::ReorderAccount);
    const auto effects = model.acceptWorkerResult(result, nowEpochSeconds());
    if (effects.relaunch) {
        if (model.view.face == Face::Settings && model.view.manualUpdateFeedback) arrange(true);
        relaunchOnExit = true;
        close();
        return;
    }
    if (reorder && effects.cancelReorder) stopReorder();
    for (const auto& account : effects.fetch)
        fetch(account, effects.manual);
    if (std::holds_alternative<AppUpdateTaskResult>(result)) scheduleAppUpdate();
    if (!jobs.fetching() && !model.view.resetting && !model.view.signingIn && !model.view.updatingApp) {
        KillTimer(hwnd, spinTimer);
        model.view.spin = 0;
    }
    arrange();
    if (std::holds_alternative<ConsumeResetTask>(result)) showStatus(model.view.status);
    updateTray();
}

} // namespace qg
