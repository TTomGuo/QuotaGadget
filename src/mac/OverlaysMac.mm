// mac — Manage transient feedback, quick menus and outside-click monitors.
// Main thread only. Convert screen points to the source view before consulting its layout.

#import "MacApp.h"
#include "RendererMac.h"
#include "platform/FileSystem.h"
#import <QuartzCore/CALayer.h>
#include <algorithm>

using namespace qg;

namespace {
void hideChild(NSPanel* child) {
    [child.parentWindow removeChildWindow:child];
    [child orderOut:nil];
}

void showChild(NSPanel* panel, NSWindow* owner, NSRect frame) {
    [panel setFrame:frame display:YES];
    if (!panel.parentWindow) [owner addChildWindow:panel ordered:NSWindowAbove];
    [panel orderFront:nil];
    panel.contentView.needsDisplay = YES;
}

NSPoint menuOrigin(NSPoint anchor, NSRect work, const Layout& menu, NSWindow* compactCard) {
    CGFloat y = anchor.y - menu.height;
    if (compactCard) {
        y = NSMinY(compactCard.frame) - 6 - menu.height;
        if (y < NSMinY(work)) y = NSMaxY(compactCard.frame) + 6;
    }
    return NSMakePoint(std::clamp(anchor.x, NSMinX(work), std::max(NSMinX(work), NSMaxX(work) - menu.width)),
                       std::clamp(y, NSMinY(work), std::max(NSMinY(work), NSMaxY(work) - menu.height)));
}
} // namespace

@implementation MacApp (Overlays)

- (void)refreshOverlayTheme {
    const bool light = model->view.light;
    if (statusPanel.visible) {
        if (statusPanel.appearance != cardPanel.appearance) statusPanel.appearance = cardPanel.appearance;
        if (statusLayout.light != light) {
            statusLayout.light = light;
            statusPanel.contentView.needsDisplay = YES;
        }
    }
    if (!menuPanel.visible) return;
    if (menuPanel.appearance != cardPanel.appearance) menuPanel.appearance = cardPanel.appearance;
    if (menuLayout.light == light) return;
    const auto selection = menuLayout.items.front().rect;
    menuLayout = buildPopupMenuLayout(menuItems, light, 2.f);
    menuLayout.glass = false;
    menuLayout.items.front().rect = selection;
    menuPanel.contentView.subviews.lastObject.needsDisplay = YES;
}

- (void)hideStatus {
    if (statusPanel.visible) hideChild(statusPanel);
}

- (void)pointerChangedAt:(NSPoint)mouse {
    // Only actual pointer events take this path. arrange calls updatePointerAt directly to preserve a banner.
    [self hideStatus];
    [self updatePointerAt:mouse];
}

- (void)updatePointerAt:(NSPoint)mouse {
    if (menuPanel.visible || !cardPanel.visible || card->moved || closing) {
        card.toolTip = nil;
        return;
    }
    auto& state = model->view;
    const auto& config = model->config;
    NSPoint inCard = [card convertPoint:[card.window convertPointFromScreen:mouse] fromView:nil];
    const bool inside = NSPointInRect(inCard, card.bounds);
    const auto hit = inside ? layout.hit(inCard.x, inCard.y) : Hit{};
    // Native control hints are independent of the click-triggered status panel.
    const auto tip = state.tooltip(hit);
    card.toolTip = tip.empty() ? nil : stringValue(tip);
    if (state.setPointer(hit, card->pressed)) {
        layout = cardLayout(config, state);
        card.needsDisplay = YES;
    }
    if (state.reorder.dragging())
        [NSCursor.closedHandCursor set];
    else if (inside || card->trackingPress) {
        [(hit.action == Action::ReorderAccount ? NSCursor.openHandCursor
          : hit.action == Action::Freshness    ? NSCursor.pointingHandCursor
                                               : NSCursor.arrowCursor) set];
    }
}

- (BOOL)fetchingRow:(const AccountRow*)row {
    return row && jobs.fetching(row->account);
}

- (void)showStatus:(std::wstring_view)message {
    if (message.empty() || !cardPanel.visible) return;
    const NSRect work = cardPanel.screen.visibleFrame;
    if (!statusPanel) {
        DrawingView* content = [DrawingView new];
        content->drawing = &statusLayout;
        statusPanel = panel(content, NO);
    }
    statusLayout = buildStatusLayout(message, model->view.light, NSWidth(work), NSHeight(work));
    if (statusLayout.items.empty()) {
        [self hideStatus];
        return;
    }
    statusPanel.appearance = cardPanel.appearance;
    const auto size = CGSizeMake(statusLayout.width, statusLayout.height);
    const auto origin = macStatusOrigin(cardPanel.frame, work, size, model->config.isCompact());
    showChild(statusPanel, cardPanel, {origin, size});
}

- (void)showResetConfirmation {
    model->view.now = nowEpochSeconds();
    const auto* row = model->selectedResetRow();
    const auto* target = model->confirmResetRow([self fetchingRow:row]);
    if (!target) {
        [self hideQuickMenu];
        [self showStatus:model->view.status];
        return;
    }
    menuItems = buildResetConfirmation(*target, model->view.now);
    menuLayout = buildPopupMenuLayout(menuItems, model->view.light, 2.f);
    menuLayout.glass = false;
    const NSRect old = menuPanel.frame, work = menuPanel.screen.visibleFrame;
    const auto origin = menuOrigin(NSMakePoint(NSMinX(old), NSMaxY(old)), work, menuLayout,
                                   model->config.isCompact() ? menuPanel.parentWindow : nil);
    [menuPanel setFrame:{origin, {menuLayout.width, menuLayout.height}} display:NO];
    auto content = menuPanel.contentView.subviews.lastObject;
    content.frame = menuPanel.contentView.bounds;
    content.needsDisplay = YES;
}

- (void)quickMenu:(NSEvent*)event inView:(NSView*)source {
    [self hideQuickMenu];
    const BOOL fromStatusItem = source == statusItem.button;
    NSScreen* screen = source.window.screen ?: NSScreen.mainScreen;
    const NSRect work = screen.visibleFrame;
    const NSRect button = [source.window convertRectToScreen:[source convertRect:source.bounds toView:nil]];
    const NSPoint anchor = fromStatusItem ? NSMakePoint(NSMinX(button), NSMinY(button))
                                          : [source.window convertPointToScreen:event.locationInWindow];
    [self hideStatus];
    const NSPoint point = [source convertPoint:event.locationInWindow fromView:nil];
    model->view.now = nowEpochSeconds();
    const auto* row = model->selectResetRow(source == card ? layout.hit(point.x, point.y) : Hit{});
    const bool busy = model->view.resetting || [self fetchingRow:row];
    menuItems = fromStatusItem ? buildTrayContextMenu(cardPanel.visible, model->config.style)
                               : buildWidgetContextMenu(model->config.style, row, busy, model->view.now);
    menuLayout = buildPopupMenuLayout(menuItems, model->view.light, 2.f);
    menuLayout.glass = false;
    auto view = [[QuickMenuView alloc] initWithFrame:NSMakeRect(0, 0, menuLayout.width, menuLayout.height)];
    view->app = self;
    view->drawing = &menuLayout;
    auto effect = visualEffect(view.bounds, NSVisualEffectMaterialMenu);
    effect.wantsLayer = YES;
    effect.layer.cornerRadius = menuLayout.cornerRadius;
    effect.layer.masksToBounds = YES;
    [effect addSubview:view];
    menuPanel = panel(effect, YES);
    menuPanel.appearance = cardPanel.appearance;
    menuPanel.level = NSPopUpMenuWindowLevel;
    menuPanel.acceptsMouseMovedEvents = YES;
    [menuPanel setFrameOrigin:menuOrigin(anchor, work, menuLayout,
                                         !fromStatusItem && model->config.isCompact() ? cardPanel : nil)];
    if (!fromStatusItem) [cardPanel addChildWindow:menuPanel ordered:NSWindowAbove];
    [menuPanel makeKeyAndOrderFront:nil];
    [menuPanel makeFirstResponder:view];
    [self monitorClicks:YES];
}

- (void)monitorClicks:(BOOL)enabled {
    if (!enabled) {
        if (localClicks) [NSEvent removeMonitor:localClicks];
        if (globalClicks) [NSEvent removeMonitor:globalClicks];
        localClicks = globalClicks = nil;
        return;
    }
    if (localClicks) return;
    const auto clicks = NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown;
    // The local monitor sees the app's own windows. The global monitor covers clicks in other processes.
    auto handleLocalClick = ^NSEvent*(NSEvent* event) {
        if (event.window && event.window == self->menuPanel) return event;
        [self hideQuickMenu];
        if (event.window != self->cardPanel && event.window != self->statusItem.button.window)
            [self dismissFlyout];
        return event;
    };
    localClicks = [NSEvent addLocalMonitorForEventsMatchingMask:clicks handler:handleLocalClick];
    auto handleGlobalClick = ^(NSEvent*) {
        [self hideQuickMenu];
        [self dismissFlyout];
    };
    globalClicks = [NSEvent addGlobalMonitorForEventsMatchingMask:clicks handler:handleGlobalClick];
}

- (void)hideQuickMenu {
    if (!model->config.isDocked() || !cardPanel.visible) [self monitorClicks:NO];
    if (menuPanel.visible) [NSCursor.arrowCursor set];
    hideChild(menuPanel);
    menuPanel = nil;
    menuItems.clear();
}

@end
