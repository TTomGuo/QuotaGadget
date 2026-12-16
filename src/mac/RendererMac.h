#pragma once

#include "ui/Layout.h"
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
// AppKit screen coordinates, with the origin at the bottom left.
CGPoint macStatusOrigin(CGRect owner, CGRect visibleFrame, CGSize size, bool compact);

} // namespace qg
