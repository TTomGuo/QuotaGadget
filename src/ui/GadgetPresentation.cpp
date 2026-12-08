#include "GadgetWindow.h"
#include <windowsx.h>
#include "platform/FileSystem.h"
#include <algorithm>
#include <cmath>

namespace qg {

bool GadgetWindow::isTaskbarActive() const {
    return model.config.taskbar && model.view.face == Face::Gadget;
}
HWND GadgetWindow::activeHwnd() const {
    return isTaskbarActive() && taskbarHwnd ? taskbarHwnd : hwnd;
}
UINT GadgetWindow::activeDpi() const {
    return isTaskbarActive() ? taskbarDpi : dpi;
}
bool GadgetWindow::widgetVisible() const {
    if (isTaskbarActive()) return !model.config.hidden;
    return hwnd && IsWindowVisible(hwnd) != FALSE;
}
int GadgetWindow::pixels(float dip) const {
    return static_cast<int>(std::lround(dip * activeDpi() / 96.0f));
}
float GadgetWindow::dips(int px) const {
    return static_cast<float>(px) * 96.0f / activeDpi();
}
Hit GadgetWindow::hit(LPARAM lp) const {
    return layout.hit(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp)));
}
void GadgetWindow::destroyTaskbarWindow() {
    taskbarSurface.detachWindow();
    if (taskbarHwnd && IsWindow(taskbarHwnd)) {
        if (GetCapture() == taskbarHwnd) ReleaseCapture();
        DestroyWindow(taskbarHwnd);
    }
    taskbarHwnd = nullptr;
    attachedToTaskbar = false;
    attachedTray = nullptr;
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

    const int w = pixels(layout.width);
    const int h = pixels(layout.height);
    constexpr DWORD baseEx = WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE;

    if (tb.trayWindow && tb.trayWindow != failedAttachTray) {
        const POINT rel = resolveTaskbarPosition(taskbarDpi, tb.bar, w, h, true, model.config.taskbarOffset);
        HWND candidate = CreateWindowExW(baseEx, taskbarClassName.c_str(), L"QuotaGadget", WS_POPUP,
                                         0, 0, w, h, nullptr, nullptr, module, this);
        if (candidate) {
            if (SetParent(candidate, tb.trayWindow) != nullptr || GetParent(candidate) == tb.trayWindow) {
                SetWindowLongPtrW(candidate, GWL_STYLE, static_cast<LONG_PTR>(WS_CHILD | WS_CLIPSIBLINGS));
                taskbarHwnd = candidate;
                attachedToTaskbar = true;
                attachedTray = tb.trayWindow;
                failedAttachTray = nullptr;
                SetWindowPos(taskbarHwnd, HWND_TOP, rel.x, rel.y, w, h, SWP_FRAMECHANGED | SWP_NOACTIVATE);
            } else {
                failedAttachTray = tb.trayWindow;
                DestroyWindow(candidate);
            }
        } else {
            failedAttachTray = tb.trayWindow;
        }
    }

    if (!taskbarHwnd) {
        const POINT pos = resolveTaskbarPosition(taskbarDpi, tb.bar, w, h, false, model.config.taskbarOffset);
        taskbarHwnd = CreateWindowExW(baseEx | WS_EX_TOPMOST, taskbarClassName.c_str(), L"QuotaGadget", WS_POPUP,
                                      pos.x, pos.y, w, h, nullptr, nullptr, module, this);
    }

    if (taskbarHwnd && !model.config.hidden && !autoHidden) {
        if (taskbarSurface.paint(taskbarHwnd, layout, taskbarDpi, true))
            ValidateRect(taskbarHwnd, nullptr);
        ShowWindow(taskbarHwnd, SW_SHOWNOACTIVATE);
    }
}
void GadgetWindow::syncTaskbar(bool forcePaint, const TaskbarBounds* precomputed) {
    if (closing || !hwnd || !isTaskbarActive()) return;

    const auto tb = precomputed ? *precomputed : getTaskbarBounds();
    const bool canAttachNewTray =
        tb.trayWindow && tb.trayWindow != failedAttachTray &&
        (!attachedToTaskbar || attachedTray != tb.trayWindow || GetParent(taskbarHwnd) != tb.trayWindow);
    const bool needRecreate = !taskbarHwnd || !IsWindow(taskbarHwnd) || canAttachNewTray;
    if (needRecreate) {
        taskbarDpi = tb.dpi;
        const LONG barWidth = tb.bar.right - tb.bar.left;
        const LONG marginPx = pixels(static_cast<float>(taskbarLeftMargin));
        model.view.maxWidth = std::max(140.0f, dips(std::max<LONG>(0, barWidth - 2 * marginPx)));
        model.view.now = nowEpochSeconds();
        layout = makeLayout(model.config, model.view);
        model.view.scroll = layout.scroll;
        ensureTaskbarWindow(tb);
        return;
    }

    if (model.config.hidden) return;

    const bool dpiChanged = tb.dpi != taskbarDpi;
    if (dpiChanged) {
        taskbarDpi = tb.dpi;
        const LONG barWidth = tb.bar.right - tb.bar.left;
        const LONG marginPx = pixels(static_cast<float>(taskbarLeftMargin));
        model.view.maxWidth = std::max(140.0f, dips(std::max<LONG>(0, barWidth - 2 * marginPx)));
        model.view.now = nowEpochSeconds();
        layout = makeLayout(model.config, model.view);
        model.view.scroll = layout.scroll;
    }

    const int w = pixels(layout.width);
    const int h = pixels(layout.height);

    if (attachedToTaskbar) {
        autoHidden = false;
        const bool dragging = captured && moved;
        bool rectChanged = false;
        if (!dragging) {
            const POINT rel = resolveTaskbarPosition(taskbarDpi, tb.bar, w, h, true, model.config.taskbarOffset);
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

        if (forcePaint || dpiChanged || rectChanged) {
            if (taskbarSurface.paint(taskbarHwnd, layout, taskbarDpi, true))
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
        const POINT pos = resolveTaskbarPosition(taskbarDpi, tb.bar, w, h, false, model.config.taskbarOffset);
        RECT topBounds{};
        GetWindowRect(taskbarHwnd, &topBounds);
        topRectChanged = topBounds.left != pos.x || topBounds.top != pos.y ||
                         (topBounds.right - topBounds.left) != w || (topBounds.bottom - topBounds.top) != h;
        const bool belowTray = isWindowBelow(taskbarHwnd, tb.trayWindow);

        if (topRectChanged || belowTray || justRestored)
            SetWindowPos(taskbarHwnd, HWND_TOPMOST, pos.x, pos.y, w, h, SWP_NOACTIVATE);
    }

    if (forcePaint || dpiChanged || topRectChanged || justRestored) {
        if (taskbarSurface.paint(taskbarHwnd, layout, taskbarDpi, true))
            ValidateRect(taskbarHwnd, nullptr);
    }
    if (justRestored || !IsWindowVisible(taskbarHwnd))
        ShowWindow(taskbarHwnd, SW_SHOWNOACTIVATE);
}
void GadgetWindow::arrange(bool transition) {
    if (!hwnd || closing) return;
    if (!showsHoverControls()) hideHoverBar();
    if (isTaskbarActive()) {
        if (!taskbarTimerActive)
            taskbarTimerActive = SetTimer(hwnd, taskbarTimer, 500, nullptr) != 0;
        if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
        taskbarSettingsAnchor.reset();
        restoreSavedFloatingOrigin();
        const auto tb = getTaskbarBounds();
        taskbarDpi = tb.dpi;
        const LONG barWidth = tb.bar.right - tb.bar.left;
        const LONG marginPx = pixels(static_cast<float>(taskbarLeftMargin));
        model.view.maxWidth = std::max(140.0f, dips(std::max<LONG>(0, barWidth - 2 * marginPx)));
        model.view.now = nowEpochSeconds();
        layout = makeLayout(model.config, model.view);
        model.view.scroll = layout.scroll;
        if (!model.config.hidden) syncTaskbar(true, &tb);
        return;
    }
    bool restoreFloating = false;
    if (taskbarHwnd || taskbarTimerActive) {
        stopTaskbarMode();
        restoreFloating = !model.config.hidden && !IsWindowVisible(hwnd);
    }
    if (model.view.face != Face::Settings) {
        taskbarSettingsAnchor.reset();
        restoreSavedFloatingOrigin();
    }
    RECT r{};
    GetWindowRect(hwnd, &r);
    const bool anchorToTaskbar = model.view.face == Face::Settings && taskbarSettingsAnchor.has_value();
    MONITORINFO info{sizeof(info), {}, {}, 0};
    const HMONITOR display = anchorToTaskbar
                                 ? MonitorFromRect(&*taskbarSettingsAnchor, MONITOR_DEFAULTTONEAREST)
                                 : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (anchorToTaskbar && MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != display) {
        suppressDpiMove = true;
        SetWindowPos(hwnd, nullptr, taskbarSettingsAnchor->left, taskbarSettingsAnchor->top, 0, 0,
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
    model.view.now = nowEpochSeconds();
    layout = makeLayout(model.config, model.view);
    model.view.scroll = layout.scroll;
    const int w = pixels(layout.width), h = pixels(layout.height);
    int x = r.left, y = r.top;
    if (!captured) {
        if (anchorToTaskbar && monitor) {
            const RECT placed = placeTaskbarPopupRect(info.rcWork, *taskbarSettingsAnchor, {w, h}, pixels(6));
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
    if (redraw && surface.paint(hwnd, layout, dpi, true))
        ValidateRect(hwnd, nullptr);
    else
        InvalidateRect(hwnd, nullptr, FALSE);
    if (restoreFloating) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        ensureTopmost();
    }
    if (hoverBar.visible()) updateHoverBar();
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
        autoHidden = false;
        if (!show) {
            if (taskbarHwnd) ShowWindow(taskbarHwnd, SW_HIDE);
        } else {
            arrange(true);
        }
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

void GadgetWindow::widgetMenu(POINT point) {
    if (closing) return;
    clearTip();
    hideHoverBar();
    const HWND target = activeHwnd();
    POINT client = point;
    ScreenToClient(target, &client);
    const auto* row = model.selectResetRow(layout.hit(dips(client.x), dips(client.y)));
    const bool busy = model.view.resetting || (row && jobs.fetching(row->account));
    std::optional<RECT> compactCard;
    if ((model.config.compact || model.config.taskbar) && !GetWindowRect(target, &compactCard.emplace())) return;
    menu.show(hwnd, point, false, model.view.light,
              buildWidgetContextMenu(model.config.compact, row, busy, model.config.taskbar), compactCard);
}

void GadgetWindow::releasePointer() {
    if (pressed.action == Action::SetOpacity) model.finishOpacity(false);
    captured = false;
    pressed = {};
    model.view.setPointer({});
    moved = false;
    const HWND target = activeHwnd();
    if (GetCapture() == hwnd || (taskbarHwnd && GetCapture() == taskbarHwnd)) ReleaseCapture();
    if (model.view.hovered && target) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, target, HOVER_DEFAULT};
        TrackMouseEvent(&track);
    }
}
void GadgetWindow::clearTip() {
    resetStatusAnchor.reset();
    tooltip.hide();
    updatePointer({});
}

void GadgetWindow::showResetStatus() {
    const HWND target = activeHwnd();
    if (model.view.status.empty() || !target || !IsWindowVisible(target)) return;
    POINT anchor{};
    if (!GetCursorPos(&anchor)) return;
    const auto placement =
        (model.config.compact || model.config.taskbar) ? TooltipPlacement::HorizontalBar : TooltipPlacement::SideWing;
    tooltip.show(hwnd, anchor, activeDpi(), model.view.light, model.view.status, placement, target);
    resetStatusAnchor = anchor;
}

void GadgetWindow::updatePointer(Hit target) {
    if (model.view.setPointer(target, captured ? pressed : Hit{})) arrange();
}

void GadgetWindow::hover(LPARAM point, const Hit& target) {
    if (captured) return;
    const HWND ownerTarget = activeHwnd();
    POINT anchor{GET_X_LPARAM(point) + pixels(12), GET_Y_LPARAM(point) + pixels(18)};
    ClientToScreen(ownerTarget, &anchor);
    if (model.view.face == Face::Gadget && target.action == Action::Detail && target.index >= 0) {
        const auto& row = model.config.rows.at(static_cast<size_t>(target.index));
        const auto placement =
            (model.config.compact || model.config.taskbar) ? TooltipPlacement::HorizontalBar : TooltipPlacement::SideWing;
        tooltip.show(hwnd, anchor, activeDpi(), model.view.light, formatAccountTooltip(row, model.view.now), placement,
                     ownerTarget);
    } else {
        tooltip.show(hwnd, anchor, activeDpi(), model.view.light, model.view.tooltip(target),
                     TooltipPlacement::Pointer, ownerTarget);
    }
}

bool GadgetWindow::showsHoverControls() const {
    return model.view.face == Face::Gadget && !model.config.compact && !model.config.taskbar;
}
void GadgetWindow::updateHoverBar() {
    hoverBar.show(hwnd, dpi, model.view.light, model.view.spin, model.config.alwaysOnTop);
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
void GadgetWindow::mouseMove(LPARAM lp) {
    const HWND targetWindow = activeHwnd();
    if (!captured) {
        if (menu.visible()) return;
        if (resetStatusAnchor) {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            // Even showing the Normal hover bar can dismiss the shared tooltip.
            if (ClientToScreen(targetWindow, &p) && std::abs(dips(p.x - resetStatusAnchor->x)) <= 4 &&
                std::abs(dips(p.y - resetStatusAnchor->y)) <= 4) return;
            resetStatusAnchor.reset();
        }
        model.view.hovered = true;
        cancelHoverCheck();
        if (showsHoverControls()) updateHoverBar();
        const auto target = hit(lp);
        updatePointer(target);
        if (tooltip.visible()) hover(lp, target);
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, targetWindow, HOVER_DEFAULT};
        if (!tooltip.visible()) track.dwFlags |= TME_HOVER;
        TrackMouseEvent(&track);
        return;
    }
    if (pressed.action == Action::SetOpacity) {
        if (model.dragOpacity(dips(GET_X_LPARAM(lp)))) arrange();
        return;
    }
    updatePointer(hit(lp));
    if (!movable(pressed.action) && pressed.action != Action::ReorderAccount) return;
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ClientToScreen(targetWindow, &p);
    const bool taskbarDrag = isTaskbarActive();
    if (!moved && (std::abs(dips(p.x - start.x)) > 4 || (!taskbarDrag && std::abs(dips(p.y - start.y)) > 4))) {
        moved = true;
        hideHoverBar();
    }
    if (!moved) return;
    if (pressed.action == Action::ReorderAccount && model.view.face == Face::Settings) {
        if (!model.view.reorder.dragging()) model.view.reorder.begin(model.config.rows.size(), pressed.index);
        moveRow(dips(GET_Y_LPARAM(lp)));
    } else if (taskbarDrag && taskbarHwnd) {
        const auto tb = getTaskbarBounds();
        const LONG w = atPress.right - atPress.left;
        const LONG h = atPress.bottom - atPress.top;
        const LONG margin = pixels(static_cast<float>(taskbarLeftMargin));
        const LONG maxOffset = std::max(margin, (tb.bar.right - tb.bar.left) - w - margin);
        const LONG offsetX = std::clamp(atPress.left + (p.x - start.x) - tb.bar.left, margin, maxOffset);
        const LONG offsetY = ((tb.bar.bottom - tb.bar.top) - h) / 2;
        if (attachedToTaskbar)
            SetWindowPos(taskbarHwnd, HWND_TOP, offsetX, offsetY, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        else
            SetWindowPos(taskbarHwnd, HWND_TOPMOST, tb.bar.left + offsetX, tb.bar.top + offsetY, 0, 0,
                         SWP_NOSIZE | SWP_NOACTIVATE);
    } else if (movable(pressed.action)) {
        SetWindowPos(hwnd, nullptr, atPress.left + p.x - start.x, atPress.top + p.y - start.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}
void GadgetWindow::mouseUp(LPARAM lp) {
    if (!captured) return;
    Hit released = hit(lp);
    if (!Rect{0, 0, layout.width, layout.height}.contains(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp))))
        model.view.hovered = false;
    const bool savePosition = moved && movable(pressed.action);
    const bool taskbarSave = savePosition && isTaskbarActive() && taskbarHwnd;
    const bool slider = pressed.action == Action::SetOpacity;
    if (slider) {
        model.dragOpacity(dips(GET_X_LPARAM(lp)));
        model.finishOpacity(true);
    } else if (model.view.reorder.dragging()) {
        model.view.reorder.move(dips(GET_Y_LPARAM(lp)) - layout.cards.front().y, grabOffset, steadyMillis());
        const auto now = steadyMillis();
        model.commitAccountReorder(now);
        animationFrame(now);
    }
    bool click = !slider && !moved && released.action == pressed.action && released.index == pressed.index;
    if (taskbarSave) {
        RECT r{};
        const auto tb = getTaskbarBounds();
        if (GetWindowRect(taskbarHwnd, &r)) {
            const LONG margin = pixels(static_cast<float>(taskbarLeftMargin));
            const LONG maxOffset = std::max(margin, (tb.bar.right - tb.bar.left) - (r.right - r.left) - margin);
            const LONG offsetX = std::clamp(r.left - tb.bar.left, margin, maxOffset);
            model.config.taskbarOffset = static_cast<double>(dips(offsetX));
        }
    }
    releasePointer();
    hoverBarLeave();
    const HWND beforeClick = activeHwnd();
    if (click) activate(released);
    if (activeHwnd() == beforeClick)
        model.view.setPointer(hit(lp));
    else
        model.view.setPointer({});
    if (savePosition && !taskbarSave) {
        taskbarSettingsAnchor.reset();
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
            if (view.face == Face::Settings) {
                stopReorder();
                model.clearUndoRemove(true);
            }
            view.setFace(Face::Gadget);
        }
        break;
    }
    case Action::Settings:
        if (!widgetVisible()) visibility(true);
        if (isTaskbarActive()) {
            if (!savedFloatingOrigin) {
                RECT floating{};
                if (anchorOrigin)
                    savedFloatingOrigin = *anchorOrigin;
                else if (GetWindowRect(hwnd, &floating))
                    savedFloatingOrigin = POINT{floating.left, floating.top};
            }
            RECT anchor{};
            if (taskbarHwnd && GetWindowRect(taskbarHwnd, &anchor)) {
                taskbarSettingsAnchor = anchor;
            } else {
                const auto tb = getTaskbarBounds();
                const int w = pixels(layout.width), h = pixels(layout.height);
                const POINT pos = resolveTaskbarPosition(tb.dpi, tb.bar, w, h, false, model.config.taskbarOffset);
                taskbarSettingsAnchor = RECT{pos.x, pos.y, pos.x + w, pos.y + h};
            }
        }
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
    if (isTaskbarActive() != previousTaskbarActive) theme();
    arrange(view.face != previousFace || config.displayStyle() != previousStyle);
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
    auto now = steadyMillis();
    model.view.reorder.finish(false, now);
    releasePointer();
    animationFrame(now);
}
void GadgetWindow::moveRow(float clientY) {
    if (layout.cards.empty()) return;
    auto now = steadyMillis();
    model.view.reorder.move(clientY - layout.cards.front().y, grabOffset, now);
    animationFrame(now);
}

} // namespace qg
