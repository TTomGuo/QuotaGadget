#pragma once

#ifdef _WIN32
#include <windows.h>
#include <optional>
#include <string_view>

namespace qg {

struct TaskbarBounds {
    RECT bar{};
    RECT monitor{};
    UINT dpi = 96;
    HWND trayWindow{};
    bool visible = true;

    bool vertical() const { return bar.bottom - bar.top > bar.right - bar.left; }

    RECT placementBounds() const { return vertical() ? monitor : bar; }
};

inline constexpr int taskbarLeftMargin = 4;

TaskbarBounds getTaskbarBounds();
bool isTaskbarVisibleOnMonitor(RECT bar, RECT monitor);
POINT resolveTaskbarPosition(const TaskbarBounds& taskbar, LONG widthPx, LONG heightPx,
                             bool parentRelative = false, std::optional<double> offsetDip = std::nullopt);
RECT placeTaskbarPopupRect(RECT work, RECT anchor, SIZE size, LONG gap);
bool isWindowCloaked(HWND hwnd);
bool isIgnoredShellClass(std::wstring_view cls);
bool isFullscreenCoveringMonitor(RECT monitor, HWND ownHwnd, HWND trayHwnd);
bool rectCoversMonitor(RECT window, RECT monitor);
bool hasSiblingAbove(HWND childHwnd);
bool isWindowBelow(HWND hwnd, HWND other);

} // namespace qg
#endif
