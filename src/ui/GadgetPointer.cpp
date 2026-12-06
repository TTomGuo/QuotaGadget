#include "GadgetWindow.h"
#include <windowsx.h>
#include <cmath>

namespace qg {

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
    tooltip.hide();
    updatePointer({});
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
        settings.moveRow(dips(GET_Y_LPARAM(lp)));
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
        settings.animationFrame(now);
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

} // namespace qg
