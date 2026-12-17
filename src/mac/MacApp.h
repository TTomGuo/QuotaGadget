// mac — Define the AppKit delegate and views that borrow its model and display lists.
// The main thread owns all panels and views. Screen points increase upward, drawing points downward.

#pragma once
#import <AppKit/AppKit.h>
#include "ui/AppModel.h"
#include "platform/Handles.h"
#include <memory>

// The delegate and both dispatch blocks share this allocation. The token borrows cancel until work returns.
struct MacJob {
    qg::WorkerResult result;
    qg::CancelSource cancel;

    explicit MacJob(qg::WorkerResult work) : result(std::move(work)) {}
};

@class MacApp;

// A flipped view borrows a stable Layout member of MacApp. Replacing its contents preserves the pointer.
@interface DrawingView : NSView {
@public
    qg::Layout* drawing;
}
@end

// The panel retains its view hierarchy. Keep the delegate link weak to avoid a cycle.
@interface TrackedView : DrawingView {
@public
    __weak MacApp* app;
}
@end

// Use popup region indices as row IDs. Only a matching press and release can commit a selection.
@interface QuickMenuView : TrackedView
@end

// Hold the original screen origin and target through a drag. Escape restores uncommitted state.
@interface GadgetView : TrackedView {
@public
    bool trackingPress, moved;
    NSPoint originAtPress;
    qg::Hit pressed;
}
@end

namespace qg {
// Copy the supplied wide string into an ARC-managed NSString. No borrowed storage escapes.
NSString* stringValue(std::wstring_view text);
// Native glass samples the desktop behind the window and remains active while the panel is unfocused.
NSVisualEffectView* visualEffect(NSRect frame, NSVisualEffectMaterial material);
// Panels retain their content under ARC. Only interactive panels take input or become key.
NSPanel* panel(NSView* content, BOOL interactive);
// Split opacity between native material and the display-list tint. Settings always uses native glass.
Layout cardLayout(const AppConfig& config, const View& state);
} // namespace qg

// The application delegate owns the model and panels until all pending completions return to the main queue.
@interface MacApp : NSObject <NSApplicationDelegate> {
@public
    std::optional<qg::AppModel> model;
    // Preferred and clamped top-left positions in unflipped AppKit screen points.
    std::optional<NSPoint> anchorTopLeft, placedTopLeft;
    qg::Layout layout, menuLayout, statusLayout;
    std::vector<std::shared_ptr<MacJob>> jobs;
    bool closing;
    NSStatusItem* statusItem;
    GadgetView* card;
    NSPanel *cardPanel, *statusPanel, *menuPanel;
    NSTimer *timer, *appUpdateTimer, *animation;
@private
    std::optional<qg::Layout> lastMenuBarLayout;
    qg::MenuItems menuItems;
    id localClicks, globalClicks;
}
// Use a full-color strip only when docked with rows. The fallback symbol is a system template.
- (void)updateStatusItem;
// Defer outside dismissal during sign-in or an active pointer gesture.
- (void)dismissFlyout;
- (void)setNeedsThemeUpdate;
// Reconcile layout and hover without dismissing feedback. Timers and jobs may call this with a still pointer.
- (void)arrange;
- (void)animate;
// In menu-bar mode visibility toggles only the flyout. Keep the status item available.
- (void)setCardVisible:(BOOL)visible;
- (void)activate:(qg::Hit)hit;
// Move the task into shared storage. Utility work may post a completion but cannot mutate the model.
- (void)startJob:(qg::WorkerResult)work;
- (void)refresh:(BOOL)manual;
- (void)add:(qg::ProviderKind)provider;
- (void)scheduleAppUpdate;
- (void)checkAppUpdate:(BOOL)manual;
@end

// Transient panels are children of the presenting card where applicable. Both monitors belong to the delegate.
@interface MacApp (Overlays)
// Keep live overlays on the card palette without restarting tracking or replacing the current menu stage.
- (void)refreshOverlayTheme;
// Pair local and global monitors while either the menu or the docked panel needs outside dismissal.
- (void)monitorClicks:(BOOL)enabled;
// Dismiss only for real pointer activity or an explicit dismissal event.
- (void)hideStatus;
// Both methods accept unflipped screen points. Only pointerChangedAt represents user input.
- (void)updatePointerAt:(NSPoint)mouse;
- (void)pointerChangedAt:(NSPoint)mouse;
// A null selection cannot be busy. Inspect only immutable request identity on active jobs.
- (BOOL)fetchingRow:(const qg::AccountRow*)row;
// Borrow the source view for hit testing. Only card hits can select a reset account.
- (void)quickMenu:(NSEvent*)event inView:(NSView*)source;
- (void)hideQuickMenu;
// Copy the message into statusLayout before returning. A hidden card cannot present a banner.
- (void)showStatus:(std::wstring_view)message;
// Revalidate the selected identity and refresh state before replacing rows in the visible menu.
- (void)showResetConfirmation;
@end
