#pragma once

#include "ui/OverlayLayout.h"
#include <CoreGraphics/CoreGraphics.h>

namespace qg {

// Coordinates are logical points, with the origin at the top left.
void drawLayout(CGContextRef context, const Layout&);
float macTextWidth(const Item&);
Layout makeMacTooltipLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight);
// AppKit screen coordinates, with the origin at the bottom left.
CGPoint macTooltipOrigin(CGRect owner, CGRect visibleFrame, CGSize tooltip, bool compact);
Layout makeMacPopupMenuLayout(std::span<const MenuItem> items, bool light, int active = -1);
int renderMacPreviews(const char* directory);
void testMacRenderer();

} // namespace qg
