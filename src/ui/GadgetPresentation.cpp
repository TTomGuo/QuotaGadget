#include "GadgetWindow.h"
#include <windowsx.h>
#include "platform/FileSystem.h"
#include <algorithm>
#include <cmath>

namespace qg {

int GadgetWindow::pixels(float dip) const {
    return static_cast<int>(std::lround(dip * dpi / 96.0f));
}
float GadgetWindow::dips(int px) const {
    return static_cast<float>(px) * 96.0f / dpi;
}
Hit GadgetWindow::hit(LPARAM lp) const {
    return layout.hit(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp)));
}
void GadgetWindow::arrange(bool transition) {
    if (!hwnd || closing) return;
    if (!showsHoverControls()) hideHoverBar();
    RECT r{};
    GetWindowRect(hwnd, &r);
    MONITORINFO info{sizeof(info), {}, {}, 0};
    bool monitor = GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info) != FALSE;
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
    const bool resized = w != r.right - r.left || h != r.bottom - r.top;
    const bool redraw = resized || transition;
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
    if (hoverBar.visible()) updateHoverBar();
}
void GadgetWindow::theme() {
    model.view.light = model.config.lightTheme(systemUsesLightTheme(L"AppsUseLightTheme"));
    lightTray = systemUsesLightTheme(L"SystemUsesLightTheme");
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
    ShowWindow(hwnd, show ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (show) ensureTopmost();
    model.config.hidden = !show;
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
                  buildTrayContextMenu(IsWindowVisible(hwnd), model.config.compact));
}

void GadgetWindow::widgetMenu(POINT point) {
    if (closing) return;
    clearTip();
    hideHoverBar();
    POINT client = point;
    ScreenToClient(hwnd, &client);
    const auto* row = model.selectResetRow(layout.hit(dips(client.x), dips(client.y)));
    const bool busy = model.view.resetting || (row && jobs.fetching(row->account));
    std::optional<RECT> compactCard;
    if (model.config.compact && !GetWindowRect(hwnd, &compactCard.emplace())) return;
    menu.show(hwnd, point, false, model.view.light, buildWidgetContextMenu(model.config.compact, row, busy), compactCard);
}

void GadgetWindow::releasePointer() {
    if (pressed.action == Action::SetOpacity) model.finishOpacity(false);
    captured = false;
    pressed = {};
    model.view.setPointer({});
    moved = false;
    if (GetCapture() == hwnd) ReleaseCapture();
    if (model.view.hovered) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, HOVER_DEFAULT};
        TrackMouseEvent(&track);
    }
}
void GadgetWindow::clearTip() {
    resetStatusAnchor.reset();
    tooltip.hide();
    updatePointer({});
}

void GadgetWindow::showResetStatus() {
    if (model.view.status.empty() || !IsWindowVisible(hwnd)) return;
    POINT anchor{};
    if (!GetCursorPos(&anchor)) return;
    const auto placement = model.config.compact ? TooltipPlacement::HorizontalBar : TooltipPlacement::SideWing;
    tooltip.show(hwnd, anchor, dpi, model.view.light, model.view.status, placement);
    resetStatusAnchor = anchor;
}

void GadgetWindow::updatePointer(Hit target) {
    if (model.view.setPointer(target, captured ? pressed : Hit{})) arrange();
}

void GadgetWindow::hover(LPARAM point, const Hit& target) {
    if (captured) return;
    POINT anchor{GET_X_LPARAM(point) + pixels(12), GET_Y_LPARAM(point) + pixels(18)};
    ClientToScreen(hwnd, &anchor);
    if (model.view.face == Face::Gadget && target.action == Action::Detail && target.index >= 0) {
        const auto& row = model.config.rows.at(static_cast<size_t>(target.index));
        const auto placement = model.config.compact ? TooltipPlacement::HorizontalBar : TooltipPlacement::SideWing;
        tooltip.show(hwnd, anchor, dpi, model.view.light, formatAccountTooltip(row, model.view.now), placement);
    } else {
        tooltip.show(hwnd, anchor, dpi, model.view.light, model.view.tooltip(target));
    }
}

bool GadgetWindow::showsHoverControls() const {
    return model.view.face == Face::Gadget && !model.config.compact;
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
    if (!captured) {
        if (menu.visible()) return;
        if (resetStatusAnchor) {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            // Even showing the Normal hover bar can dismiss the shared tooltip.
            if (ClientToScreen(hwnd, &p) && std::abs(dips(p.x - resetStatusAnchor->x)) <= 4 &&
                std::abs(dips(p.y - resetStatusAnchor->y)) <= 4) return;
            resetStatusAnchor.reset();
        }
        model.view.hovered = true;
        cancelHoverCheck();
        if (showsHoverControls()) updateHoverBar();
        const auto target = hit(lp);
        updatePointer(target);
        if (tooltip.visible()) hover(lp, target);
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, HOVER_DEFAULT};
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
    ClientToScreen(hwnd, &p);
    if (!moved && (std::abs(dips(p.x - start.x)) > 4 || std::abs(dips(p.y - start.y)) > 4)) {
        moved = true;
        hideHoverBar();
    }
    if (!moved) return;
    if (pressed.action == Action::ReorderAccount && model.view.face == Face::Settings) {
        if (!model.view.reorder.dragging()) model.view.reorder.begin(model.config.rows.size(), pressed.index);
        moveRow(dips(GET_Y_LPARAM(lp)));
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
    releasePointer();
    hoverBarLeave();
    if (click) activate(released);
    model.view.setPointer(hit(lp));
    if (savePosition) placedOrigin.reset();
    arrange();
    if (savePosition) {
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
    const bool previousCompact = config.compact;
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
        if (!IsWindowVisible(hwnd)) visibility(true);
        if (model.toggleSetting(config.compact)) {
            if (view.face == Face::Settings) {
                stopReorder();
                model.clearUndoRemove(true);
            }
            view.setFace(Face::Gadget);
        }
        break;
    case Action::Settings:
        if (!IsWindowVisible(hwnd)) visibility(true);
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
    arrange(view.face != previousFace || config.compact != previousCompact);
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
