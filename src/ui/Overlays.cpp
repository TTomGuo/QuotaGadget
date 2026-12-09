#include "Overlays.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace qg {

namespace {
TextExtent measureText(const Item& item, float width, void* ctx) {
    const auto metrics = static_cast<Surface*>(ctx)->measureText(item, width);
    return {metrics.widthIncludingTrailingWhitespace, metrics.height};
}
ScreenEdges<LONG> edges(RECT rect) {
    return {rect.left, rect.top, rect.right, rect.bottom};
}
} // namespace

Layout makeTooltipLayout(Surface& surface, std::wstring_view text, bool light, float maxWidth, float maxHeight) {
    return buildTooltipLayout(text, light, maxWidth, maxHeight, measureText, &surface);
}

PopupHost::~PopupHost() {
    if (!window) return;
    SetWindowLongPtrW(window, GWLP_USERDATA, 0); // Derived message handlers are no longer alive.
    DestroyWindow(window);
}

template<class Popup> LRESULT CALLBACK PopupHost::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    auto* popup = reinterpret_cast<Popup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        popup = static_cast<Popup*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        popup->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(popup));
    }
    if (!popup || msg == WM_NCDESTROY) {
        if (popup) {
            popup->surface.detachWindow();
            popup->window = nullptr;
            popup->showing = false;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    try {
        if (msg == WM_ERASEBKGND) return 1;
        if (msg == WM_PAINT) {
            PAINTSTRUCT paint{};
            BeginPaint(hwnd, &paint);
            const bool ok = popup->repaint();
            EndPaint(hwnd, &paint);
            if (!ok) popup->hide();
            return 0;
        }
        return popup->message(msg, wp, lp);
    } catch (...) {
        popup->hide();
        return 0;
    }
}

LRESULT TooltipWindow::message(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, msg, wp, lp);
}

void TooltipWindow::show(HWND owner, POINT anchor, UINT dpi, bool light, std::wstring_view text,
                         TooltipPlacement placement, HWND anchorWindow) {
    showImpl(owner, anchor, dpi, light, nullptr, text, placement, anchorWindow);
}

void TooltipWindow::showLayout(HWND owner, POINT anchor, UINT dpi, bool light, const Layout& layout,
                               TooltipPlacement placement, HWND anchorWindow,
                               std::optional<RECT> anchorRect) {
    showImpl(owner, anchor, dpi, light, &layout, {}, placement, anchorWindow, anchorRect);
}

void TooltipWindow::showImpl(HWND owner, POINT anchor, UINT dpi, bool light, const Layout* content,
                             std::wstring_view text, TooltipPlacement placement, HWND anchorWindow,
                             std::optional<RECT> anchorRect) {
    if (!content && text.empty()) {
        hide();
        return;
    }
    if (!window) {
        window = createFramelessPopup(owner, L"QuotaGadget.Tooltip", proc<TooltipWindow>,
                                      WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, {0, 0, 1, 1}, this);
        if (!window) return;
    }

    MONITORINFO monitor;
    monitor.cbSize = sizeof(monitor);
    const HWND targetWindow = anchorWindow ? anchorWindow : owner;
    const bool pointer = placement == TooltipPlacement::Pointer;
    const auto display = pointer ? MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST)
                       : anchorRect ? MonitorFromRect(&*anchorRect, MONITOR_DEFAULTTONEAREST)
                                    : MonitorFromWindow(targetWindow, MONITOR_DEFAULTTONEAREST);
    RECT bounds;
    if (anchorRect) bounds = *anchorRect;
    else if (!GetWindowRect(targetWindow, &bounds)) return;
    if (!GetMonitorInfoW(display, &monitor)) return;
    const auto& work = monitor.rcWork;
    if (showing && light == lightTheme && dpi == shownDpi && placement == shownPlacement &&
        (content ? shownLayout && *shownLayout == *content : text == shownText) &&
        EqualRect(&bounds, &shownOwner) && EqualRect(&work, &shownWork))
        return;

    const auto scale = static_cast<float>(dpi) / 96.0f;
    Layout measured;
    if (!content)
        measured = makeTooltipLayout(surface, text, light, (work.right - work.left) / scale, (work.bottom - work.top) / scale);
    const auto& layout = content ? *content : measured;
    const SIZE size{static_cast<LONG>(std::ceil(layout.width * scale)), static_cast<LONG>(std::ceil(layout.height * scale))};
    const auto gap = static_cast<LONG>((dpi * (pointer ? 6 : 8) + 95) / 96);
    const auto origin = placeTooltipOrigin(edges(bounds), edges(work), {anchor.x, anchor.y}, size.cx, size.cy, gap, placement);
    if (!showing || light != lightTheme) applyFramelessChrome(window, light);
    if (!SetWindowPos(window, HWND_TOPMOST, origin.x, origin.y, size.cx, size.cy, SWP_NOACTIVATE | SWP_NOREDRAW))
        return;
    if (!surface.paint(window, layout, dpi, true)) {
        hide();
        return;
    }
    if (!showing) ShowWindow(window, SW_SHOWNOACTIVATE);
    showing = true;
    if (content) shownLayout = *content;
    else shownLayout.reset();
    shownText = text;
    shownDpi = dpi;
    lightTheme = light;
    shownPlacement = placement;
    shownOwner = bounds;
    shownWork = work;
}

void TooltipWindow::hide() {
    if (showing) ShowWindow(window, SW_HIDE);
    showing = false;
    shownText.clear();
    shownLayout.reset();
}

HoverBarPlacement placeHoverBarRect(RECT card, RECT work, LONG width, LONG height) {
    const LONG x = std::clamp(card.right - width, work.left, std::max(work.left, work.right - width));
    const bool below = card.top - height < work.top;
    const LONG y = std::clamp(below ? card.bottom : card.top - height, work.top,
                              std::max(work.top, work.bottom - height));
    return {{x, y, x + width, y + height}, below};
}

void HoverBarWindow::show(HWND parent, UINT scaleDpi, bool light, float angle, bool onTop, bool flyout) {
    RECT card{};
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    if (!GetWindowRect(parent, &card) ||
        !GetMonitorInfoW(MonitorFromWindow(parent, MONITOR_DEFAULTTONEAREST), &monitor))
        return;
    const auto size = [scaleDpi](float dip) { return std::lround(dip * scaleDpi / 96.0f); };
    const auto next = placeHoverBarRect(card, monitor.rcWork, size(hoverBarWidth), size(hoverBarHeight));
    const auto& r = next.rect;
    const bool reposition = !showing || !EqualRect(&r, &placement.rect) || topmost != onTop;
    const bool restyle = !window || layout.light != light;
    if (!reposition && !restyle && dpi == scaleDpi && spin == angle && barFlyout == flyout && next.below == placement.below)
        return;
    if (!window) {
        owner = parent;
        const DWORD style = WS_EX_NOACTIVATE | (onTop ? WS_EX_TOPMOST : 0);
        if (!createFramelessPopup(parent, L"QuotaGadget.HoverBar", proc<HoverBarWindow>, style, r, this)) return;
        topmost = onTop;
    }
    if (restyle) applyFramelessChrome(window, light);
    if (reposition) {
        UINT flags = SWP_NOACTIVATE | SWP_NOREDRAW;
        if (topmost == onTop) flags |= SWP_NOZORDER;
        if (!SetWindowPos(window, onTop ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top, r.right - r.left,
                          r.bottom - r.top, flags))
            return;
        topmost = onTop;
        tooltip.hide();
    }
    placement = next;
    dpi = scaleDpi;
    spin = angle;
    barFlyout = flyout;
    layout = makeHoverBarLayout(light, next.below, spin, hovered, pressed, barFlyout);
    if (paint(reposition) && !showing) {
        showing = true;
        ShowWindow(window, SW_SHOWNOACTIVATE);
    }
}

void HoverBarWindow::hide() {
    if (!showing) return;
    showing = false;
    tooltip.hide();
    hovered = pressed = Action::Surface;
    TRACKMOUSEEVENT cancel{sizeof(cancel), TME_CANCEL | TME_LEAVE | TME_HOVER, window, 0};
    TrackMouseEvent(&cancel);
    ShowWindow(window, SW_HIDE);
}

Hit HoverBarWindow::hit(LPARAM point) const {
    const float scale = 96.0f / dpi;
    return layout.hit(GET_X_LPARAM(point) * scale, GET_Y_LPARAM(point) * scale);
}

bool HoverBarWindow::paint(bool commit) {
    if (surface.paint(window, layout, dpi, commit)) return true;
    hide();
    return false;
}

void HoverBarWindow::setPointer(Action over, Action down) {
    if (hovered == over && pressed == down) return;
    tooltip.hide();
    hovered = over;
    pressed = down;
    layout = makeHoverBarLayout(layout.light, placement.below, spin, hovered, pressed, barFlyout);
    paint();
}

LRESULT HoverBarWindow::message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETCURSOR: {
        POINT p{};
        GetCursorPos(&p);
        ScreenToClient(window, &p);
        SetCursor(LoadCursorW(nullptr, hit(MAKELPARAM(p.x, p.y)).action == Action::Surface ? IDC_ARROW : IDC_HAND));
        return TRUE;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (showing) {
            SendMessageW(owner, pointer, TRUE, 0);
            const auto action = hit(lp).action;
            setPointer(action, action == pressed ? pressed : Action::Surface);
            if (!showing) return 0;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, HOVER_DEFAULT};
            if (!tooltip.visible()) track.dwFlags |= TME_HOVER;
            TrackMouseEvent(&track);
        }
        return 0;
    case WM_MOUSEHOVER:
        if (showing && pressed == Action::Surface) {
            POINT anchor{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(window, &anchor);
            tooltip.show(owner, anchor, dpi, layout.light, hit(lp).tip);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (showing) {
            tooltip.hide();
            setPointer(Action::Surface);
            SendMessageW(owner, pointer, FALSE, 0);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (showing) {
            const auto action = hit(lp).action;
            setPointer(action, action);
        }
        return 0;
    case WM_LBUTTONUP:
        if (showing) {
            const auto action = hit(lp).action;
            if (action != Action::Surface && action == pressed)
                PostMessageW(owner, selected, static_cast<WPARAM>(action), 0);
            setPointer(action);
        }
        return 0;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        if (showing) setPointer(hovered);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

namespace {

void setMenuCursor(int index) {
    SetCursor(LoadCursorW(nullptr, index < 0 ? IDC_ARROW : IDC_HAND));
}

LONG pixels(float dip, UINT dpi) {
    return static_cast<LONG>(std::ceil(dip * dpi / 96.0f));
}

RECT clampMenuRect(RECT work, POINT origin, SIZE size) {
    size.cx = std::min(size.cx, work.right - work.left);
    size.cy = std::min(size.cy, work.bottom - work.top);
    const LONG x = std::clamp(origin.x, work.left, work.right - size.cx);
    const LONG y = std::clamp(origin.y, work.top, work.bottom - size.cy);
    return {x, y, x + size.cx, y + size.cy};
}

} // namespace

Layout makePopupMenuLayout(Surface& surface, const MenuItems& items, bool light, UINT dpi, int active) {
    return buildPopupMenuLayout(items, light, dpi / 96.0f, active, measureText, &surface);
}

RECT placePopupMenuRect(RECT work, POINT anchor, SIZE size, LONG gap, bool tray, const RECT* compactCard) {
    LONG x = anchor.x;
    LONG y = (compactCard ? compactCard->bottom : anchor.y) + gap;
    if (!tray && !compactCard) {
        x += gap;
        if (x + size.cx > work.right) x = anchor.x - gap - size.cx;
    }
    if (tray || y + size.cy > work.bottom) y = (compactCard ? compactCard->top : anchor.y) - gap - size.cy;
    return clampMenuRect(work, {x, y}, size);
}

int stepMenuIndex(const MenuItems& items, int active, WPARAM key) {
    const auto count = static_cast<int>(items.size());
    const int direction = key == VK_UP || key == VK_END ? -1 : 1;
    if (key == VK_HOME || key == VK_END || active < 0 || active >= count)
        active = direction < 0 ? 0 : count - 1;
    for (int remaining = count; remaining > 0; --remaining) {
        active = (active + direction + count) % count;
        if (items[active].action != Action::Surface && !items[active].label.empty()) return active;
    }
    return -1;
}

void PopupMenuWindow::show(HWND parent, POINT anchor, bool tray, bool light, const MenuItems& model,
                           std::optional<RECT> card) {
    hide();
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    if (!window) {
        window = createFramelessPopup(parent, L"QuotaGadget.PopupMenu", proc<PopupMenuWindow>, WS_EX_TOPMOST,
                                      {anchor.x, anchor.y, anchor.x + 1, anchor.y + 1}, this);
        if (!window) return;
        owner = parent;
    } else {
        // Position a hidden 1px window on the anchor monitor to get its per-monitor DPI.
        SetWindowPos(window, nullptr, anchor.x, anchor.y, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);
    }
    dpi = GetDpiForWindow(window);
    compactCard = card;
    items = model;
    active = -1;
    mouseActive = false;
    layout = makePopupMenuLayout(surface, items, light, dpi);
    const auto r = placePopupMenuRect(monitor.rcWork, anchor, {pixels(layout.width, dpi), pixels(layout.height, dpi)},
                                      pixels(6, dpi), tray, compactCard ? &*compactCard : nullptr);
    applyFramelessChrome(window, light);
    SetWindowPos(window, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | SWP_NOREDRAW);
    if (!surface.paint(window, layout, dpi, true)) return;
    showing = true;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    SetForegroundWindow(window);
    if (GetForegroundWindow() == window)
        SetCapture(window);
    else
        hide();
}

void PopupMenuWindow::hide() {
    if (!showing) return;
    showing = false;
    pressed = -1;
    if (tracking) {
        TRACKMOUSEEVENT leave{sizeof(leave), TME_CANCEL | TME_LEAVE, window, 0};
        TrackMouseEvent(&leave);
        tracking = false;
    }
    if (GetCapture() == window) ReleaseCapture();
    ShowWindow(window, SW_HIDE);
}

void PopupMenuWindow::replace(const MenuItems& model) {
    if (!showing) return;
    items = model;
    active = pressed = -1;
    layout = makePopupMenuLayout(surface, items, layout.light, dpi);
    RECT rect{};
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    if (!GetWindowRect(window, &rect) ||
        !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
        hide();
        return;
    }
    const SIZE size{pixels(layout.width, dpi), pixels(layout.height, dpi)};
    const POINT origin{rect.left, rect.top};
    rect = compactCard ? placePopupMenuRect(monitor.rcWork, origin, size, pixels(6, dpi), false, &*compactCard)
                       : clampMenuRect(monitor.rcWork, origin, size);
    SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE | SWP_NOZORDER);
    if (!surface.paint(window, layout, dpi, true)) hide();
}

int PopupMenuWindow::hit(LPARAM point) const {
    const float scale = 96.0f / dpi;
    return layout.hit(GET_X_LPARAM(point) * scale, GET_Y_LPARAM(point) * scale).index;
}

void PopupMenuWindow::highlight(int index) {
    if (index == active) return;
    active = index;
    layout.items.front().rect = index < 0 ? Rect{} : layout.regions[index].rect;
    InvalidateRect(window, nullptr, FALSE);
}

void PopupMenuWindow::choose(int index) {
    if (index < 0) return;
    const auto action = items[index].action;
    if (action != Action::UseReset) hide();
    if (action == Action::UseReset || action == Action::ConfirmReset)
        SendMessageW(owner, selected, static_cast<WPARAM>(action), 0);
    else if (action != Action::CancelReset)
        PostMessageW(owner, selected, static_cast<WPARAM>(action), 0);
}

LRESULT PopupMenuWindow::message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETCURSOR:
        if (showing && LOWORD(lp) == HTCLIENT) {
            POINT p{};
            GetCursorPos(&p);
            ScreenToClient(window, &p);
            setMenuCursor(hit(MAKELPARAM(p.x, p.y)));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        if (showing) {
            if (!tracking) {
                TRACKMOUSEEVENT leave{sizeof(leave), TME_LEAVE, window, 0};
                tracking = TrackMouseEvent(&leave) != FALSE;
            }
            mouseActive = true;
            const auto index = hit(lp);
            // Windows suppresses WM_SETCURSOR while the popup holds capture.
            setMenuCursor(index);
            highlight(index);
            if (index != pressed) pressed = -1;
        }
        return 0;
    case WM_MOUSELEAVE:
        tracking = false;
        pressed = -1;
        if (showing && mouseActive) highlight(-1);
        return 0;
    case WM_LBUTTONUP:
        if (showing) {
            const int index = hit(lp);
            if (pressed == index) choose(index);
            pressed = -1;
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN: {
        if (!showing) return 0;
        pressed = msg == WM_LBUTTONDOWN ? hit(lp) : -1;
        RECT bounds{};
        GetClientRect(window, &bounds);
        if (!PtInRect(&bounds, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) hide();
        return 0;
    }
    case WM_KEYDOWN:
        if (!showing) return 0;
        switch (wp) {
        case VK_ESCAPE: hide(); break;
        case VK_RETURN:
        case VK_SPACE: choose(active); break;
        case VK_DOWN:
        case VK_UP:
        case VK_HOME:
        case VK_END:
            mouseActive = false;
            highlight(stepMenuIndex(items, active, wp));
            break;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) hide();
        break;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
    case WM_CLOSE:
        hide();
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

} // namespace qg
