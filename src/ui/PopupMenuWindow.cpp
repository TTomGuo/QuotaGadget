#include "PopupMenuWindow.h"
#include "OverlayLayout.h"
#include <windowsx.h>
#include <cmath>

namespace qg {
namespace {

constexpr wchar_t popupClass[] = L"QuotaGadget.PopupMenu";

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
    return buildPopupMenuLayout(items, light, dpi / 96.0f, active, [](const Item& item, float width, void* ctx) {
        const auto metrics = static_cast<Surface*>(ctx)->measureText(item, width);
        return TextExtent{metrics.widthIncludingTrailingWhitespace, metrics.height};
    }, &surface);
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

PopupMenuWindow::~PopupMenuWindow() {
    if (window) DestroyWindow(window);
}

void PopupMenuWindow::show(HWND parent, POINT anchor, bool tray, bool light, const MenuItems& model,
                           std::optional<RECT> card) {
    hide();
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    if (!window) {
        window = createFramelessPopup(parent, popupClass, proc, WS_EX_TOPMOST,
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
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        const bool ok = !showing || surface.paint(window, layout, dpi);
        EndPaint(window, &paint);
        if (!ok) hide();
        return 0;
    }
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

LRESULT CALLBACK PopupMenuWindow::proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<PopupMenuWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<PopupMenuWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else if (self && msg == WM_NCDESTROY) {
        self->window = nullptr;
        return DefWindowProcW(window, msg, wp, lp);
    }
    return self ? self->message(msg, wp, lp) : DefWindowProcW(window, msg, wp, lp);
}

} // namespace qg
