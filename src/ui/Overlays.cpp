// ui — Place transient Windows surfaces and dispatch their pointer and keyboard input.
// UI thread. Preserve signed screen pixels until a menu hit test needs local DIPs.

#include "Overlays.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace qg {

bool trackMouse(HWND window, DWORD flags) {
    TRACKMOUSEEVENT track{sizeof(track), flags, window, HOVER_DEFAULT};
    return TrackMouseEvent(&track) != FALSE;
}

namespace {
LONG pixels(float dip, UINT dpi) {
    // Allocate outward so a fractional scaled extent never cuts through the last glyph or separator.
    return static_cast<LONG>(std::ceil(dip * dpi / 96.0f));
}

bool workArea(HMONITOR display, RECT& work) {
    MONITORINFO info{sizeof(info), {}, {}, 0};
    if (!GetMonitorInfoW(display, &info)) return false;
    work = info.rcWork;
    return true;
}

bool windowArea(HWND window, RECT& bounds, RECT& work) {
    return GetWindowRect(window, &bounds) && workArea(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), work);
}

void position(HWND window, HWND insertAfter, RECT rect, UINT flags) {
    SetWindowPos(window, insertAfter, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE | flags);
}

ScreenEdges<LONG> edges(RECT rect) {
    return {rect.left, rect.top, rect.right, rect.bottom};
}
} // namespace

PopupHost::~PopupHost() {
    if (!window) return;
    // DestroyWindow sends synchronous messages. Clear the borrowed pointer first because the derived
    // handler has already been destroyed by the time the base destructor runs.
    SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    DestroyWindow(window);
}

template <class Popup>
LRESULT CALLBACK PopupHost::proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    auto* popup = reinterpret_cast<Popup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        // WM_NCCREATE binds the complete object without taking ownership. The OS may destroy the HWND first.
        popup = static_cast<Popup*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        popup->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(popup));
    }
    if (!popup || msg == WM_NCDESTROY) {
        if (popup) {
            popup->surface.detachWindow();
            popup->window = nullptr;
            popup->showing = false;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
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
        return popup->message(msg, wParam, lParam);
    } catch (...) {
        popup->hide();
        return 0;
    }
}

LRESULT StatusWindow::message(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, msg, wParam, lParam);
}

void StatusWindow::show(HWND owner, HWND target, UINT targetDpi, bool light, bool compact,
                        std::wstring_view text) {
    RECT bounds, work;
    if (!windowArea(target, bounds, work)) return;
    if (!window) {
        window = createFramelessPopup(owner, L"QuotaGadget.Status", proc<StatusWindow>,
                                      WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, {0, 0, 1, 1}, this);
        if (!window) return;
    }
    dpi = targetDpi;
    const auto scale = static_cast<float>(dpi) / 96.0f;
    layout = buildStatusLayout(text, light, (work.right - work.left) / scale, (work.bottom - work.top) / scale);
    if (layout.items.empty()) {
        hide();
        return;
    }
    const SIZE size{pixels(layout.width, dpi), pixels(layout.height, dpi)};
    const auto origin = placeStatusOrigin(edges(bounds), edges(work), size.cx, size.cy, pixels(8, dpi), compact);
    applyFramelessChrome(window, light);
    if (!SetWindowPos(window, HWND_TOPMOST, origin.x, origin.y, size.cx, size.cy, SWP_NOACTIVATE | SWP_NOREDRAW) ||
        !surface.paint(window, layout, dpi, true)) {
        hide();
        return;
    }
    ShowWindow(window, SW_SHOWNOACTIVATE);
    showing = true;
}

void StatusWindow::refreshTheme(bool light) {
    if (!showing || layout.light == light) return;
    // Banner text uses only semantic inks, so its measured geometry and message stay intact.
    layout.light = light;
    applyFramelessChrome(window, light);
    if (!repaint()) hide();
}

void StatusWindow::hide() {
    if (showing) ShowWindow(window, SW_HIDE);
    showing = false;
}

namespace {

RECT clampMenuRect(RECT work, POINT origin, SIZE size) {
    size.cx = std::min(size.cx, work.right - work.left);
    size.cy = std::min(size.cy, work.bottom - work.top);
    const LONG x = std::clamp(origin.x, work.left, work.right - size.cx);
    const LONG y = std::clamp(origin.y, work.top, work.bottom - size.cy);
    return {x, y, x + size.cx, y + size.cy};
}

} // namespace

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
    if (key == VK_HOME || key == VK_END || active < 0 || active >= count) active = direction < 0 ? 0 : count - 1;
    for (int remaining = count; remaining > 0; --remaining) {
        active = (active + direction + count) % count;
        if (items[active].action != Action::Surface && !items[active].label.empty()) return active;
    }
    return -1;
}

void PopupMenuWindow::show(HWND parent, POINT anchor, bool tray, bool light, const MenuItems& model,
                           std::optional<RECT> card) {
    hide();
    RECT work;
    if (!workArea(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), work)) return;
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
    layout = buildPopupMenuLayout(items, light, dpi / 96.f);
    const auto rect = placePopupMenuRect(work, anchor, {pixels(layout.width, dpi), pixels(layout.height, dpi)},
                                         pixels(6, dpi), tray, compactCard ? &*compactCard : nullptr);
    applyFramelessChrome(window, light);
    position(window, HWND_TOPMOST, rect, SWP_NOREDRAW);
    if (!surface.paint(window, layout, dpi, true)) return;
    showing = true;
    ShowWindow(window, SW_SHOW);
    if (!showing) return;
    SetForegroundWindow(window);
    if (!showing) return;
    SetCapture(window);
    const auto session = SendMessageW(owner, visibilityChanged, 0, 0);
    if (showing && GetForegroundWindow() != window) {
        // Background capture cannot guarantee delivery outside the menu. Never strand a topmost popup.
        if (!session) {
            hide();
            return;
        }
        // Ask for Escape alone until activation. The session distinguishes a stale WM_HOTKEY after reopening.
        const auto id = 1u + static_cast<UINT>(session & 0x3fff);
        if (RegisterHotKey(window, id, MOD_NOREPEAT, VK_ESCAPE)) escapeHotkey = id;
    }
}

void PopupMenuWindow::refreshTheme(bool light) {
    if (!showing || layout.light == light) return;
    // The selection fill and packed action colors depend on the palette. Keep the current confirmation stage.
    layout = buildPopupMenuLayout(items, light, dpi / 96.f, active);
    applyFramelessChrome(window, light);
    if (!repaint()) hide();
}

void PopupMenuWindow::releaseEscape() {
    if (escapeHotkey) UnregisterHotKey(window, escapeHotkey);
    escapeHotkey = 0;
}

void PopupMenuWindow::endSession() {
    if (!showing) return;
    showing = false;
    pressed = -1;
    releaseEscape();
    SendMessageW(owner, visibilityChanged, 0, 0);
    if (tracking) {
        trackMouse(window, TME_CANCEL | TME_LEAVE);
        tracking = false;
    }
    if (GetCapture() == window) ReleaseCapture();
}

void PopupMenuWindow::hide() {
    if (!showing) return;
    endSession();
    ShowWindow(window, SW_HIDE);
}

void PopupMenuWindow::replace(const MenuItems& model) {
    if (!showing) return;
    items = model;
    active = pressed = -1;
    layout = buildPopupMenuLayout(items, layout.light, dpi / 96.f);
    RECT rect, work;
    if (!windowArea(window, rect, work)) {
        hide();
        return;
    }
    const SIZE size{pixels(layout.width, dpi), pixels(layout.height, dpi)};
    const POINT origin{rect.left, rect.top};
    rect = compactCard ? placePopupMenuRect(work, origin, size, pixels(6, dpi), false, &*compactCard)
                       : clampMenuRect(work, origin, size);
    position(window, nullptr, rect, SWP_NOZORDER);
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
    // Both reset stages revalidate synchronously. UseReset can replace this menu while capture stays put.
    if (action == Action::UseReset || action == Action::ConfirmReset)
        SendMessageW(owner, selected, static_cast<WPARAM>(action), 0);
    else if (action != Action::CancelReset)
        PostMessageW(owner, selected, static_cast<WPARAM>(action), 0);
}

LRESULT PopupMenuWindow::message(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_SETCURSOR:
        if (showing && LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        if (showing) {
            if (!tracking) tracking = trackMouse(window, TME_LEAVE);
            mouseActive = true;
            const auto index = hit(lParam);
            // Windows suppresses WM_SETCURSOR while the popup holds capture.
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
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
            const int index = hit(lParam);
            if (pressed == index) choose(index);
            pressed = -1;
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN: {
        if (!showing) return 0;
        pressed = msg == WM_LBUTTONDOWN ? hit(lParam) : -1;
        RECT bounds{};
        GetClientRect(window, &bounds);
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (!PtInRect(&bounds, point)) {
            // Capture routes even a click outside both windows to the menu.
            ClientToScreen(window, &point);
            hide();
            SendMessageW(owner, outside, msg, MAKELPARAM(point.x, point.y));
        }
        return 0;
    }
    case WM_HOTKEY:
        if (!escapeHotkey || wParam != escapeHotkey) return 0;
        wParam = VK_ESCAPE;
        [[fallthrough]];
    case WM_KEYDOWN:
        if (!showing) return 0;
        switch (wParam) {
        case VK_ESCAPE:
            hide();
            // A denied foreground request can leave this hidden menu active on its own thread.
            if (GetActiveWindow() == window && IsWindowVisible(owner)) SetFocus(owner);
            break;
        case VK_RETURN:
        case VK_SPACE:
            choose(active);
            break;
        case VK_DOWN:
        case VK_UP:
        case VK_HOME:
        case VK_END:
            mouseActive = false;
            highlight(stepMenuIndex(items, active, wParam));
            break;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE && GetForegroundWindow() == window) releaseEscape();
        if (showing && LOWORD(wParam) == WA_INACTIVE && lParam) {
            hide();
            if (reinterpret_cast<HWND>(lParam) != owner) SendMessageW(owner, outside, 0, lParam);
        }
        break;
    case WM_SHOWWINDOW:
        if (!wParam) endSession();
        break;
    case WM_WINDOWPOSCHANGED:
        // SWP_HIDEWINDOW can bypass WM_SHOWWINDOW without changing capture or activation.
        if (lParam && (reinterpret_cast<const WINDOWPOS*>(lParam)->flags & SWP_HIDEWINDOW)) endSession();
        break;
    case WM_DESTROY:
        endSession();
        break;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
    case WM_CLOSE:
        hide();
        return 0;
    }
    return DefWindowProcW(window, msg, wParam, lParam);
}

} // namespace qg
