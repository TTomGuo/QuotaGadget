#pragma once

#include "ui/OverlayLayout.h"
#include <CoreGraphics/CoreGraphics.h>

#ifdef __OBJC__
@class NSImage;
#endif

namespace qg {
#ifdef __OBJC__
NSImage* renderMenuBarImage(const Layout& strip);
#endif

// Coordinates are logical points, with the origin at the top left.
void drawLayout(CGContextRef context, const Layout&);
float macTextWidth(const Item&);
Layout makeMacTooltipLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight);
// AppKit screen coordinates, with the origin at the bottom left.
CGPoint macTooltipOrigin(CGRect owner, CGRect visibleFrame, CGSize tooltip, bool compact);
Layout makeMacPopupMenuLayout(std::span<const MenuItem> items, bool light, int active = -1);

} // namespace qg
