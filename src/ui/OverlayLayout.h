#pragma once
#include "Layout.h"
#include <algorithm>
#include <span>

namespace qg {

enum class TooltipPlacement { SideWing, HorizontalBar, Pointer };

// Screen coordinates increase downwards. Keep native integer pixels or fractional points.
template<class T> struct ScreenEdges { T left, top, right, bottom; };
template<class T> struct ScreenPoint { T x, y; };

template<class T>
ScreenPoint<T> placeTooltipOrigin(ScreenEdges<T> owner, ScreenEdges<T> work, ScreenPoint<T> anchor,
                                  T width, T height, T gap, TooltipPlacement placement) {
    const bool pointer = placement == TooltipPlacement::Pointer;
    const bool inwardLeft = !pointer && owner.left - work.left > work.right - owner.right;
    auto x = pointer ? anchor.x : inwardLeft ? owner.right - width : owner.left;
    const auto maxX = work.right - width, maxY = work.bottom - height;
    const auto below = owner.bottom + gap;
    auto y = below <= maxY ? below : owner.top - gap - height;
    if (placement != TooltipPlacement::HorizontalBar) {
        const auto left = owner.left - gap - width, right = owner.right + gap;
        const bool useLeft = left >= work.left && (inwardLeft || right > maxX);
        if (useLeft || right <= maxX) {
            x = useLeft ? left : right;
            y = pointer ? anchor.y : owner.top;
        }
    }
    return {std::clamp(x, work.left, std::max(work.left, maxX)),
            std::clamp(y, work.top, std::max(work.top, maxY))};
}

struct TextExtent { float width, height; };
using TextMeasureFn = TextExtent (*)(const Item&, float width, void* context);
Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active,
                            TextMeasureFn measure, void* context);
Layout buildTooltipLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight,
                          TextMeasureFn measure, void* context);

#ifdef _WIN32
inline constexpr float hoverBarWidth = 98, hoverBarHeight = 26;
#else
inline constexpr float hoverBarWidth = 76, hoverBarHeight = 26;
#endif
Layout makeHoverBarLayout(bool light, bool below, bool compact, float spin, Action hovered = Action::Surface,
                          Action pressedAction = Action::Surface);

} // namespace qg
