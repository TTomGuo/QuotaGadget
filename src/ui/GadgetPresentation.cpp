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
        settings.stopReorder();
        model.view.hovered = false;
        clearTip();
        hideHoverBar();
    }
    ShowWindow(hwnd, show ? SW_SHOW : SW_HIDE);
    model.config.hidden = !show;
    model.saveConfigChecked();
    if (show) SetForegroundWindow(hwnd);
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
    const bool busy = model.view.resetting || (row && jobs.mergeRefresh(row->account, false));
    std::optional<RECT> compactCard;
    if (model.config.compact && !GetWindowRect(hwnd, &compactCard.emplace())) return;
    menu.show(hwnd, point, false, model.view.light, buildWidgetContextMenu(model.config.compact, row, busy), compactCard);
}

} // namespace qg
