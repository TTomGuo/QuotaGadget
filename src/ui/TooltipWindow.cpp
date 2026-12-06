#include "TooltipWindow.h"
#include <cmath>

namespace qg {
namespace {
constexpr wchar_t tooltipClass[] = L"QuotaGadget.Tooltip";
ScreenEdges<LONG> edges(RECT rect) {
    return {rect.left, rect.top, rect.right, rect.bottom};
}
} // namespace

Layout makeTooltipLayout(Surface& surface, std::wstring_view text, bool light, float maxWidth, float maxHeight) {
    return buildTooltipLayout(text, light, maxWidth, maxHeight, [](const Item& item, float width, void* ctx) {
        const auto metrics = static_cast<Surface*>(ctx)->measureText(item, width);
        return TextExtent{metrics.widthIncludingTrailingWhitespace, metrics.height};
    }, &surface);
}

TooltipWindow::~TooltipWindow() {
    if (window && IsWindow(window)) DestroyWindow(window);
}

LRESULT CALLBACK TooltipWindow::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void TooltipWindow::show(HWND owner, POINT anchor, UINT dpi, bool light, std::wstring_view text,
                         TooltipPlacement placement) {
    if (text.empty()) {
        hide();
        return;
    }
    if (!window) {
        window = createFramelessPopup(owner, tooltipClass, windowProc,
                                      WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, {0, 0, 1, 1});
        if (!window) return;
    }

    MONITORINFO monitor;
    monitor.cbSize = sizeof(monitor);
    const bool pointer = placement == TooltipPlacement::Pointer;
    const auto display = pointer ? MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST)
                                 : MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    RECT bounds;
    if (!GetWindowRect(owner, &bounds) || !GetMonitorInfoW(display, &monitor)) return;
    const auto& work = monitor.rcWork;
    if (showing && light == lightTheme && dpi == shownDpi && text == shownText && placement == shownPlacement &&
        EqualRect(&bounds, &shownOwner) && EqualRect(&work, &shownWork))
        return;

    const auto scale = static_cast<float>(dpi) / 96.0f;
    const auto layout = makeTooltipLayout(surface, text, light, (work.right - work.left) / scale,
                                          (work.bottom - work.top) / scale);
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
}

} // namespace qg
