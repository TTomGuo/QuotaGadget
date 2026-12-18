// platform — Describe the Explorer tray and constrain strip and flyout placement.
// UI thread. RECT, POINT and SIZE are physical pixels. Only the saved offset and margin are DIPs.

#pragma once

#ifdef _WIN32
#include <windows.h>
#include <optional>
#include <string_view>

namespace qg {

// A short-lived snapshot. trayWindow is borrowed and may disappear when Explorer restarts.
// A null handle means synthetic bounds for the floating fallback. Vertical bars use monitor bounds.
struct TaskbarBounds {
    RECT bar{};
    RECT monitor{};
    UINT dpi = 96;
    HWND trayWindow{};
    bool visible = true;

    bool vertical() const { return bar.bottom - bar.top > bar.right - bar.left; }

    RECT placementBounds() const { return vertical() ? monitor : bar; }
};

// Reserve this many DIPs at either horizontal edge before clamping the saved offset.
inline constexpr int taskbarLeftMargin = 4;

TaskbarBounds getTaskbarBounds();
// An auto-hidden sliver fails the half-width and half-height overlap test.
bool isTaskbarVisibleOnMonitor(RECT bar, RECT monitor);
// Clamp the horizontal offset before rounding. parentRelative requests tray-client pixels for an
// attached child. Otherwise the result stays in signed screen pixels.
POINT resolveTaskbarPosition(const TaskbarBounds& taskbar, LONG widthPx, LONG heightPx,
                             bool parentRelative = false, std::optional<double> offsetDip = std::nullopt);
// Center on the anchor, try below then above, and shrink and clamp to the monitor work area.
RECT placeTaskbarPopupRect(RECT work, RECT anchor, SIZE size, LONG gap);
bool isWindowCloaked(HWND hwnd);
bool isIgnoredShellClass(std::wstring_view cls);
// Only a visible, uncloaked foreground window outside the widget and shell may suppress the fallback.
bool isFullscreenCoveringMonitor(RECT monitor, HWND ownHwnd, HWND trayHwnd, HWND foreground);
bool rectCoversMonitor(RECT window, RECT monitor);
bool hasSiblingAbove(HWND childHwnd);
// Search at most 64 predecessors. Missing, identical or more distant handles yield false.
bool isWindowBelow(HWND hwnd, HWND other);

} // namespace qg
#endif
