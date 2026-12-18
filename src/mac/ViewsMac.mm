// mac — Translate AppKit input into shared layout hits and model actions.
// Main thread. View points increase downward. Drag deltas are measured in unflipped screen points.

#import "MacApp.h"
#include "RendererMac.h"
#include <cmath>

using namespace qg;

@interface InteractivePanel : NSPanel
@end
@implementation InteractivePanel

- (BOOL)canBecomeKeyWindow {
    return YES;
}

@end

namespace qg {
NSVisualEffectView* visualEffect(NSRect frame, NSVisualEffectMaterial material) {
    auto effect = [[NSVisualEffectView alloc] initWithFrame:frame];
    effect.material = material;
    effect.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    effect.state = NSVisualEffectStateActive;
    return effect;
}

NSPanel* panel(NSView* content, BOOL interactive) {
    Class panelClass = interactive ? [InteractivePanel class] : [NSPanel class];
    NSPanel* window =
        [[panelClass alloc] initWithContentRect:content.bounds
                                      styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                        backing:NSBackingStoreBuffered
                                          defer:NO];
    window.opaque = NO;
    window.backgroundColor = NSColor.clearColor;
    window.releasedWhenClosed = NO;
    window.hasShadow = YES;
    window.hidesOnDeactivate = NO;
    window.ignoresMouseEvents = !interactive;
    window.contentView = content;
    return window;
}

Layout cardLayout(const AppConfig& config, const View& state) {
    auto layout = makeLayout(config, state);
    // Native glass supplies the background through 88%. Tint above it up to solid,
    // or retain a single alpha step at zero so the window still receives input.
    layout.glass =
        state.face == Face::Gadget && (config.opacity == 0 || config.opacity > AppConfig::defaultOpacity);
    if (layout.glass)
        layout.glassOpacity = config.opacity == 0 ? colors::hitTestAlpha
                                                  : (config.opacity - AppConfig::defaultOpacity) /
                                                        (100.f - AppConfig::defaultOpacity);
    return layout;
}
} // namespace qg

@implementation DrawingView

- (BOOL)isFlipped {
    return YES;
}

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    if (drawing) drawLayout(NSGraphicsContext.currentContext.CGContext, *drawing);
}

@end

@implementation TrackedView {
    NSTrackingArea* tracking;
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    [app setNeedsThemeUpdate];
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    (void)event;
    return YES;
}

- (void)mouseEntered:(NSEvent*)event {
    [self mouseMoved:event];
}

- (void)keyDown:(NSEvent*)event {
    if (event.keyCode == 53)
        [self cancelOperation:self];
    else
        [super keyDown:event];
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (tracking) [self removeTrackingArea:tracking];
    tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                            options:NSTrackingInVisibleRect | NSTrackingMouseEnteredAndExited |
                                                    NSTrackingMouseMoved | NSTrackingActiveAlways
                                              owner:self
                                           userInfo:nil];
    [self addTrackingArea:tracking];
}

@end

@implementation QuickMenuView {
    Hit pressed;
}

- (Hit)hitForEvent:(NSEvent*)event {
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    return drawing->hit(point.x, point.y);
}

- (void)mouseMoved:(NSEvent*)event {
    const int row = [self hitForEvent:event].index;
    drawing->items.front().rect = row < 0 ? qg::Rect{} : drawing->regions[row].rect;
    [NSCursor.arrowCursor set];
    self.needsDisplay = YES;
}

- (void)mouseDragged:(NSEvent*)event {
    [self mouseMoved:event];
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    drawing->items.front().rect = {};
    [NSCursor.arrowCursor set];
    self.needsDisplay = YES;
}

- (void)mouseDown:(NSEvent*)event {
    pressed = [self hitForEvent:event];
}

- (void)mouseUp:(NSEvent*)event {
    const auto hit = [self hitForEvent:event];
    const bool activate = self.window.visible && hit.index >= 0 && hit.index == pressed.index;
    pressed = {};
    if (activate) {
        auto owner = app;
        if (hit.action != Action::UseReset) [owner hideQuickMenu];
        [owner activate:hit];
    }
}

- (void)cancelOperation:(id)sender {
    (void)sender;
    pressed = {};
    [app hideQuickMenu];
}

@end

@implementation GadgetView {
    NSPoint start;
    float grab;
}

- (void)keyDown:(NSEvent*)event {
    auto owner = app;
    auto& state = owner->model->view;
    if (!trackingPress && state.face == Face::Gadget && !owner->model->config.isCompact()) {
        if (event.keyCode == 48) {
            // Follow the shared header's hit order, including Float in a docked flyout.
            const bool backwards = event.modifierFlags & NSEventModifierFlagShift;
            Hit adjacent, previous;
            bool next = state.focus.action == Action::Surface;
            for (const auto& region : drawing->regions) {
                if (region.clipped || region.hit.action == Action::Disabled) continue;
                if (backwards && state.focus.sameTarget(region.hit)) adjacent = previous;
                if (!backwards && next) adjacent = region.hit;
                next = state.focus.sameTarget(region.hit);
                previous = region.hit;
            }
            state.focus = adjacent.action != Action::Surface ? adjacent
                          : backwards                        ? previous
                                                             : drawing->regions.front().hit;
            [owner hideStatus];
            [owner arrange];
            return;
        }
        if ((event.keyCode == 36 || event.keyCode == 49) && state.focus.action != Action::Surface) {
            [owner activate:state.focus];
            return;
        }
    }
    [super keyDown:event];
}

- (void)mouseMoved:(NSEvent*)event {
    [app pointerChangedAt:[self.window convertPointToScreen:event.locationInWindow]];
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    [NSCursor.arrowCursor set];
    [app pointerChangedAt:NSEvent.mouseLocation];
}

- (void)rightMouseDown:(NSEvent*)event {
    [app quickMenu:event inView:self];
}

- (void)mouseDown:(NSEvent*)event {
    auto owner = app;
    if (event.modifierFlags & NSEventModifierFlagControl) {
        [self rightMouseDown:event];
        return;
    }
    [self.window makeFirstResponder:self];
    owner->model->view.focus = {};
    trackingPress = true;
    moved = false;
    start = [self.window convertPointToScreen:event.locationInWindow];
    originAtPress = self.window.frame.origin;
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    pressed = drawing->hit(point.x, point.y);
    if (pressed.action == Action::SetOpacity) {
        owner->model->beginOpacity(point.x);
        [owner arrange];
    } else if (pressed.action == Action::ReorderAccount) {
        const auto i = pressed.index;
        grab = point.y - drawing->cards.at(i).y - owner->model->view.reorder.offset(i);
        owner->model->view.reorder.begin(owner->model->config.rows.size(), i);
        [owner animate];
    }
    [self mouseMoved:event];
}

- (void)mouseDragged:(NSEvent*)event {
    if (!trackingPress) return;
    auto owner = app;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    if (pressed.action == Action::SetOpacity) {
        if (owner->model->dragOpacity(point.x)) [owner arrange];
    } else if (owner->model->view.reorder.dragging() && !drawing->cards.empty()) {
        owner->model->view.reorder.move(point.y - drawing->cards.front().y, grab, steadyMillis());
        [owner arrange];
    } else if (pressed.movable()) {
        const NSPoint now = [self.window convertPointToScreen:event.locationInWindow];
        // Use two screen positions. A moving window would feed its own translation back into local deltas.
        const CGFloat dx = now.x - start.x, dy = now.y - start.y;
        if (!moved && std::abs(dx) <= 4 && std::abs(dy) <= 4) return;
        moved = true;
        [self.window setFrameOrigin:NSMakePoint(originAtPress.x + dx, originAtPress.y + dy)];
        [owner pointerChangedAt:NSEvent.mouseLocation];
    } else
        [self mouseMoved:event];
}

- (void)mouseUp:(NSEvent*)event {
    if (!trackingPress) return;
    trackingPress = false;
    auto owner = app;
    const Hit down = pressed;
    pressed = {};
    if (down.action == Action::SetOpacity) {
        NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
        owner->model->dragOpacity(point.x);
        owner->model->finishOpacity(true);
        [owner arrange];
        [self mouseMoved:event];
        return;
    }
    if (moved) {
        moved = false;
        if (owner->model->config.isDocked() && owner->model->setDisplayStyle(DisplayStyle::Normal))
            owner->model->view.barFlyout = false;
        owner->placedTopLeft.reset();
        [owner arrange];
        const NSRect frame = self.window.frame;
        owner->model->config.left = NSMinX(frame);
        // Persist distance down from the primary screen top. AppKit measures upward from the bottom.
        owner->model->config.top = NSMaxY(NSScreen.screens.firstObject.frame) - NSMaxY(frame);
        owner->model->saveConfigChecked();
        return;
    }
    [self mouseMoved:event];
    auto& drag = owner->model->view.reorder;
    if (drag.dragging()) {
        owner->model->commitAccountReorder(steadyMillis());
        [owner arrange];
    } else {
        const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
        const Hit hit = drawing->hit(point.x, point.y);
        if (hit.sameTarget(down)) {
            // Only an in-bounds Surface or Detail double-click can change the floating mode.
            if (!owner->model->view.barFlyout && event.clickCount == 2 &&
                drawing->togglesOnDoubleClick(point.x, point.y, owner->model->view.face))
                [owner activate:{Action::ToggleCompact, -1, {}}];
            else
                [owner activate:hit];
        }
    }
}

- (void)cancelOperation:(id)sender {
    (void)sender;
    auto owner = app;
    owner->model->view.focus = {};
    if (moved) [self.window setFrameOrigin:originAtPress];
    if (pressed.action == Action::SetOpacity) owner->model->finishOpacity(false);
    if (owner->model->view.reorder.dragging()) {
        owner->model->view.reorder.finish(false, steadyMillis());
        [owner animate];
    } else if (!trackingPress) {
        if (owner->model->config.isDocked())
            [owner dismissFlyout];
        else if (owner->model->view.face == Face::Settings)
            [owner activate:{Action::Done, -1, {}}];
        else
            [owner setCardVisible:NO];
        return;
    }
    trackingPress = moved = false;
    pressed = {};
    [owner arrange];
}

- (void)scrollWheel:(NSEvent*)event {
    auto owner = app;
    auto delta = event.scrollingDeltaY;
    const bool across = owner->model->config.isCompact() && owner->model->view.face == Face::Gadget;
    if (across && fabs(event.scrollingDeltaX) > fabs(delta)) delta = event.scrollingDeltaX;
    const auto step = event.hasPreciseScrollingDeltas ? 1.f : across ? compactPitch : 12.f;
    owner->model->view.scrollBy(-delta * step, across, drawing->maxScroll);
    [owner arrange];
    [owner pointerChangedAt:NSEvent.mouseLocation];
}

@end
