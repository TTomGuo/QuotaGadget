// platform — Resolve tray, monitor and occlusion state for the current placement.
// UI thread. Preserve signed screen pixels until a child window needs a parent-relative origin.

#include "Taskbar.h"
#ifdef _WIN32
#include <dwmapi.h>
#include <algorithm>
#include <cmath>

namespace qg {

bool isTaskbarVisibleOnMonitor(RECT bar, RECT monitor) {
    const LONG overlapW = std::min(bar.right, monitor.right) - std::max(bar.left, monitor.left);
    const LONG overlapH = std::min(bar.bottom, monitor.bottom) - std::max(bar.top, monitor.top);
    return overlapW >= std::max<LONG>(1, (bar.right - bar.left) / 2) &&
           overlapH >= std::max<LONG>(1, (bar.bottom - bar.top) / 2);
}

TaskbarBounds getTaskbarBounds() {
    UINT systemDpi = GetDpiForSystem();
    if (systemDpi == 0) systemDpi = 96;

    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    RECT bar{};
    if (tray && GetWindowRect(tray, &bar) && bar.right > bar.left && bar.bottom > bar.top) {
        HMONITOR monitor = MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info), {}, {}, 0};
        const bool hasMonitor = monitor && GetMonitorInfoW(monitor, &info) != FALSE;
        UINT dpi = GetDpiForWindow(tray);
        if (dpi == 0) dpi = systemDpi;
        const RECT monRect = hasMonitor ? info.rcMonitor : bar;
        const bool visible = IsWindowVisible(tray) != FALSE && isTaskbarVisibleOnMonitor(bar, monRect);
        return {bar, monRect, dpi, tray, visible};
    }

    // Fallback when Shell_TrayWnd is inaccessible (e.g. headless test environments).
    HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO pInfo{sizeof(pInfo), {}, {}, 0};
    const bool hasPrimary = primary && GetMonitorInfoW(primary, &pInfo) != FALSE;
    const RECT mon =
        hasPrimary ? pInfo.rcMonitor : RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    const RECT work = hasPrimary ? pInfo.rcWork : mon;

    RECT fallbackBar{};
    if (mon.bottom > work.bottom) {
        fallbackBar = {mon.left, work.bottom, mon.right, mon.bottom};
    } else {
        const LONG barHeight = static_cast<LONG>(std::lround(48.0 * systemDpi / 96.0));
        fallbackBar = {mon.left, mon.bottom - barHeight, mon.right, mon.bottom};
    }
    return {fallbackBar, mon, systemDpi, nullptr, true};
}

POINT resolveTaskbarPosition(const TaskbarBounds& taskbar, LONG widthPx, LONG heightPx, bool parentRelative,
                             std::optional<double> offsetDip) {
    const RECT bounds = taskbar.placementBounds();
    const UINT dpi = taskbar.dpi;
    const LONG margin = MulDiv(taskbarLeftMargin, dpi, 96);
    const LONG barWidth = bounds.right - bounds.left;
    const LONG barHeight = bounds.bottom - bounds.top;
    const LONG maxOffset = std::max(margin, barWidth - widthPx - margin);
    const LONG docked = taskbar.vertical() && taskbar.bar.left > bounds.left + barWidth / 2 ? maxOffset : margin;
    const double desired = offsetDip ? *offsetDip * dpi / 96.0 : docked;
    // Keep stored DIPs independent of monitor DPI. Round only the clamped pixel origin so a child
    // and a floating fallback use the same screen position on either side of the primary monitor.
    const LONG offsetX = std::lround(std::clamp<double>(desired, margin, maxOffset));
    POINT pos{bounds.left + offsetX, bounds.top + (barHeight - heightPx) / 2};
    if (parentRelative) {
        pos.x -= taskbar.bar.left;
        pos.y -= taskbar.bar.top;
    }
    return pos;
}

RECT placeTaskbarPopupRect(RECT work, RECT anchor, SIZE size, LONG gap) {
    size.cx = std::min(size.cx, work.right - work.left);
    size.cy = std::min(size.cy, work.bottom - work.top);
    const LONG x =
        std::clamp(anchor.left + (anchor.right - anchor.left - size.cx) / 2, work.left, work.right - size.cx);
    LONG y = anchor.bottom + gap;
    if (y + size.cy > work.bottom) y = anchor.top - gap - size.cy;
    y = std::clamp(y, work.top, work.bottom - size.cy);
    return {x, y, x + size.cx, y + size.cy};
}

bool isWindowCloaked(HWND hwnd) {
    int cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
}

bool isIgnoredShellClass(std::wstring_view cls) {
    constexpr std::wstring_view shell[]{L"Progman",
                                        L"WorkerW",
                                        L"Shell_TrayWnd",
                                        L"Shell_SecondaryTrayWnd",
                                        L"Windows.UI.Core.CoreWindow",
                                        L"XamlExplorerHostIslandWindow",
                                        L"TopLevelWindowForOverflowXamlIsland",
                                        L"NotifyIconOverflowWindow",
                                        L"#32768"};
    return std::ranges::find(shell, cls) != std::end(shell);
}

bool rectCoversMonitor(RECT window, RECT monitor) {
    return window.left <= monitor.left && window.top <= monitor.top && window.right >= monitor.right &&
           window.bottom >= monitor.bottom;
}

bool isFullscreenCoveringMonitor(RECT monitor, HWND ownHwnd, HWND trayHwnd) {
    if (!GetShellWindow()) return false;
    HWND fg = GetForegroundWindow();
    if (!fg || fg == ownHwnd || fg == trayHwnd) return false;
    if (!IsWindowVisible(fg) || isWindowCloaked(fg)) return false;
    RECT rect{};
    if (!GetWindowRect(fg, &rect)) return false;
    if (!rectCoversMonitor(rect, monitor)) return false;

    wchar_t buf[64]{};
    const int len = GetClassNameW(fg, buf, static_cast<int>(std::size(buf)));
    if (len > 0 && isIgnoredShellClass(std::wstring_view(buf, static_cast<size_t>(len)))) return false;
    return true;
}

bool hasSiblingAbove(HWND childHwnd) {
    return childHwnd != nullptr && GetWindow(childHwnd, GW_HWNDPREV) != nullptr;
}

bool isWindowBelow(HWND hwnd, HWND other) {
    if (!hwnd || !other || hwnd == other) return false;
    HWND cursor = GetWindow(hwnd, GW_HWNDPREV);
    for (int i = 0; i < 64 && cursor; ++i) {
        if (cursor == other) return true;
        cursor = GetWindow(cursor, GW_HWNDPREV);
    }
    return false;
}

} // namespace qg
#endif
