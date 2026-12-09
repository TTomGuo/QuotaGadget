#include "GadgetWindow.h"
#include <windowsx.h>
#include "platform/FileSystem.h"
#include <algorithm>
#include <cmath>

namespace qg {

namespace {
int taskbarDockWidth(const Layout& strip, UINT dpi) {
    // Keep room for the controls even at rest so clamping cannot move the strip on hover.
    return static_cast<int>(std::lround((strip.viewport.x + strip.viewport.w + compactControlsWidth) * dpi / 96));
}
}

bool GadgetWindow::isTaskbarActive() const {
    return model.config.taskbar;
}
bool GadgetWindow::flyoutOpen() const {
    return isTaskbarActive() && (model.view.barFlyout || model.view.face == Face::Settings);
}
void GadgetWindow::dismissFlyout() {
    if (!flyoutOpen()) return;
    model.view.barFlyout = false;
    activate({Action::Done, -1, {}});
}
bool GadgetWindow::widgetVisible() const {
    if (isTaskbarActive()) return !model.config.hidden;
    return hwnd && IsWindowVisible(hwnd) != FALSE;
}
int GadgetWindow::pixels(float dip, HWND target) const {
    return static_cast<int>(std::lround(dip * (target && target == taskbarHwnd ? taskbarDpi : dpi) / 96.0f));
}
float GadgetWindow::dips(int px, HWND target) const {
    return static_cast<float>(px) * 96.0f / (target && target == taskbarHwnd ? taskbarDpi : dpi);
}
Hit GadgetWindow::hit(LPARAM lp, HWND target) const {
    return (target && target == taskbarHwnd ? taskbarLayout : layout).hit(dips(GET_X_LPARAM(lp), target), dips(GET_Y_LPARAM(lp), target));
}
void GadgetWindow::destroyTaskbarWindow() {
    taskbarSurface.detachWindow();
    if (taskbarHwnd && IsWindow(taskbarHwnd)) {
        if (GetCapture() == taskbarHwnd) ReleaseCapture();
        DestroyWindow(taskbarHwnd);
    }
    taskbarHwnd = nullptr;
    attachedToTaskbar = false;
    autoHidden = false;
}
void GadgetWindow::stopTaskbarMode() {
    if (taskbarTimerActive && hwnd) {
        KillTimer(hwnd, taskbarTimer);
        taskbarTimerActive = false;
    }
    destroyTaskbarWindow();
}
void GadgetWindow::restoreSavedFloatingOrigin() {
    if (!savedFloatingOrigin || !hwnd) return;
    const POINT target = *savedFloatingOrigin;
    savedFloatingOrigin.reset();
    suppressDpiMove = true;
    SetWindowPos(hwnd, nullptr, target.x, target.y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    if (const UINT nextDpi = GetDpiForWindow(hwnd)) dpi = nextDpi;
    suppressDpiMove = false;
    anchorOrigin = target;
    placedOrigin = target;
}
void GadgetWindow::ensureTaskbarWindow(const TaskbarBounds& tb) {
    destroyTaskbarWindow();

    const HINSTANCE module = GetModuleHandleW(nullptr);
    if (taskbarClassName.empty()) {
        taskbarClassName = L"QuotaGadget.Taskbar";
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = proc;
        wc.hInstance = module;
        wc.style = CS_DBLCLKS;
        wc.lpszClassName = taskbarClassName.c_str();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
    }

    const int w = static_cast<int>(std::lround(taskbarLayout.width * taskbarDpi / 96));
    const int h = static_cast<int>(std::lround(taskbarLayout.height * taskbarDpi / 96));
    constexpr DWORD baseEx = WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE;

    const int dockWidth = taskbarDockWidth(taskbarLayout, taskbarDpi);
    // A child would be clipped to the width of a vertical tray.
    if (!tb.vertical() && tb.trayWindow && tb.trayWindow != failedAttachTray) {
        const POINT rel = resolveTaskbarPosition(tb, dockWidth, h, true, model.config.taskbarOffset);
        HWND candidate = CreateWindowExW(baseEx, taskbarClassName.c_str(), L"QuotaGadget", WS_POPUP,
                                         0, 0, w, h, nullptr, nullptr, module, this);
        if (candidate) {
            if (SetParent(candidate, tb.trayWindow) != nullptr || GetParent(candidate) == tb.trayWindow) {
                SetWindowLongPtrW(candidate, GWL_STYLE, static_cast<LONG_PTR>(WS_CHILD | WS_CLIPSIBLINGS));
                taskbarHwnd = candidate;
                attachedToTaskbar = true;
                SetWindowPos(candidate, HWND_TOP, rel.x, rel.y, w, h, SWP_FRAMECHANGED | SWP_NOACTIVATE);
                if (taskbarSurface.paint(candidate, taskbarLayout, taskbarDpi, true)) {
                    ValidateRect(candidate, nullptr);
                    ShowWindow(candidate, SW_SHOWNOACTIVATE);
                    return;
                }
            }
            DestroyWindow(candidate); // WM_DESTROY detaches the surface and clears taskbarHwnd.
        }
        failedAttachTray = tb.trayWindow;
    }

    const POINT pos = resolveTaskbarPosition(tb, dockWidth, h, false, model.config.taskbarOffset);
    taskbarHwnd = CreateWindowExW(baseEx | WS_EX_TOPMOST, taskbarClassName.c_str(), L"QuotaGadget", WS_POPUP,
                                  pos.x, pos.y, w, h, nullptr, nullptr, module, this);
    if (taskbarHwnd) {
        if (taskbarSurface.paint(taskbarHwnd, taskbarLayout, taskbarDpi, true))
            ValidateRect(taskbarHwnd, nullptr);
        autoHidden = !tb.visible || isFullscreenCoveringMonitor(tb.monitor, taskbarHwnd, tb.trayWindow);
        if (!autoHidden) ShowWindow(taskbarHwnd, SW_SHOWNOACTIVATE);
    }
}
void GadgetWindow::prepareTaskbarLayout(const TaskbarBounds& tb) {
    taskbarDpi = tb.dpi;
    const RECT bounds = tb.placementBounds();
    stripView.maxWidth = std::max(140.0f, (bounds.right - bounds.left) * 96.f / tb.dpi - 2 * taskbarLeftMargin);
    stripView.light = model.config.lightTheme(lightTray);
    stripView.spin = model.view.spin;
    stripView.resetting = model.view.resetting;
    taskbarLayout = makeTaskbarLayout(model.config, stripView);
    stripView.scroll = taskbarLayout.scroll;
}
void GadgetWindow::syncTaskbar(bool refreshLayout, bool commit) {
    if (closing || !hwnd || !isTaskbarActive() || model.config.hidden) return;
    const auto tb = getTaskbarBounds();
    const bool canAttach = !tb.vertical() && tb.trayWindow && tb.trayWindow != failedAttachTray;
    const bool needRecreate = !IsWindow(taskbarHwnd) || attachedToTaskbar != canAttach ||
                              (canAttach && GetParent(taskbarHwnd) != tb.trayWindow);
    const bool dpiChanged = tb.dpi != taskbarDpi;
    if (refreshLayout || needRecreate || dpiChanged) prepareTaskbarLayout(tb);
    if (needRecreate) {
        ensureTaskbarWindow(tb);
        return;
    }

    const int w = static_cast<int>(std::lround(taskbarLayout.width * taskbarDpi / 96));
    const int h = static_cast<int>(std::lround(taskbarLayout.height * taskbarDpi / 96));

    const int dockWidth = taskbarDockWidth(taskbarLayout, taskbarDpi);
    if (attachedToTaskbar) {
        autoHidden = false;
        const bool dragging = captured && moved;
        bool rectChanged = false;
        if (!dragging) {
            const POINT rel = resolveTaskbarPosition(tb, dockWidth, h, true, model.config.taskbarOffset);
            RECT bounds{};
            GetWindowRect(taskbarHwnd, &bounds);
            const int expectedLeft = tb.bar.left + rel.x;
            const int expectedTop = tb.bar.top + rel.y;
            rectChanged = bounds.left != expectedLeft || bounds.top != expectedTop ||
                          (bounds.right - bounds.left) != w || (bounds.bottom - bounds.top) != h;
            const bool siblingAbove = hasSiblingAbove(taskbarHwnd);

            if (rectChanged || siblingAbove)
                SetWindowPos(taskbarHwnd, HWND_TOP, rel.x, rel.y, w, h, SWP_NOACTIVATE);
        }

        if (refreshLayout || dpiChanged || rectChanged) {
            if (taskbarSurface.paint(taskbarHwnd, taskbarLayout, taskbarDpi, commit))
                ValidateRect(taskbarHwnd, nullptr);
        }
        if (!IsWindowVisible(taskbarHwnd))
            ShowWindow(taskbarHwnd, SW_SHOWNOACTIVATE);
        return;
    }

    // Fallback top-level mode when Shell_TrayWnd could not be attached.
    const bool shouldHide = !tb.visible || isFullscreenCoveringMonitor(tb.monitor, taskbarHwnd, tb.trayWindow);
    if (shouldHide) {
        if (!autoHidden) {
            autoHidden = true;
            ShowWindow(taskbarHwnd, SW_HIDE);
        }
        return;
    }

    bool justRestored = false;
    if (autoHidden) {
        autoHidden = false;
        justRestored = true;
    }

    const bool dragging = captured && moved;
    bool topRectChanged = false;
    if (!dragging) {
        const POINT pos = resolveTaskbarPosition(tb, dockWidth, h, false, model.config.taskbarOffset);
        RECT topBounds{};
        GetWindowRect(taskbarHwnd, &topBounds);
        topRectChanged = topBounds.left != pos.x || topBounds.top != pos.y ||
                         (topBounds.right - topBounds.left) != w || (topBounds.bottom - topBounds.top) != h;
        const bool belowTray = isWindowBelow(taskbarHwnd, tb.trayWindow);

        if (topRectChanged || belowTray || justRestored)
            SetWindowPos(taskbarHwnd, HWND_TOPMOST, pos.x, pos.y, w, h, SWP_NOACTIVATE);
    }

    if (refreshLayout || dpiChanged || topRectChanged || justRestored) {
        if (taskbarSurface.paint(taskbarHwnd, taskbarLayout, taskbarDpi, commit || justRestored))
            ValidateRect(taskbarHwnd, nullptr);
    }
    if (justRestored || !IsWindowVisible(taskbarHwnd))
        ShowWindow(taskbarHwnd, SW_SHOWNOACTIVATE);
}
void GadgetWindow::arrange(bool transition) {
    if (!hwnd || closing) return;
    model.view.now = nowEpochSeconds();
    if (!showsHoverControls()) hideHoverBar();
    RECT anchor{};
    bool restoreFloating = false;
    if (isTaskbarActive()) {
        if (!savedFloatingOrigin) {
            RECT floating{};
            GetWindowRect(hwnd, &floating);
            savedFloatingOrigin = anchorOrigin.value_or(POINT{floating.left, floating.top});
        }
        if (model.config.hidden) {
            stopTaskbarMode();
            ShowWindow(hwnd, SW_HIDE);
            return;
        }
        if (!taskbarTimerActive)
            taskbarTimerActive = SetTimer(hwnd, taskbarTimer, 500, nullptr) != 0;
        syncTaskbar(true, transition);
        if (!flyoutOpen() || !GetWindowRect(taskbarHwnd, &anchor)) {
            if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
            return;
        }
    } else if (savedFloatingOrigin || taskbarHwnd || taskbarTimerActive) {
        stopTaskbarMode();
        restoreSavedFloatingOrigin();
        restoreFloating = !model.config.hidden;
    }
    RECT r{};
    GetWindowRect(hwnd, &r);
    const bool anchorToTaskbar = flyoutOpen();
    MONITORINFO info{sizeof(info), {}, {}, 0};
    const HMONITOR display = anchorToTaskbar
                                 ? MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST)
                                 : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (anchorToTaskbar && MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != display) {
        suppressDpiMove = true;
        SetWindowPos(hwnd, nullptr, anchor.left, anchor.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        if (const UINT nextDpi = GetDpiForWindow(hwnd)) dpi = nextDpi;
        suppressDpiMove = false;
        GetWindowRect(hwnd, &r);
    }
    bool monitor = GetMonitorInfoW(display, &info) != FALSE;
    if (monitor) {
        model.view.maxHeight = dips(info.rcWork.bottom - info.rcWork.top) - 8;
        model.view.maxWidth = dips(info.rcWork.right - info.rcWork.left) - 8;
    }
    rebuildLayout();
    const int w = pixels(layout.width), h = pixels(layout.height);
    int x = r.left, y = r.top;
    if (!captured) {
        if (anchorToTaskbar && monitor) {
            const LONG restRight = anchor.left + pixels(taskbarLayout.viewport.x + taskbarLayout.viewport.w + taskbarRestPadding, taskbarHwnd);
            if (restRight > anchor.left && restRight < anchor.right) anchor.right = restRight;
            const RECT placed = placeTaskbarPopupRect(info.rcWork, anchor, {w, h}, pixels(6));
            x = placed.left;
            y = placed.top;
        } else {
            const bool movedExternally =
                !placedOrigin || !anchorOrigin || r.left != placedOrigin->x || r.top != placedOrigin->y;
            if (!movedExternally) {
                x = anchorOrigin->x;
                y = anchorOrigin->y;
            }
            if (monitor) {
                x = std::clamp<LONG>(x, info.rcWork.left, std::max(info.rcWork.left, info.rcWork.right - w));
                y = std::clamp<LONG>(y, info.rcWork.top, std::max(info.rcWork.top, info.rcWork.bottom - h));
            }
            if (movedExternally) anchorOrigin = POINT{x, y};
            placedOrigin = POINT{x, y};
        }
    }
    const bool resized = w != r.right - r.left || h != r.bottom - r.top;
    const bool redraw = resized || transition || restoreFloating;
    if (resized || x != r.left || y != r.top) {
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
        if (redraw) flags |= SWP_NOREDRAW;
        if (!resized) flags |= SWP_NOSIZE;
        SetWindowPos(hwnd, nullptr, x, y, w, h, flags);
    }
    if (redraw || surface.isLayered()) {
        if (!surface.paint(hwnd, layout, dpi, redraw)) InvalidateRect(hwnd, nullptr, FALSE);
        else if (redraw) ValidateRect(hwnd, nullptr);
    } else {
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (anchorToTaskbar && !IsWindowVisible(hwnd)) {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
    } else if (restoreFloating) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        ensureTopmost();
    }
    if (hoverBar.visible()) updateHoverBar();
}
void GadgetWindow::rebuildLayout() {

    const bool rehit = releaseWindow && releaseWindow == hwnd;
    if (rehit) model.view.setPointer(hit(releasePoint));
    layout = makeLayout(model.config, model.view);
    // A click can replace the control under the pointer (e.g. Remove -> Undo).
    if (rehit && model.view.setPointer(hit(releasePoint))) layout = makeLayout(model.config, model.view);
    releaseWindow = nullptr;
    model.view.scroll = layout.scroll;
}
void GadgetWindow::theme() {
    lightTray = systemUsesLightTheme(L"SystemUsesLightTheme");
    const bool systemLight = isTaskbarActive() ? lightTray : systemUsesLightTheme(L"AppsUseLightTheme");
    model.view.light = model.config.lightTheme(systemLight);
    applyFramelessChrome(hwnd, model.view.light);
}
void GadgetWindow::updateTray() {
    if (model.options.noTray || closing) return;
    tray.update(hwnd, dpi, trayEvent, lightTray, formatTraySummary(model.config.rows).c_str());
}
void GadgetWindow::visibility(bool show) {
    if (!show && !tray) {
        model.view.status = L"The notification area is unavailable.";
        arrange();
        return;
    }
    if (!show) {
        stopReorder();
        model.view.hovered = false;
        clearTip();
        hideHoverBar();
    }
    model.config.hidden = !show;
    if (isTaskbarActive()) {
        if (!show) dismissFlyout();
        arrange(true);
    } else {
        ShowWindow(hwnd, show ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (show) ensureTopmost();
    }
    model.saveConfigChecked();
}
void GadgetWindow::trayMenu() {
    if (closing) return;
    model.selectResetRow({});
    clearTip();
    hideHoverBar();
    POINT point{};
    if (GetCursorPos(&point))
        menu.show(hwnd, point, true, model.config.theme == "auto" ? lightTray : model.view.light,
                  buildTrayContextMenu(widgetVisible(), model.config.compact, model.config.taskbar));
}

void GadgetWindow::widgetMenu(HWND target, POINT point) {
    if (closing) return;
    clearTip();
    hideHoverBar();
    POINT client = point;
    ScreenToClient(target, &client);
    const auto* row = model.selectResetRow(hit(MAKELPARAM(client.x, client.y), target));
    const bool busy = model.view.resetting || (row && jobs.fetching(row->account));
    std::optional<RECT> compactCard;
    if ((model.config.compact || target == taskbarHwnd) && !GetWindowRect(target, &compactCard.emplace())) return;
    menu.show(hwnd, point, false, model.view.light,
              buildWidgetContextMenu(model.config.compact, row, busy, model.config.taskbar), compactCard);
}

void GadgetWindow::releasePointer() {
    if (pressed.action == Action::SetOpacity) model.finishOpacity(false);
    captured = false;
    pressed = {};
    model.view.setPointer({});
    stripView.setPointer({});
    moved = false;
    const HWND target = GetCapture();
    if (GetCapture() == hwnd || (taskbarHwnd && GetCapture() == taskbarHwnd)) ReleaseCapture();
    if (target && (target == taskbarHwnd ? stripView.hovered : model.view.hovered)) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, target, HOVER_DEFAULT};
        TrackMouseEvent(&track);
    }
}
void GadgetWindow::clearTip(bool forceArrange) {
    resetStatusAnchor.reset();
    tooltip.hide();
    updatePointer({}, forceArrange);
}

void GadgetWindow::showResetStatus() {
    const HWND target = isTaskbarActive() && !flyoutOpen() ? taskbarHwnd : hwnd;
    if (model.view.status.empty() || !target || !IsWindowVisible(target)) return;
    POINT anchor{};
    if (!GetCursorPos(&anchor)) return;
    const auto placement =
        (model.config.compact || target == taskbarHwnd) ? TooltipPlacement::HorizontalBar : TooltipPlacement::SideWing;
    tooltip.show(hwnd, anchor, target == taskbarHwnd ? taskbarDpi : dpi, model.view.light, model.view.status, placement, target);
    resetStatusAnchor = anchor;
}

void GadgetWindow::updatePointer(Hit target, bool forceArrange, HWND window) {
    auto& state = window && window == taskbarHwnd ? stripView : model.view;
    if (state.setPointer(target, captured ? pressed : Hit{}) || forceArrange) arrange();
}

void GadgetWindow::hover(HWND ownerTarget, LPARAM point, const Hit& target) {
    if (captured) return;
    const bool strip = ownerTarget == taskbarHwnd;
    POINT anchor{GET_X_LPARAM(point) + pixels(12, ownerTarget), GET_Y_LPARAM(point) + pixels(18, ownerTarget)};
    ClientToScreen(ownerTarget, &anchor);
    if ((strip || model.view.face == Face::Gadget) && target.action == Action::Detail && target.index >= 0) {
        if (!strip && !model.config.compact) {
            tooltip.hide();
            return;
        }
        const auto& row = model.config.rows.at(static_cast<size_t>(target.index));
        View hoverView = strip ? stripView : model.view;
        hoverView.now = model.view.now;
        std::optional<RECT> anchorRect;
        if (const auto slot = detailRegionRect(strip ? taskbarLayout : layout, target.index)) {
            RECT bounds;
            if (GetWindowRect(ownerTarget, &bounds)) {
                const LONG left = bounds.left;
                bounds.left = left + pixels(slot->x, ownerTarget);
                bounds.right = left + pixels(slot->x + slot->w, ownerTarget);
                anchorRect = bounds;
            }
        }
        tooltip.showLayout(hwnd, anchor, strip ? taskbarDpi : dpi, hoverView.light, makeAccountHoverLayout(row, hoverView),
                           formatAccountTooltip(row, hoverView.now), TooltipPlacement::HorizontalBar, ownerTarget, anchorRect);
    } else {
        tooltip.show(hwnd, anchor, strip ? taskbarDpi : dpi, strip ? stripView.light : model.view.light, model.view.tooltip(target),
                     TooltipPlacement::Pointer, ownerTarget);
    }
}

bool GadgetWindow::showsHoverControls() const {
    return model.view.face == Face::Gadget && !model.config.compact && (!model.config.taskbar || model.view.barFlyout);
}
void GadgetWindow::updateHoverBar() {
    hoverBar.show(hwnd, dpi, model.view.light, model.view.spin, model.config.alwaysOnTop, model.view.barFlyout);
}
void GadgetWindow::hideHoverBar() {
    cancelHoverCheck();
    hoverBar.hide();
}
void GadgetWindow::cancelHoverCheck() {
    if (!hoverCheckPending) return;
    KillTimer(hwnd, hoverTimer);
    hoverCheckPending = false;
}
HWND GadgetWindow::hoverWindow() const {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return nullptr;
    const auto target = WindowFromPoint(cursor);
    return target == hwnd || hoverBar.ownsPointWindow(target) ? target : nullptr;
}
void GadgetWindow::hoverBarLeave() {
    if (captured || !hoverBar.visible()) return;
    if (const auto sibling = hoverWindow()) {
        cancelHoverCheck();
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_HOVER, sibling, HOVER_DEFAULT};
        TrackMouseEvent(&track);
    } else if (!hoverCheckPending) {
        hoverCheckPending = SetTimer(hwnd, hoverTimer, 75, nullptr) != 0;
        if (!hoverCheckPending) hideHoverBar();
    }
}
bool GadgetWindow::movable(Action action) const {
    return action != Action::SetOpacity && (model.view.face == Face::Gadget || action == Action::Surface);
}
void GadgetWindow::mouseMove(HWND targetWindow, LPARAM lp) {
    const bool strip = targetWindow == taskbarHwnd;
    auto& state = strip ? stripView : model.view;
    if (!captured) {
        if (menu.visible()) return;
        if (resetStatusAnchor) {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            // Even showing the Normal hover bar can dismiss the shared tooltip.
            if (ClientToScreen(targetWindow, &p) && std::abs(dips(p.x - resetStatusAnchor->x, targetWindow)) <= 4 &&
                std::abs(dips(p.y - resetStatusAnchor->y, targetWindow)) <= 4) return;
            resetStatusAnchor.reset();
        }
        const bool wasHovered = state.hovered;
        state.hovered = true;
        cancelHoverCheck();
        if (!strip && showsHoverControls()) updateHoverBar();
        const auto target = hit(lp, targetWindow);
        updatePointer(target, strip && !wasHovered, targetWindow);
        if (tooltip.visible()) hover(targetWindow, lp, target);
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, targetWindow, HOVER_DEFAULT};
        if (!tooltip.visible()) track.dwFlags |= TME_HOVER;
        TrackMouseEvent(&track);
        return;
    }
    if (pressed.action == Action::SetOpacity) {
        if (model.dragOpacity(dips(GET_X_LPARAM(lp), targetWindow))) arrange();
        return;
    }
    updatePointer(hit(lp, targetWindow), false, targetWindow);
    if (!strip && !movable(pressed.action) && pressed.action != Action::ReorderAccount) return;
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ClientToScreen(targetWindow, &p);
    const bool taskbarDrag = strip;
    if (!moved && (std::abs(dips(p.x - start.x, targetWindow)) > 4 || (!taskbarDrag && std::abs(dips(p.y - start.y, targetWindow)) > 4))) {
        moved = true;
        if (strip && flyoutOpen()) {
            model.view.barFlyout = false;
            model.view.setFace(Face::Gadget);
            arrange();
        }
        hideHoverBar();
    }
    if (!moved) return;
    if (pressed.action == Action::ReorderAccount && model.view.face == Face::Settings) {
        if (!model.view.reorder.dragging()) model.view.reorder.begin(model.config.rows.size(), pressed.index);
        moveRow(dips(GET_Y_LPARAM(lp), targetWindow));
    } else if (taskbarDrag && taskbarHwnd) {
        const auto tb = getTaskbarBounds();
        const LONG h = atPress.bottom - atPress.top;
        const auto offset = dips(atPress.left + p.x - start.x - tb.placementBounds().left, targetWindow);
        const POINT pos = resolveTaskbarPosition(tb, taskbarDockWidth(taskbarLayout, taskbarDpi), h, attachedToTaskbar, offset);
        SetWindowPos(taskbarHwnd, attachedToTaskbar ? HWND_TOP : HWND_TOPMOST, pos.x, pos.y, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE);
    } else if (movable(pressed.action)) {
        SetWindowPos(hwnd, nullptr, atPress.left + p.x - start.x, atPress.top + p.y - start.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}
void GadgetWindow::mouseUp(HWND targetWindow, LPARAM lp) {
    if (!captured) return;
    const bool strip = targetWindow == taskbarHwnd;
    auto& state = strip ? stripView : model.view;
    const auto& drawing = strip ? taskbarLayout : layout;
    Hit released = hit(lp, targetWindow);
    const bool inside = Rect{0, 0, drawing.width, drawing.height}.contains(
        dips(GET_X_LPARAM(lp), targetWindow), dips(GET_Y_LPARAM(lp), targetWindow));
    if (!inside) state.hovered = false;
    const bool savePosition = moved && (strip || movable(pressed.action));
    const bool taskbarSave = savePosition && strip;
    const bool slider = pressed.action == Action::SetOpacity;
    if (slider) {
        model.dragOpacity(dips(GET_X_LPARAM(lp), targetWindow));
        model.finishOpacity(true);
    } else if (model.view.reorder.dragging()) {
        model.view.reorder.move(dips(GET_Y_LPARAM(lp), targetWindow) - layout.cards.front().y, grabOffset, steadyMillis());
        const auto now = steadyMillis();
        model.commitAccountReorder(now);
        animationFrame(now);
    }
    const bool click = inside && !slider && !moved && released.action == pressed.action && released.index == pressed.index;
    if (taskbarSave) {
        RECT r{};
        const auto tb = getTaskbarBounds();
        if (GetWindowRect(taskbarHwnd, &r))
            model.config.taskbarOffset = dips(r.left - tb.placementBounds().left, targetWindow);
    }
    state.setPointer({});
    releasePointer();
    hoverBarLeave();
    if (click) {
        releaseWindow = targetWindow;
        if (strip && (released.action == Action::Detail || released.action == Action::Surface)) released.action = Action::ToggleFlyout;
        releasePoint = lp;
        activate(released);
        // Most actions already consumed the release in rebuildLayout().
        if (releaseWindow && !closing && !model.config.hidden) arrange();
        releaseWindow = nullptr;
        return;
    }
    state.setPointer(hit(lp, targetWindow));
    if (savePosition && !taskbarSave) {
        if (isTaskbarActive()) {
            if (!model.setDisplayStyle(DisplayStyle::Normal)) { arrange(); return; }
            model.view.barFlyout = false;
            stopTaskbarMode();
            theme();
        }
        savedFloatingOrigin.reset();
        placedOrigin.reset();
    }
    arrange();
    if (taskbarSave) {
        model.saveConfigChecked();
    } else if (savePosition) {
        RECT r{};
        GetWindowRect(hwnd, &r);
        double scale = GetDpiForSystem() / 96.0;
        model.config.left = r.left / scale;
        model.config.top = r.top / scale;
        model.saveConfigChecked();
    }
}

void GadgetWindow::activate(const Hit& button) {
    auto& config = model.config;
    auto& view = model.view;
    clearTip();
    const auto previousFace = view.face;
    const auto previousStyle = config.displayStyle();
    const bool previousTaskbarActive = isTaskbarActive();
    switch (button.action) {
    case Action::UseReset: {
        const auto* row = model.selectedResetRow();
        if (const auto* target = model.confirmResetRow(row && jobs.fetching(row->account)))
            menu.replace(buildResetConfirmation(*target));
        else {
            menu.hide();
            showResetStatus();
        }
        return;
    }
    case Action::ConfirmReset: {
        const auto* row = model.selectedResetRow();
        if (auto task = model.prepareReset(row && jobs.fetching(row->account))) {
            try {
                jobs.start(hwnd, std::move(*task));
            } catch (...) {
                model.view.resetting.reset();
                throw;
            }
            SetTimer(hwnd, spinTimer, 33, nullptr);
            arrange();
        } else showResetStatus();
        return;
    }
    case Action::Refresh:
        refresh(true);
        return;
    case Action::ToggleCompact:
    case Action::ModeNormal:
    case Action::ModeCompact:
    case Action::ModeTaskbar: {
        if (!widgetVisible()) visibility(true);
        const auto next = button.action == Action::ModeTaskbar ? DisplayStyle::Taskbar
                          : button.action == Action::ModeCompact ? DisplayStyle::Compact
                          : button.action == Action::ModeNormal ? DisplayStyle::Normal
                          : config.displayStyle() == DisplayStyle::Normal ? DisplayStyle::Compact : DisplayStyle::Normal;
        if (model.setDisplayStyle(next)) {
            view.barFlyout = false;
            stripView = {};
            if (view.face == Face::Settings) {
                stopReorder();
                model.clearUndoRemove(true);
            }
            view.setFace(Face::Gadget);
        }
        break;
    }
    case Action::ToggleFlyout:
        if (!config.taskbar) return;
        if (flyoutOpen()) { dismissFlyout(); return; }
        view.barFlyout = true;
        view.scroll = 0;
        break;
    case Action::Settings:
        if (!widgetVisible()) visibility(true);

        view.setFace(Face::Settings);
        break;
    case Action::Done:
        stopReorder();
        model.clearUndoRemove(true);
        view.setFace(Face::Gadget);
        break;
    case Action::Hide:
        visibility(false);
        return;
    case Action::Show:
        visibility(true);
        return;
    case Action::Quit:
        close();
        return;
    case Action::Remove:
        stopReorder();
        model.removeAccountRow(button.index);
        break;
    case Action::UndoRemove:
        stopReorder();
        model.undoRemoveAccount();
        break;
    case Action::AddCodex:
        add(ProviderKind::Codex);
        return;
    case Action::AddClaude:
        add(ProviderKind::Claude);
        return;
    case Action::AddAntigravity:
        add(ProviderKind::Antigravity);
        return;
    case Action::Cancel:
        jobs.cancelSignIn();
        view.status = L"Cancelling sign-in…";
        break;
    case Action::AlwaysOnTop:
        model.toggleSetting(config.alwaysOnTop);
        SetWindowPos(hwnd, config.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        break;
    case Action::ToggleStartup:
        model.toggleStartup(setLaunchAtStartup, L"Could not change Windows startup.");
        break;
    case Action::ThemeAuto:
    case Action::ThemeDark:
    case Action::ThemeLight:
        model.setTheme(button.action, false);
        theme();
        break;
    case Action::AutoUpdateApp:
        if (model.toggleSetting(config.autoUpdateApp)) scheduleAppUpdate();
        break;
    case Action::UpdateApp:
        checkAppUpdate(true);
        return;
    default:
        return;
    }
    if (isTaskbarActive() != previousTaskbarActive) {
        view.hovered = false; // The pointer was over a different window.
        theme();
    }
    arrange(view.face != previousFace || config.displayStyle() != previousStyle ||
            button.action == Action::ThemeAuto || button.action == Action::ThemeDark || button.action == Action::ThemeLight);
    updateTray();
}

void GadgetWindow::add(ProviderKind provider) {
    if (auto task = model.prepareAddAccount(provider)) {
        try {
            jobs.start(hwnd, std::move(*task));
            SetTimer(hwnd, spinTimer, 33, nullptr);
        } catch (...) {
            model.view.signingIn = false;
            throw;
        }
    }
    arrange();
}

void GadgetWindow::stopReorder() {
    if (animating) KillTimer(hwnd, reorderTimer);
    animating = false;
    model.view.reorder.clear();
    releasePointer();
}
void GadgetWindow::animationFrame(uint64_t now) {
    bool active = model.view.reorder.advance(now);
    if (active && !animating)
        animating = SetTimer(hwnd, reorderTimer, 16, nullptr) != 0;
    if (!active && animating) {
        KillTimer(hwnd, reorderTimer);
        animating = false;
    }
    if (active && !animating) model.view.reorder.clear();
    layout = makeLayout(model.config, model.view);
    InvalidateRect(hwnd, nullptr, FALSE);
}
void GadgetWindow::cancelDrag() {
    const bool reorder = animating || model.view.reorder.dragging();
    releasePointer();
    if (reorder) {
        const auto now = steadyMillis();
        model.view.reorder.finish(false, now);
        animationFrame(now);
    }
}
void GadgetWindow::moveRow(float clientY) {
    if (layout.cards.empty()) return;
    auto now = steadyMillis();
    model.view.reorder.move(clientY - layout.cards.front().y, grabOffset, now);
    animationFrame(now);
}

} // namespace qg
