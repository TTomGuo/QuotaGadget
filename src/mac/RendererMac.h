// mac — Expose Core Graphics drawing and menu-bar image construction.
// Main thread. Drawing uses top-left points. Screen placement crosses into bottom-left AppKit coordinates.

#pragma once

#include "ui/Layout.h"
#include <CoreGraphics/CoreGraphics.h>

#ifdef __OBJC__
@class NSImage;
#endif

namespace qg {
#ifdef __OBJC__
// Return an ARC-managed, full-color 2x raster at the strip point size, or nil on bitmap allocation failure.
NSImage* renderMenuBarImage(const Layout& strip);
#endif

// Borrow a flipped, scaled context for this call. Restore its graphics state before returning.
void drawLayout(CGContextRef context, const Layout&);
// Typographic advance of one unwrapped Core Text line in points.
float macTextWidth(const Item&);
// Return the bottom-left screen origin after placement within the visible AppKit frame.
CGPoint macStatusOrigin(CGRect owner, CGRect visibleFrame, CGSize size, bool compact);

} // namespace qg
