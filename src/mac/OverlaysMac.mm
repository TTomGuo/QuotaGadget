#import "MacApp.h"
#include "RendererMac.h"
#import <QuartzCore/CALayer.h>
#include <algorithm>

using namespace qg;

namespace {
void hideChild(NSPanel* p) {
    [p.parentWindow removeChildWindow:p];
    [p orderOut:nil];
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
}

@implementation MacApp (Overlays)
- (void)createOverlays {
    bar = [GadgetView new];
    bar->app = self;
    bar->isBar = YES;
    bar->drawing = &toolbar;
    barPanel = panel(bar, YES);
    DrawingView* tip = [DrawingView new];
    tip->drawing = &detail;
    tooltip = panel(tip, NO);
}
- (void)hideHoverPanels {
    hideChild(tooltip);
    hideChild(barPanel);
}
- (void)pointerChanged {
    [self pointerChangedAt:NSEvent.mouseLocation];
}
- (void)pointerChangedAt:(NSPoint)mouse {
    if (menuPanel.visible || !cardPanel.visible || card->moved || closing) {
        card.toolTip = nil;
        [self hideHoverPanels];
        return;
    }
    auto& state = model->view;
    const auto& config = model->config;
    NSPoint inCard = [card convertPoint:[card.window convertPointFromScreen:mouse] fromView:nil];
    const bool inside = NSPointInRect(inCard, card.bounds);
    const bool inBar = barPanel.visible && NSPointInRect(mouse, barPanel.frame);
    const auto hit = inside ? layout.hit(inCard.x, inCard.y) : Hit{};
    const auto tip = state.tooltip(hit);
    card.toolTip = tip.empty() ? nil : stringValue(tip);
    if (state.setPointer(hit, card->pressed)) {
        layout = cardLayout(config, state);
        card.needsDisplay = YES;
    }
    const NSRect owner = [card.window convertRectToScreen:[card convertRect:card.bounds toView:nil]];
    const NSRect work = card.window.screen.visibleFrame;
    auto cursorAction = hit.action;
    if (state.face == Face::Gadget && !config.compact && (inside || inBar || bar->trackingPress)) {
        const NSPoint p = [bar convertPoint:[barPanel convertPointFromScreen:mouse] fromView:nil];
        auto action = inBar ? toolbar.hit(p.x, p.y).action : Action::Surface;
        if (inBar) cursorAction = action;
        const bool below = NSMaxY(owner) + hoverBarHeight > NSMaxY(work);
        toolbar = makeHoverBarLayout(state.light, below, config.compact, state.spin, action, bar->pressed.action, state.barFlyout);
        NSRect r = NSMakeRect(std::clamp(NSMaxX(owner) - toolbar.width, NSMinX(work), NSMaxX(work) - toolbar.width),
                              below ? std::max(NSMinY(work), NSMinY(owner) - toolbar.height) : NSMaxY(owner),
                              toolbar.width, toolbar.height);
        [barPanel setFrame:r display:YES];
        if (!barPanel.parentWindow) [card.window addChildWindow:barPanel ordered:NSWindowAbove];
        [barPanel orderFront:nil];
        bar.needsDisplay = YES;
    } else hideChild(barPanel);
    if (state.reorder.dragging()) [NSCursor.closedHandCursor set];
    else if (inside || inBar || bar->trackingPress) {
        NSCursor* cursor = cursorAction == Action::ReorderAccount ? NSCursor.openHandCursor :
            cursorAction == Action::Surface || cursorAction == Action::Detail ? NSCursor.arrowCursor : NSCursor.pointingHandCursor;
        [cursor set];
    }
    const int hovered = state.hoveredRow;
    if (config.compact && hovered >= 0 && static_cast<size_t>(hovered) < config.rows.size()) {
        detail = makeAccountHoverLayout(config.rows[hovered], state);
        const auto size = CGSizeMake(detail.width, detail.height);
        CGRect slotOwner = owner;
        if (const auto slot = detailRegionRect(layout, hovered); slot && slot->w > 0) {
            slotOwner.origin.x = NSMinX(owner) + slot->x;
            slotOwner.size.width = slot->w;
        }
        const auto origin = macTooltipOrigin(slotOwner, work, size, config.compact);
        [tooltip setFrame:{origin, size} display:YES];
        if (!tooltip.parentWindow) [card.window addChildWindow:tooltip ordered:NSWindowAbove];
        [tooltip orderFront:nil];
        tooltip.contentView.needsDisplay = YES;
    } else hideChild(tooltip);
}
- (BOOL)fetchingRow:(const AccountRow*)row {
    return row && std::ranges::any_of(jobs, [&](const auto& job) {
        return isFetchFor(job->result, row->account);
    });
}
- (void)showResetStatus {
    if (model->view.status.empty() || !cardPanel.visible) return;
    const NSRect work = cardPanel.screen.visibleFrame;
    detail = makeMacTooltipLayout(model->view.status, model->view.light, NSWidth(work), NSHeight(work));
    const auto size = CGSizeMake(detail.width, detail.height);
    const auto origin = macTooltipOrigin(cardPanel.frame, work, size, model->config.compact);
    [tooltip setFrame:{origin, size} display:YES];
    if (!tooltip.parentWindow) [cardPanel addChildWindow:tooltip ordered:NSWindowAbove];
    [tooltip orderFront:nil];
    tooltip.contentView.needsDisplay = YES;
}
- (void)showResetConfirmation {
    const auto* row = model->selectedResetRow();
    const auto* target = model->confirmResetRow([self fetchingRow:row]);
    if (!target) {
        [self hideQuickMenu];
        [self showResetStatus];
        return;
    }
    menuLayout = makeMacPopupMenuLayout(buildResetConfirmation(*target), model->view.light);
    menuLayout.glass = false;
    const NSRect old = menuPanel.frame, work = menuPanel.screen.visibleFrame;
    const auto origin = menuOrigin(NSMakePoint(NSMinX(old), NSMaxY(old)), work, menuLayout,
                                   model->config.compact ? menuPanel.parentWindow : nil);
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
    [self hideHoverPanels];
    const NSPoint point = [source convertPoint:event.locationInWindow fromView:nil];
    const auto* row = model->selectResetRow(source == card ? layout.hit(point.x, point.y) : Hit{});
    const bool busy = model->view.resetting || [self fetchingRow:row];
    const auto items = fromStatusItem ? buildTrayContextMenu(cardPanel.visible, model->config.compact, model->config.taskbar)
                                      : buildWidgetContextMenu(model->config.compact, row, busy, model->config.taskbar);
    menuLayout = makeMacPopupMenuLayout(items, model->view.light);
    menuLayout.glass = false;
    auto view = [[QuickMenuView alloc] initWithFrame:NSMakeRect(0, 0, menuLayout.width, menuLayout.height)];
    view->app = self;
    view->drawing = &menuLayout;
    auto effect = [[NSVisualEffectView alloc] initWithFrame:view.bounds];
    effect.material = NSVisualEffectMaterialMenu;
    effect.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    effect.state = NSVisualEffectStateActive;
    effect.wantsLayer = YES;
    effect.layer.cornerRadius = menuLayout.cornerRadius;
    effect.layer.masksToBounds = YES;
    [effect addSubview:view];
    menuPanel = panel(effect, YES);
    menuPanel.appearance = [NSAppearance appearanceNamed:menuLayout.light ? NSAppearanceNameAqua : NSAppearanceNameDarkAqua];
    menuPanel.level = NSPopUpMenuWindowLevel;
    menuPanel.acceptsMouseMovedEvents = YES;
    [menuPanel setFrameOrigin:menuOrigin(anchor, work, menuLayout, !fromStatusItem && model->config.compact ? cardPanel : nil)];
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
    localClicks = [NSEvent addLocalMonitorForEventsMatchingMask:clicks handler:^NSEvent*(NSEvent* e) {
        if (e.window && e.window == self->menuPanel) return e;
        [self hideQuickMenu];
        if (e.window != self->cardPanel && e.window != self->barPanel && e.window != self->statusItem.button.window)
            [self dismissFlyout];
        return e;
    }];
    globalClicks = [NSEvent addGlobalMonitorForEventsMatchingMask:clicks handler:^(NSEvent*) {
        [self hideQuickMenu];
        [self dismissFlyout];
    }];
}
- (void)hideQuickMenu {
    if (!model->config.taskbar || !cardPanel.visible) [self monitorClicks:NO];
    if (menuPanel.visible) [NSCursor.arrowCursor set];
    hideChild(menuPanel);
    menuPanel = nil;
}
@end
