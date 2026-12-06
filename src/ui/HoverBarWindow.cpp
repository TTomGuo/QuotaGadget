#include "HoverBarWindow.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace qg {
namespace {
constexpr wchar_t hoverBarClass[] = L"QuotaGadget.HoverBar";
}

HoverBarPlacement placeHoverBarRect(RECT card, RECT work, LONG width, LONG height) {
    const LONG x = std::clamp(card.right - width, work.left, std::max(work.left, work.right - width));
    const bool below = card.top - height < work.top;
    const LONG y = std::clamp(below ? card.bottom : card.top - height, work.top,
                              std::max(work.top, work.bottom - height));
    return {{x, y, x + width, y + height}, below};
}

HoverBarWindow::~HoverBarWindow() {
    if (window) DestroyWindow(window);
}

void HoverBarWindow::show(HWND parent, UINT scaleDpi, bool light, float angle, bool onTop) {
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
    if (!reposition && !restyle && dpi == scaleDpi && spin == angle && next.below == placement.below)
        return;
    if (!window) {
        owner = parent;
        const DWORD style = WS_EX_NOACTIVATE | (onTop ? WS_EX_TOPMOST : 0);
        if (!createFramelessPopup(parent, hoverBarClass, proc, style, r, this)) return;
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
    layout = makeHoverBarLayout(light, next.below, false, spin, hovered, pressed);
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
    layout = makeHoverBarLayout(layout.light, placement.below, false, spin, hovered, pressed);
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
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        return 0;
    }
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

LRESULT CALLBACK HoverBarWindow::proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    auto* self = reinterpret_cast<HoverBarWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<HoverBarWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else if (self && msg == WM_NCDESTROY) {
        self->window = nullptr;
        return DefWindowProcW(window, msg, wp, lp);
    }
    if (!self) return DefWindowProcW(window, msg, wp, lp);
    try {
        return self->message(msg, wp, lp);
    } catch (...) {
        self->hide();
        return 0;
    }
}

} // namespace qg
