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

bool GadgetWindow::flyoutOpen() const {
    return model.config.taskbar && (model.view.barFlyout || model.view.face == Face::Settings);
}
void GadgetWindow::dismissFlyout() {
    if (!flyoutOpen()) return;
    model.view.barFlyout = false;
    activate({Action::Done, -1, {}});
}
bool GadgetWindow::widgetVisible() const {
    if (model.config.taskbar) return !model.config.hidden;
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
    stripView.focus = {};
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
void GadgetWindow::prepareTaskbarLayout(const TaskbarBounds& tb) {
    taskbarDpi = tb.dpi;
    const RECT bounds = tb.placementBounds();
    stripView.maxWidth = std::max(140.0f, (bounds.right - bounds.left) * 96.f / tb.dpi - 2 * taskbarLeftMargin);
    stripView.light = model.config.lightTheme(lightTray);
    stripView.now = model.view.now;
    stripView.barFlyout = flyoutOpen();
    stripView.refreshing = model.view.refreshing;
    stripView.spin = model.view.spin;
    stripView.resetting = model.view.resetting;
    taskbarLayout = makeTaskbarLayout(model.config, stripView);
    stripView.scroll = taskbarLayout.scroll;
}
void GadgetWindow::syncTaskbar(bool refreshLayout, bool commit) {
    if (!closing && hwnd && model.config.taskbar && !model.config.hidden)
        presentTaskbar(getTaskbarBounds(), refreshLayout, commit);
}

void GadgetWindow::presentTaskbar(const TaskbarBounds& tb, bool refreshLayout, bool commit) {
    // A vertical tray would clip the horizontal child.
    bool child = !tb.vertical() && tb.trayWindow && tb.trayWindow != failedAttachTray;
    const bool create = !IsWindow(taskbarHwnd) || attachedToTaskbar != child ||
                        (child && GetParent(taskbarHwnd) != tb.trayWindow);
    refreshLayout = refreshLayout || create || tb.dpi != taskbarDpi;
    if (refreshLayout) prepareTaskbarLayout(tb);
    const int w = static_cast<int>(std::lround(taskbarLayout.width * taskbarDpi / 96));
    const int h = static_cast<int>(std::lround(taskbarLayout.height * taskbarDpi / 96));
    const int dockWidth = taskbarDockWidth(taskbarLayout, taskbarDpi);
    for (;;) {
        const POINT pos = resolveTaskbarPosition(tb, dockWidth, h, child, model.config.taskbarOffset);
        if (create) {
            if (taskbarClassName.empty()) {
                taskbarClassName = L"QuotaGadget.Taskbar";
                registerWindowClass(GetModuleHandleW(nullptr), taskbarClassName.c_str(), nullptr);
            }
            destroyTaskbarWindow();
            constexpr DWORD style = WS_EX_TOOLWINDOW | WS_EX_LAYERED;
            taskbarHwnd = CreateWindowExW(style | (child ? 0 : WS_EX_TOPMOST), taskbarClassName.c_str(),
                L"QuotaGadget", WS_POPUP, child ? 0 : pos.x, child ? 0 : pos.y, w, h, nullptr, nullptr,
                GetModuleHandleW(nullptr), this);
            if (child) {
                if (!taskbarHwnd || (!SetParent(taskbarHwnd, tb.trayWindow) && GetParent(taskbarHwnd) != tb.trayWindow)) {
                    failedAttachTray = tb.trayWindow;
                    child = false;
                    continue;
                }
                attachedToTaskbar = true;
                SetWindowLongPtrW(taskbarHwnd, GWL_STYLE, WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS);
                SetWindowPos(taskbarHwnd, HWND_TOP, pos.x, pos.y, w, h, SWP_FRAMECHANGED | SWP_NOACTIVATE);
            } else if (!taskbarHwnd) return;
        }

        const bool hide = !child && (!tb.visible || isFullscreenCoveringMonitor(tb.monitor, taskbarHwnd, tb.trayWindow));
        const bool restored = autoHidden && !hide;
        if (hide && !autoHidden && !create) ShowWindow(taskbarHwnd, SW_HIDE);
        autoHidden = hide;
        if (hide && !create) return;
        bool changed = false;
        if (!create && !(captured && moved)) {
            RECT bounds{};
            GetWindowRect(taskbarHwnd, &bounds);
            if (child) OffsetRect(&bounds, -tb.bar.left, -tb.bar.top);
            changed = bounds.left != pos.x || bounds.top != pos.y || bounds.right - bounds.left != w ||
                      bounds.bottom - bounds.top != h;
            if (changed || restored || (child ? hasSiblingAbove(taskbarHwnd) : isWindowBelow(taskbarHwnd, tb.trayWindow)))
                SetWindowPos(taskbarHwnd, child ? HWND_TOP : HWND_TOPMOST, pos.x, pos.y, w, h, SWP_NOACTIVATE);
        }
        if (refreshLayout || changed || restored) {
            if (taskbarSurface.paint(taskbarHwnd, taskbarLayout, taskbarDpi, create || commit || restored))
                ValidateRect(taskbarHwnd, nullptr);
            else if (create && child) {
                failedAttachTray = tb.trayWindow;
                child = false;
                continue;
            }
        }
        if (!hide && (restored || !IsWindowVisible(taskbarHwnd))) ShowWindow(taskbarHwnd, SW_SHOWNOACTIVATE);
        return;
    }
}
void GadgetWindow::arrange(bool transition) {
    if (!hwnd || closing) return;
    model.view.now = nowEpochSeconds();
    model.view.refreshing = jobs.fetching();
    RECT anchor{};
    bool restoreFloating = false;
    if (model.config.taskbar) {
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
        // Hiding the active popup can clear focus without changing the active HWND.
        if (GetActiveWindow() == hwnd && GetFocus() != hwnd) SetFocus(hwnd);
    } else if (restoreFloating) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        ensureTopmost();
    }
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
    const bool systemLight = model.config.taskbar ? lightTray : systemUsesLightTheme(L"AppsUseLightTheme");
    model.view.light = model.config.lightTheme(systemLight);
    applyFramelessChrome(hwnd, model.view.light);
}
void GadgetWindow::updateTray() {
    if (model.options.noTray || closing) return;
    tray.update(hwnd, dpi, trayEvent, lightTray, formatTraySummary(model.config.rows, 127, nowEpochSeconds()).c_str());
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
    }
    model.config.hidden = !show;
    if (model.config.taskbar) {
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
    POINT point{};
    if (GetCursorPos(&point))
        menu.show(hwnd, point, true, model.config.theme == "auto" ? lightTray : model.view.light,
                  buildTrayContextMenu(widgetVisible(), model.config.compact, model.config.taskbar));
}

void GadgetWindow::widgetMenu(HWND target, POINT point) {
    if (closing) return;
    clearTip();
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
    if (moved) SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    captured = false;
    pressed = {};
    model.view.setPointer({});
    stripView.setPointer({});
    moved = false;
    const HWND target = GetCapture();
    if (target == hwnd || (taskbarHwnd && target == taskbarHwnd)) ReleaseCapture();
    if (target && (target == taskbarHwnd ? stripView.hovered : model.view.hovered)) {
        trackMouse(target, TME_LEAVE);
    }
}
void GadgetWindow::clearTip(bool forceArrange) {
    resetStatusAnchor.reset();
    tooltip.hide();
    updatePointer({}, forceArrange);
}

void GadgetWindow::showResetStatus() {
    const HWND target = model.config.taskbar && !flyoutOpen() ? taskbarHwnd : hwnd;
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

void GadgetWindow::refreshQuotaTip() {
    if (!tooltip.visible() || captured || resetStatusAnchor) return;
    for (HWND window : {taskbarHwnd, hwnd}) {
        if (!window || !IsWindowVisible(window)) continue;
        const auto& state = window == taskbarHwnd ? stripView : model.view;
        const auto target = state.focus.action != Action::Surface ? state.focus :
            Hit{state.hoveredAction, state.hoveredIndex, {}};
        if (target.action == Action::Freshness || (target.action == Action::Detail && target.index >= 0 &&
            static_cast<size_t>(target.index) < model.config.rows.size())) {
            hover(window, 0, target);
            return;
        }
    }
}

void GadgetWindow::hover(HWND ownerTarget, LPARAM point, const Hit& target) {
    if (captured) return;
    const bool strip = ownerTarget == taskbarHwnd;
    POINT anchor{GET_X_LPARAM(point) + pixels(12, ownerTarget), GET_Y_LPARAM(point) + pixels(18, ownerTarget)};
    ClientToScreen(ownerTarget, &anchor);
    if (target.action == Action::Freshness) {
        tooltip.show(hwnd, anchor, dpi, model.view.light, freshnessDetail(model.config.rows, model.view),
                     TooltipPlacement::SideWing, ownerTarget);
        return;
    }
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
        tooltip.showLayout(hwnd, anchor, strip ? taskbarDpi : dpi, hoverView.light, makeAccountHoverLayout(row, hoverView, strip),
                           TooltipPlacement::HorizontalBar, ownerTarget, anchorRect);
    } else {
        tooltip.show(hwnd, anchor, strip ? taskbarDpi : dpi, strip ? stripView.light : model.view.light, model.view.tooltip(target),
                     TooltipPlacement::Pointer, ownerTarget);
    }
}

void GadgetWindow::keyboard(HWND window, WPARAM key, bool shift, bool alt) {
    const bool strip = window == taskbarHwnd;
    auto& state = strip ? stripView : model.view;
    const auto& drawing = strip ? taskbarLayout : layout;
    const Hit current = state.focus;
    const auto action = current.action;
    const bool row = action == Action::Account || action == Action::Remove;
    const bool horizontal = key == VK_LEFT || key == VK_RIGHT;
    const bool themeChoice = action == Action::ThemeAuto || action == Action::ThemeLight || action == Action::ThemeDark;
    const bool enter = key == VK_RETURN || key == VK_SPACE;
    const bool backward = key == VK_UP || key == VK_LEFT || (key == VK_TAB && shift);
    if (!enter && !horizontal && key != VK_TAB && key != VK_UP && key != VK_DOWN &&
        key != VK_HOME && key != VK_END && key != VK_DELETE) return;
    tooltip.hide();
    if (alt && row && (key == VK_UP || key == VK_DOWN)) {
        stopReorder();
        const int next = current.index + (backward ? -1 : 1);
        if (model.moveAccount(current.index, next)) state.focus.index = next;
        updateTray();
    } else if (key == VK_DELETE || (enter && action == Action::Remove)) {
        if (!row) return;
        activate({Action::Remove, current.index, {}});
        if (model.config.rows.empty()) state.focus = {Action::UndoRemove, -1, {}};
        else state.focus.index = std::min(current.index, static_cast<int>(model.config.rows.size()) - 1);
    } else if (action == Action::SetOpacity && (horizontal || key == VK_HOME || key == VK_END)) {
        auto& opacity = model.config.opacity;
        const int previous = opacity;
        const int delta = (backward ? -1 : 1) * (shift ? 1 : 5);
        opacity = key == VK_HOME ? 0 : key == VK_END ? 100 : std::clamp(previous + delta, 0, 100);
        if (previous != opacity && !model.saveConfigChecked()) opacity = previous;
    } else if (enter && action != Action::Surface) {
        if (action == Action::Detail && strip) {
            activate({Action::ToggleFlyout, -1, {}});
            return;
        }
        if (action != Action::Detail && action != Action::Account && action != Action::SetOpacity) {
            activate(current);
            if (action == Action::ModeTaskbar && taskbarHwnd) {
                SetFocus(taskbarHwnd);
                keyboard(taskbarHwnd, VK_HOME, false, false);
            } else if (action == Action::ModeNormal || action == Action::ModeCompact || action == Action::Settings) {
                if (IsWindowVisible(hwnd)) {
                    SetFocus(hwnd);
                    keyboard(hwnd, VK_HOME, false, false);
                }
            } else if (action == Action::UndoRemove && !model.view.undoCount) {
                state.focus = {Action::AddCodex, -1, {}};
                arrange();
            }
            return;
        }
    } else {
        if (strip && action == Action::Surface && !state.hovered) {
            // Expand before collecting keyboard stops, including Shift+Tab from rest.
            state.focus = {Action::Refresh, -1, {}};
            arrange();
        }
        std::vector<Hit> stops;
        for (const auto& r : drawing.regions) {
            if (r.hit.action == Action::ReorderAccount || r.hit.action == Action::Disabled) continue;
            stops.push_back(r.hit);
        }
        if (stops.empty()) return;
        const auto it = std::ranges::find_if(stops, [&](Hit h) {
            return h.action == action && h.index == current.index;
        });
        const auto count = static_cast<int>(stops.size());
        int i = static_cast<int>(it - stops.begin());
        if (key == VK_HOME) i = 0;
        else if (key == VK_END) i = count - 1;
        else i = (i + (backward ? count - 1 : it == stops.end() ? 0 : 1)) % count;
        if (themeChoice && horizontal) {
            if (action == Action::ThemeAuto && backward) i += 3;
            if (action == Action::ThemeDark && !backward) i -= 3;
            activate(stops[i]);
        }
        state.focus = stops[i];
    }

    const auto found = std::ranges::find_if(drawing.regions, [&](const Region& r) {
        return r.hit.action == state.focus.action && r.hit.index == state.focus.index;
    });
    if (found == drawing.regions.end()) return;
    auto r = found->rect;
    if (found->clipped) {
        const bool across = strip || (model.config.compact && state.face == Face::Gadget);
        const auto vp = drawing.viewport;
        const float startAt = across ? r.x - vp.x : r.y - vp.y;
        const float endAt = startAt + (across ? r.w - vp.w : r.h - vp.h);
        const float delta = startAt < 0 ? startAt : std::max(0.f, endAt);
        state.scrollRemainder = 0;
        state.scroll += delta;
        if (across) r.x -= delta;
        else r.y -= delta;
    }
    arrange();
    const auto point = MAKELPARAM(pixels(r.x + r.w / 2, window), pixels(r.y + r.h / 2, window));
    if (enter && action == Action::Detail && !model.config.compact) {
        POINT anchor{GET_X_LPARAM(point), GET_Y_LPARAM(point)};
        ClientToScreen(window, &anchor);
        widgetMenu(window, anchor);
    } else if (state.focus.action == Action::Detail || state.focus.action == Action::Freshness ||
               state.focus.action == Action::Account || state.focus.action == Action::Status ||
               state.focus.action == Action::UpdateApp) {
        hover(window, point, state.focus);
    }
}

bool GadgetWindow::movable(Action action) const {
    return action == Action::Surface || action == Action::Detail;
}
void GadgetWindow::mouseMove(HWND targetWindow, LPARAM lp) {
    const bool strip = targetWindow == taskbarHwnd;
    auto& state = strip ? stripView : model.view;
    if (!captured) {
        if (menu.visible()) return;
        if (resetStatusAnchor) {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (ClientToScreen(targetWindow, &p) && std::abs(dips(p.x - resetStatusAnchor->x, targetWindow)) <= 4 &&
                std::abs(dips(p.y - resetStatusAnchor->y, targetWindow)) <= 4) return;
            resetStatusAnchor.reset();
        }
        const bool wasHovered = state.hovered;
        state.hovered = true;
        const auto target = hit(lp, targetWindow);
        updatePointer(target, strip && !wasHovered, targetWindow);
        if (tooltip.visible()) hover(targetWindow, lp, target);
        trackMouse(targetWindow, tooltip.visible() ? TME_LEAVE : TME_LEAVE | TME_HOVER);
        return;
    }
    if (pressed.action == Action::SetOpacity) {
        if (model.dragOpacity(dips(GET_X_LPARAM(lp), targetWindow))) arrange();
        return;
    }
    updatePointer(hit(lp, targetWindow), false, targetWindow);
    if (!movable(pressed.action) && pressed.action != Action::ReorderAccount) return;
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ClientToScreen(targetWindow, &p);
    if (!moved && (std::abs(dips(p.x - start.x, targetWindow)) > 4 || (!strip && std::abs(dips(p.y - start.y, targetWindow)) > 4))) {
        moved = true;
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        if (strip && flyoutOpen()) {
            model.view.barFlyout = false;
            model.view.setFace(Face::Gadget);
            arrange();
        }
    }
    if (!moved) return;
    if (pressed.action == Action::ReorderAccount && model.view.face == Face::Settings) {
        if (!model.view.reorder.dragging()) model.view.reorder.begin(model.config.rows.size(), pressed.index);
        moveRow(dips(GET_Y_LPARAM(lp), targetWindow));
    } else if (strip && taskbarHwnd) {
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
        if (model.config.taskbar) {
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
    ActionEffects effects;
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
    case Action::Freshness:
        hover(hwnd, MAKELPARAM(pixels(30), pixels(16)), button);
        return;
    case Action::Refresh:
        refresh(true);
        return;
    case Action::ToggleFlyout:
        if (!config.taskbar) return;
        if (flyoutOpen()) { dismissFlyout(); return; }
        view.barFlyout = true;
        view.scroll = 0;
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
    case Action::ToggleStartup:
        model.toggleStartup(setLaunchAtStartup, L"Could not change Windows startup.");
        break;
    case Action::UpdateApp:
        checkAppUpdate(true);
        return;
    case Action::ToggleCompact:
    case Action::ModeNormal:
    case Action::ModeCompact:
    case Action::ModeTaskbar:
    case Action::Settings:
        if (!widgetVisible()) visibility(true);
        [[fallthrough]];
    default:
        effects = model.applyAction(button, true, false);
        if (!effects.handled) return;
        if (effects.transition) stripView = {};
        if (effects.cancelReorder) stopReorder();
        if (effects.alwaysOnTopChanged)
            SetWindowPos(hwnd, config.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (effects.themeChanged) theme();
        if (effects.autoUpdateEnabled.has_value()) scheduleAppUpdate();
    }
    if (config.taskbar != (previousStyle == DisplayStyle::Taskbar)) {
        view.hovered = false; // The pointer was over a different window.
        theme();
    }
    arrange(view.face != previousFace || config.displayStyle() != previousStyle || effects.themeChanged);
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
