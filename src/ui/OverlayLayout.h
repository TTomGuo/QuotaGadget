#pragma once
#include "Layout.h"
#include <algorithm>
#include <optional>
#include <span>

namespace qg {

enum class TooltipPlacement { SideWing, HorizontalBar, Pointer };

// Screen coordinates increase downwards. Keep native integer pixels or fractional points.
template<class T> struct ScreenEdges { T left, top, right, bottom; };
template<class T> struct ScreenPoint { T x, y; };

template<class T>
ScreenPoint<T> placeTooltipOrigin(ScreenEdges<T> owner, ScreenEdges<T> work, ScreenPoint<T> anchor,
                                  T width, T height, T gap, TooltipPlacement placement) {
    auto x = (owner.left + owner.right - width) / 2;
    const auto maxX = work.right - width, maxY = work.bottom - height;
    const auto below = owner.bottom + gap;
    auto y = below <= maxY ? below : owner.top - gap - height;
    if (placement != TooltipPlacement::HorizontalBar) {
        const bool pointer = placement == TooltipPlacement::Pointer;
        const bool inwardLeft = !pointer && owner.left - work.left > work.right - owner.right;
        x = pointer ? anchor.x : inwardLeft ? owner.right - width : owner.left;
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

inline std::optional<Rect> detailRegionRect(const Layout& layout, int index) {
    for (const auto& region : layout.regions) {
        if (region.hit.action != Action::Detail || region.hit.index != index) continue;
        auto rect = region.rect;
        if (region.clipped) {
            const float left = std::max(rect.x, layout.viewport.x);
            const float right = std::min(rect.x + rect.w, layout.viewport.x + layout.viewport.w);
            if (right <= left) return std::nullopt;
            rect.x = left;
            rect.w = right - left;
        }
        return rect;
    }
    return std::nullopt;
}

struct TextExtent { float width, height; };
using TextMeasureFn = TextExtent (*)(const Item&, float width, void* context);
Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active,
                            TextMeasureFn measure, void* context);
Layout buildTooltipLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight,
                          TextMeasureFn measure, void* context);


inline constexpr float hoverBarWidth = 76, hoverBarHeight = 26;

Layout makeHoverBarLayout(bool light, bool below, bool compact, float spin, Action hovered = Action::Surface,
                          Action pressedAction = Action::Surface, bool barFlyout = false);

} // namespace qg
