#import "MacApp.h"
#include "RendererMac.h"
#include "core/Core.h"
#include <cmath>

using namespace qg;

@interface InteractivePanel : NSPanel
@end
@implementation InteractivePanel
- (BOOL)canBecomeKeyWindow { return YES; }
@end

namespace qg {
NSString* stringValue(std::wstring_view s) {
    const auto bytes = wideToUtf8(s);
    return [[NSString alloc] initWithBytes:bytes.data() length:bytes.size() encoding:NSUTF8StringEncoding];
}
NSVisualEffectView* visualEffect(NSRect frame, NSVisualEffectMaterial material) {
    auto effect = [[NSVisualEffectView alloc] initWithFrame:frame];
    effect.material = material;
    effect.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    effect.state = NSVisualEffectStateActive;
    return effect;
}
NSPanel* panel(NSView* content, BOOL interactive) {
    Class panelClass = interactive ? [InteractivePanel class] : [NSPanel class];
    NSPanel* p = [[panelClass alloc] initWithContentRect:content.bounds
        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    p.opaque = NO;
    p.backgroundColor = NSColor.clearColor;
    p.releasedWhenClosed = NO;
    p.hasShadow = YES;
    p.hidesOnDeactivate = NO;
    p.ignoresMouseEvents = !interactive;
    p.contentView = content;
    return p;
}
Layout cardLayout(const AppConfig& config, const View& state) {
    auto layout = makeLayout(config, state);
    // Native glass supplies the background through 88%. Tint above it up to solid,
    // or retain a single alpha step at zero so the window still receives input.
    layout.glass = state.face == Face::Gadget && (config.opacity == 0 || config.opacity > 88);
    if (layout.glass) layout.glassOpacity = config.opacity == 0 ? 1.f / 255.f : (config.opacity - 88) / 12.f;
    return layout;
}
} // namespace qg

@implementation DrawingView
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    if (drawing) drawLayout(NSGraphicsContext.currentContext.CGContext, *drawing);
}
@end

@implementation TrackedView {
    NSTrackingArea* tracking;
}
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (void)mouseEntered:(NSEvent*)event { [self mouseMoved:event]; }
- (void)keyDown:(NSEvent*)event {
    if (event.keyCode == 53) [self cancelOperation:self];
    else [super keyDown:event];
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (tracking) [self removeTrackingArea:tracking];
    tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingInVisibleRect |
        NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveAlways owner:self userInfo:nil];
    [self addTrackingArea:tracking];
}
@end

@implementation QuickMenuView {
    Hit pressed;
}
- (Hit)hitForEvent:(NSEvent*)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    return drawing->hit(p.x, p.y);
}
- (void)mouseMoved:(NSEvent*)event {
    const int row = [self hitForEvent:event].index;
    drawing->items.front().rect = row < 0 ? qg::Rect{} : drawing->regions[row].rect;
    [(row < 0 ? NSCursor.arrowCursor : NSCursor.pointingHandCursor) set];
    self.needsDisplay = YES;
}
- (void)mouseDragged:(NSEvent*)event { [self mouseMoved:event]; }
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    drawing->items.front().rect = {};
    [NSCursor.arrowCursor set];
    self.needsDisplay = YES;
}
- (void)mouseDown:(NSEvent*)event { pressed = [self hitForEvent:event]; }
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
- (void)cancelOperation:(id)sender { (void)sender; pressed = {}; [app hideQuickMenu]; }
@end

@implementation GadgetView {
    NSPoint start;
    float grab;
}
- (void)mouseMoved:(NSEvent*)event { [app pointerChangedAt:[self.window convertPointToScreen:event.locationInWindow]]; }
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    [NSCursor.arrowCursor set];
    if (app->model->view.face == Face::Settings) { [app pointerChanged]; return; }
    // Let the pointer cross between the attached toolbar and the card.
    [app performSelector:@selector(pointerChanged) withObject:nil afterDelay:0.08];
}
- (void)rightMouseDown:(NSEvent*)event { [app quickMenu:event inView:self]; }
- (void)mouseDown:(NSEvent*)event {
    auto owner = app;
    if (event.modifierFlags & NSEventModifierFlagControl) {
        [self rightMouseDown:event];
        return;
    }
    [self.window makeFirstResponder:self];
    trackingPress = true;
    moved = false;
    start = [self.window convertPointToScreen:event.locationInWindow];
    originAtPress = self.window.frame.origin;
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    pressed = drawing->hit(p.x, p.y);
    if (pressed.action == Action::SetOpacity) {
        owner->model->beginOpacity(p.x);
        [owner arrange];
    } else if (pressed.action == Action::ReorderAccount) {
        const auto i = pressed.index;
        grab = p.y - drawing->cards.at(i).y - owner->model->view.reorder.offset(i);
        owner->model->view.reorder.begin(owner->model->config.rows.size(), i);
        [owner animate];
    }
    [self mouseMoved:event];
}
- (void)mouseDragged:(NSEvent*)event {
    if (!trackingPress) return;
    auto owner = app;
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    if (pressed.action == Action::SetOpacity) {
        if (owner->model->dragOpacity(p.x)) [owner arrange];
    } else if (owner->model->view.reorder.dragging() && !drawing->cards.empty()) {
        owner->model->view.reorder.move(p.y - drawing->cards.front().y, grab, steadyMillis());
        [owner arrange];
    } else if (!isBar && (owner->model->view.face == Face::Gadget || pressed.action == Action::Surface)) {
        const NSPoint now = [self.window convertPointToScreen:event.locationInWindow];
        const CGFloat dx = now.x - start.x, dy = now.y - start.y;
        if (!moved && std::abs(dx) <= 4 && std::abs(dy) <= 4) return;
        moved = true;
        [self.window setFrameOrigin:NSMakePoint(originAtPress.x + dx, originAtPress.y + dy)];
        [owner pointerChanged];
    } else [self mouseMoved:event];
}
- (void)mouseUp:(NSEvent*)event {
    if (!trackingPress) return;
    trackingPress = false;
    auto owner = app;
    const Hit down = pressed;
    pressed = {};
    if (down.action == Action::SetOpacity) {
        NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
        owner->model->dragOpacity(p.x);
        owner->model->finishOpacity(true);
        [owner arrange];
        [self mouseMoved:event];
        return;
    }
    if (moved) {
        moved = false;
        if (owner->model->config.taskbar && owner->model->setDisplayStyle(DisplayStyle::Normal))
            owner->model->view.barFlyout = false;
        owner->placedTopLeft.reset();
        [owner arrange];
        const NSRect frame = self.window.frame;
        owner->model->config.left = NSMinX(frame);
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
        const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
        const Hit hit = drawing->hit(p.x, p.y);
        if (hit.action == down.action && hit.index == down.index) {
            if (!isBar && !owner->model->view.barFlyout && event.clickCount == 2 &&
                drawing->togglesOnDoubleClick(p.x, p.y, owner->model->view.face))
                [owner activate:{Action::ToggleCompact, -1, {}}];
            else [owner activate:hit];
        }
    }
}
- (void)cancelOperation:(id)sender {
    (void)sender;
    auto owner = app;
    if (moved) [self.window setFrameOrigin:originAtPress];
    if (pressed.action == Action::SetOpacity) owner->model->finishOpacity(false);
    if (owner->model->view.reorder.dragging()) {
        owner->model->view.reorder.finish(false, steadyMillis());
        [owner animate];
    } else if (!trackingPress) {
        if (owner->model->config.taskbar) [owner dismissFlyout];
        else if (owner->model->view.face == Face::Settings) [owner activate:{Action::Done, -1, {}}];
        else [owner setCardVisible:NO];
        return;
    }
    trackingPress = moved = false;
    pressed = {};
    [owner arrange];
}
- (void)scrollWheel:(NSEvent*)event {
    auto owner = app;
    auto delta = event.scrollingDeltaY;
    if (owner->model->config.compact && owner->model->view.face == Face::Gadget && fabs(event.scrollingDeltaX) > fabs(delta))
        delta = event.scrollingDeltaX;
    owner->model->view.scroll -= delta * (event.hasPreciseScrollingDeltas ? 1 : 12);
    [owner arrange];
    [owner pointerChanged];
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    [app setNeedsThemeUpdate];
}
@end
