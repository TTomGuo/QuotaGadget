#pragma once
#import <AppKit/AppKit.h>
#include "ui/AppModel.h"
#include "platform/Handles.h"
#include <memory>

struct MacJob {
    qg::WorkerResult result;
    qg::CancelSource cancel;
    explicit MacJob(qg::WorkerResult work) : result(std::move(work)) {}
};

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
NSVisualEffectView* visualEffect(NSRect frame, NSVisualEffectMaterial material);
NSPanel* panel(NSView* content, BOOL interactive);
Layout cardLayout(const AppConfig& config, const View& state);
} // namespace qg

@interface MacApp : NSObject <NSApplicationDelegate> {
@public
    std::optional<qg::AppModel> model;
    std::optional<NSPoint> anchorTopLeft, placedTopLeft;
    qg::Layout layout, toolbar, menuLayout, detail;
    std::vector<std::shared_ptr<MacJob>> jobs;
    bool closing;
    NSStatusItem *statusItem;
    GadgetView *card, *bar;
    NSPanel *cardPanel, *barPanel, *tooltip, *menuPanel;
    NSTimer *timer, *appUpdateTimer, *animation;
@private
    std::optional<qg::Layout> lastMenuBarLayout;
    id localClicks, globalClicks;
}
- (void)updateStatusItem;
- (void)dismissFlyout;
- (void)setNeedsThemeUpdate;
- (void)arrange;
- (void)animate;
- (void)setCardVisible:(BOOL)visible;
- (void)activate:(qg::Hit)hit;
- (void)startJob:(qg::WorkerResult)work;
- (void)refresh:(BOOL)manual;
- (void)add:(qg::ProviderKind)provider;
- (void)scheduleAppUpdate;
- (void)checkAppUpdate:(BOOL)manual;
@end

@interface MacApp (Overlays)
- (void)createOverlays;
- (void)monitorClicks:(BOOL)enabled;
- (void)hideHoverPanels;
- (void)pointerChanged;
- (void)pointerChangedAt:(NSPoint)mouse;
- (BOOL)fetchingRow:(const qg::AccountRow*)row;
- (void)quickMenu:(NSEvent *)event inView:(NSView *)source;
- (void)hideQuickMenu;
- (void)showResetStatus;
- (void)showResetConfirmation;
@end
