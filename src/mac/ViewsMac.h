#pragma once
#import <AppKit/AppKit.h>
#include "ui/Layout.h"

@class MacApp;

@interface DrawingView : NSView {
@public
    qg::Layout* drawing;
}
@end

@interface TrackedView : DrawingView {
@public
    __weak MacApp* app;
}
@end

@interface QuickMenuView : TrackedView
@end

@interface GadgetView : TrackedView {
@public
    BOOL isBar;
    bool trackingPress, moved;
    NSPoint originAtPress;
    qg::Hit pressed;
}
@end

namespace qg {
NSString* stringValue(std::wstring_view s);
NSPanel* panel(NSView* content, BOOL interactive);
Layout cardLayout(const AppConfig& config, const View& state);
} // namespace qg
