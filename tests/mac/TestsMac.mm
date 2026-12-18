#import <AppKit/AppKit.h>
#import <QuartzCore/CALayer.h>
#import "mac/MacApp.h"
#include "../Preview.h"
#include "../Test.h"
#include "core/Core.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

// Status-item actions get the mouse button from NSApp.currentEvent.
@interface WidgetTestApplication : NSApplication
@property(strong) NSEvent* statusEvent;
@end
@implementation WidgetTestApplication

- (NSEvent*)currentEvent {
    return self.statusEvent ?: [super currentEvent];
}

@end

@interface WidgetTestMacApp : MacApp
@property(nonatomic) NSUInteger manualRefreshes;
@end
@implementation WidgetTestMacApp

- (void)refresh:(BOOL)manual {
    if (manual) ++_manualRefreshes;
    [super refresh:manual];
}

@end

namespace qg::test {
int runAll();

namespace {
struct WidgetFixture {
    WidgetTestMacApp* app = [WidgetTestMacApp new];
    std::wstring path = joinPath(joinPath(temporaryDirectory(), L"quota-ui-" + randomPathId()), L"accounts.json");

    WidgetFixture(bool noTray = false, bool startup = false) {
        app->model.emplace(AppOptions{path, true, noTray, startup});
        app->model->config.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
    }

    void launch() {
        [app applicationDidFinishLaunching:[NSNotification
                                               notificationWithName:NSApplicationDidFinishLaunchingNotification
                                                             object:NSApp]];
        if (!app->model->options.noTray) {
            NSStatusBarButton* button = app->statusItem.button;
            auto attached = [&] {
                NSWindow* window = button.window;
                return window.screen &&
                       NSIntersectsRect([window convertRectToScreen:[button convertRect:button.bounds toView:nil]],
                                        window.screen.frame);
            };
            NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:5];
            while (!attached() && deadline.timeIntervalSinceNow > 0)
                [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
            if (!attached()) throw std::runtime_error("menu-bar button did not attach to a screen");
        }
    }

    ~WidgetFixture() {
        app->closing = true;
        [app applicationWillTerminate:[NSNotification notificationWithName:NSApplicationWillTerminateNotification
                                                                    object:NSApp]];
        [app->timer invalidate];
        [app->animation invalidate];
        [app hideQuickMenu];
        [app->cardPanel close];
        [NSObject cancelPreviousPerformRequestsWithTarget:app];
        if (app->statusItem) [NSStatusBar.systemStatusBar removeStatusItem:app->statusItem];
        removeTemporaryTree(app->model->home);
    }
};

NSEvent* mouse(NSView* view, NSPoint point, NSEventType type, NSInteger count = 1,
               NSEventModifierFlags modifiers = 0) {
    return [NSEvent mouseEventWithType:type
                              location:[view convertPoint:point toView:nil]
                         modifierFlags:modifiers
                             timestamp:NSProcessInfo.processInfo.systemUptime
                          windowNumber:view.window.windowNumber
                               context:nil
                           eventNumber:1
                            clickCount:count
                              pressure:1];
}

void click(NSView* view, NSPoint point, NSInteger count = 1) {
    [view mouseDown:mouse(view, point, NSEventTypeLeftMouseDown, count)];
    [view mouseUp:mouse(view, point, NSEventTypeLeftMouseUp, count)];
}

void escape(NSView* view) {
    [view keyDown:[NSEvent keyEventWithType:NSEventTypeKeyDown
                                         location:NSZeroPoint
                                    modifierFlags:0
                                        timestamp:0
                                     windowNumber:view.window.windowNumber
                                          context:nil
                                       characters:@"\033"
                      charactersIgnoringModifiers:@"\033"
                                        isARepeat:NO
                                          keyCode:53]];
}

NSPoint actionPoint(const Layout& layout, Action action) {
    for (const auto& region : layout.regions) {
        const auto rect = region.rect;
        if (region.hit.action == action) return NSMakePoint(rect.x + rect.w / 2, rect.y + rect.h / 2);
    }
    throw std::runtime_error("expected control missing from layout");
}

void clickStatus(NSStatusBarButton* button, NSEventType type) {
    auto testApp = (WidgetTestApplication*)NSApp;
    testApp.statusEvent = mouse(button, NSZeroPoint, type);
    BOOL sent = [NSApp sendAction:button.action to:button.target from:button];
    testApp.statusEvent = nil;
    if (!sent) throw std::runtime_error("status button has no action target");
}

void hover(NSView* view, NSPoint point) {
    [view mouseMoved:mouse(view, point, NSEventTypeMouseMoved, 0)];
}

void checkMenuRows(const Layout& popup, const MenuItems& items) {
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& entry = items[i];
        if (entry.label.empty()) continue;
        const bool header = entry.icon == Mark::Box;
        const auto& rect = popup.regions.at(i).rect;
        const auto label = std::ranges::find_if(popup.items, [&](const Item& item) {
            return item.mark == Mark::Text && item.text == entry.label && item.rect.y == rect.y;
        });
        if (label == popup.items.end() || label->rect.x != (header ? 13 : 30) ||
            label->size != (header ? 12 : 13.5f) || rect.h != (header ? 21 : 28))
            throw std::runtime_error("menu label typography or row geometry");
        const auto icon = std::ranges::find_if(popup.items, [&](const Item& item) {
            return item.rect.y == rect.y && item.mark != Mark::Text && item.mark != Mark::Box;
        });
        if (header ? icon != popup.items.end() : icon == popup.items.end() || icon->mark != entry.icon)
            throw std::runtime_error("menu vector icon missing, incorrect or drawn on a header");
    }
}

void checkToolbarPointer(WidgetTestMacApp* app) {
    auto card = (NSView*)app->card;
    auto bar = card;
    const auto detail = actionPoint(app->layout, Action::Detail);
    const auto freshness = actionPoint(app->layout, Action::Freshness);
    auto& quota = app->model->config.rows.front().quota;
    quota.error = "Request timed out";
    [app arrange];
    hover(card, freshness);
    require([card.toolTip isEqualToString:@"Show sync details"] &&
                NSCursor.currentCursor == NSCursor.pointingHandCursor && !app->statusPanel.visible,
            "sync hover offers a native hint and pointing hand");
    const auto key = [&](unsigned short code, NSString* characters) {
        [card keyDown:[NSEvent keyEventWithType:NSEventTypeKeyDown
                                             location:NSZeroPoint
                                        modifierFlags:0
                                            timestamp:0
                                         windowNumber:card.window.windowNumber
                                              context:nil
                                           characters:characters
                          charactersIgnoringModifiers:characters
                                            isARepeat:NO
                                              keyCode:code]];
    };
    key(48, @"\t");
    require(app->model->view.focus.action == Action::Freshness && !app->statusPanel.visible,
            "Tab focuses sync without opening a banner");
    key(36, @"\r");
    require(app->statusPanel.visible, "Return opens sync diagnostics");
    key(48, @"\t");
    require(app->model->view.focus.action == Action::Refresh && !app->statusPanel.visible,
            "next Tab dismisses the banner and focuses Refresh");
    click(card, freshness);
    [app arrange];
    require(app->statusPanel.visible && std::ranges::find(app->statusLayout.items, L"Request timed out",
                                                          &Item::text) != app->statusLayout.items.end(),
            "a layout tick preserves explicit sync feedback");
    quota.error.clear();
    hover(card, detail);
    if (app->statusPanel.visible || NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("account hover must keep the pinned header with an arrow cursor");
    const auto compact = actionPoint(app->layout, Action::ModeCompact);
    const auto gear = actionPoint(app->layout, Action::Settings);
    const auto pressed = [&] {
        return std::ranges::any_of(app->layout.items, [&](const Item& item) {
            return item.mark == Mark::Box && item.rect.contains(compact.x, compact.y) && item.opacity < 1;
        });
    };
    hover(bar, NSMakePoint(1, 1));
    if (NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("toolbar margin must use the arrow");
    hover(bar, compact);
    if (NSCursor.currentCursor != NSCursor.arrowCursor || pressed())
        throw std::runtime_error("toolbar hover cursor or idle opacity");
    [bar mouseDown:mouse(bar, compact, NSEventTypeLeftMouseDown)];
    if (!pressed()) throw std::runtime_error("toolbar press must paint immediately");
    [bar mouseDragged:mouse(bar, NSMakePoint(-200, -200), NSEventTypeLeftMouseDragged)];
    if (pressed() || NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("toolbar drag outside must clear pressed paint and restore the arrow");
    [bar mouseDragged:mouse(bar, gear, NSEventTypeLeftMouseDragged)];
    if (pressed()) throw std::runtime_error("toolbar drag to another action retained pressed paint");
    [bar mouseUp:mouse(bar, gear, NSEventTypeLeftMouseUp)];
    if (app->model->view.face != Face::Gadget || app->model->config.isCompact())
        throw std::runtime_error("toolbar drag between actions activated one");
    [bar mouseDown:mouse(bar, compact, NSEventTypeLeftMouseDown)];
    escape(bar);
    [bar mouseUp:mouse(bar, compact, NSEventTypeLeftMouseUp)];
    hover(card, detail);
    hover(bar, compact);
    if (pressed() || app->model->config.isCompact())
        throw std::runtime_error("toolbar Escape must clear the press and discard the release");
    app->model->config.rows.front().quota.windows = {{"Gemini 5h", 28, 0}};
    click(bar, compact);
    if (!app->model->config.isCompact())
        throw std::runtime_error("toolbar single click must switch to Compact and hide the header");
    const auto refresh = actionPoint(app->layout, Action::Refresh);
    const auto menuBar = actionPoint(app->layout, Action::ModeTaskbar);
    hover(card, actionPoint(app->layout, Action::Detail));
    if (app->statusPanel.visible || card.toolTip || app->model->view.hoveredRow() != 0)
        throw std::runtime_error("Compact account hover must highlight the row without opening a panel");
    quota.error = "Request timed out";
    [app arrange];
    click(card, actionPoint(app->layout, Action::Detail));
    require(app->statusPanel.visible && app->model->config.isCompact(), "Compact click opens sync diagnostics");
    quota.error.clear();
    [app arrange];
    hover(card, refresh);
    if (![card.toolTip isEqualToString:@"Refresh"] || app->statusPanel.visible ||
        NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("Compact Refresh must show its own hint and use the arrow");
    for (NSInteger count : {1, 2}) {
        const auto calls = app.manualRefreshes;
        click(card, refresh, count);
        if (!app->model->config.isCompact() || app.manualRefreshes != calls + 1 || !app->jobs.empty())
            throw std::runtime_error(
                "Compact Refresh must dispatch a manual refresh without expanding or bypassing isolation");
    }
    hover(card, menuBar);
    if (![card.toolTip isEqualToString:@"Menu Bar"] || app->statusPanel.visible ||
        NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("Compact Menu Bar must show only its own tooltip and use the arrow");
    click(card, menuBar);
    if (app->model->config.style != DisplayStyle::Taskbar || app->cardPanel.visible)
        throw std::runtime_error("Compact Menu Bar single click must dock the card");
    clickStatus(app->statusItem.button, NSEventTypeLeftMouseUp);
    hover(card, actionPoint(app->layout, Action::Detail));
    const auto floatControl = actionPoint(app->layout, Action::ModeNormal);
    if (app->statusPanel.visible || !app->model->view.barFlyout || floatControl.x != compact.x ||
        app->layout.hit(floatControl.x, floatControl.y).tip != L"Float")
        throw std::runtime_error("menu bar flyout must offer Float in the same toolbar slot as Compact");
    click(bar, floatControl);
    if (app->model->config.style != DisplayStyle::Normal || app->model->view.barFlyout || !app->cardPanel.visible)
        throw std::runtime_error("Float single click must restore the Normal card");
}

void checkSettingsPointer(MacApp* app) {
    auto card = (NSView*)app->card;
    const auto row = actionPoint(app->layout, Action::ReorderAccount);
    hover(card, row);
    if (![card.toolTip isEqualToString:@"Drag to reorder"] || app->statusPanel.visible ||
        NSCursor.currentCursor != NSCursor.openHandCursor)
        throw std::runtime_error("Settings row hover must show only the grab cursor");
    [card mouseDown:mouse(card, row, NSEventTypeLeftMouseDown)];
    if (NSCursor.currentCursor != NSCursor.closedHandCursor || !app->model->view.reorder.dragging())
        throw std::runtime_error("Settings row press must use the closed-hand cursor");
    escape(card);
    const auto remove = actionPoint(app->layout, Action::Remove);
    hover(card, remove);
    if (![card.toolTip isEqualToString:@"Remove account"] || NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("remove button lost its tooltip or arrow");
    auto& state = app->model->view;
    state.appUpdateAvailable = state.manualUpdateFeedback = true;
    for (auto feedback :
         {L"Up to date", L"App check failed", L"Move to Applications to update", L"Updated · Reopen app"}) {
        state.appUpdateStatus = feedback;
        [app arrange];
        hover(card, actionPoint(app->layout, Action::UpdateApp));
        if (state.appUpdateStatus == L"Up to date") {
            if (card.toolTip) throw std::runtime_error("redundant up-to-date tooltip");
        } else if (![card.toolTip isEqualToString:[NSString stringWithUTF8String:wideToUtf8(feedback).c_str()]]) {
            throw std::runtime_error("update button lost its actionable feedback");
        }
    }
}

void checkOpacitySlider(MacApp* app, const std::wstring& path) {
    auto surface = (NSView*)app->card;
    const auto frame = app->cardPanel.frame;
    const CGFloat y = actionPoint(app->layout, Action::SetOpacity).y;
    auto event = [&](CGFloat x, NSEventType type) { return mouse(surface, NSMakePoint(x, y), type); };
    hover(surface, NSMakePoint(101, y));
    if (NSCursor.currentCursor != NSCursor.arrowCursor) throw std::runtime_error("opacity slider hover cursor");
    auto checkDrag = [&](int percent) {
        if (app->model->config.opacity != percent || loadConfigFile(path).opacity != 88 ||
            app->model->view.press.action != Action::SetOpacity || !NSEqualRects(frame, app->cardPanel.frame))
            throw std::runtime_error("slider must update on press and drag without moving or saving");
    };
    [surface mouseDown:event(101, NSEventTypeLeftMouseDown)];
    checkDrag(0);
    [surface mouseDragged:event(164, NSEventTypeLeftMouseDragged)];
    checkDrag(50);
    [surface mouseDragged:event(260, NSEventTypeLeftMouseDragged)];
    checkDrag(100);
    [surface mouseUp:event(260, NSEventTypeLeftMouseUp)];
    if (loadConfigFile(path).opacity != 100) throw std::runtime_error("slider release must persist");
    [surface mouseDown:event(101, NSEventTypeLeftMouseDown)];
    escape(surface);
    [surface mouseUp:event(101, NSEventTypeLeftMouseUp)];
    if (app->model->config.opacity != 100 || loadConfigFile(path).opacity != 100)
        throw std::runtime_error("Escape must restore the slider and ignore the release");
    click(surface, NSMakePoint(101, y));
    if (loadConfigFile(path).opacity != 0 || app->cardPanel.contentView.subviews.firstObject.alphaValue != 1 ||
        !app->cardPanel.hasShadow || app->layout.glass)
        throw std::runtime_error("zero card opacity must retain the Settings material and shadow");
}

void checkWidgetControls() {
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp finishLaunching];
    WidgetFixture fixture;
    auto app = fixture.app;
    app->model->config.hidden = true;
    saveConfigFile(fixture.path, app->model->config);
    fixture.launch();
    auto button = app->statusItem.button;
    auto panel = app->cardPanel;
    if (!button.image.isTemplate) throw std::runtime_error("menu bar lacks a template image");
    if (!panel.visible || panel.hidesOnDeactivate || !panel.canBecomeKeyWindow ||
        panel.level != NSFloatingWindowLevel || !(panel.styleMask & NSWindowStyleMaskNonactivatingPanel) ||
        loadConfigFile(fixture.path).hidden)
        throw std::runtime_error("manual launch must restore a visible floating widget");
    const auto spaces = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    if ((panel.collectionBehavior & spaces) != spaces) throw std::runtime_error("widget Spaces behavior");
    const NSRect normal = panel.frame, work = panel.screen.visibleFrame;
    if (app->layout.width != normalCardWidth || NSMaxX(normal) != NSMaxX(work) - 20 ||
        NSMaxY(normal) != NSMaxY(work) - 20)
        throw std::runtime_error("default top-right widget placement");
    auto container = panel.contentView;
    auto effect = (NSVisualEffectView*)container.subviews.firstObject;
    if (![effect isKindOfClass:[NSVisualEffectView class]] || effect.material != NSVisualEffectMaterialPopover ||
        effect.blendingMode != NSVisualEffectBlendingModeBehindWindow ||
        effect.state != NSVisualEffectStateActive || !container.layer.masksToBounds ||
        container.layer.cornerRadius != 14 || app->layout.glass)
        throw std::runtime_error("Normal widget must draw a single clipped native glass surface");
    auto surface = (NSView*)app->card;
    if (container.subviews.lastObject != surface || !NSEqualRects(surface.frame, container.bounds) ||
        !NSEqualRects(effect.frame, container.bounds))
        throw std::runtime_error("card and effect must fill the container as front and rear siblings");
    for (int percent : {0, 44, 94, 100, 88}) {
        app->model->config.opacity = percent;
        [app arrange];
        const float tint = percent == 0 ? 1.f / 255.f : percent > 88 ? (percent - 88) / 12.f : 0.f;
        if (effect.alphaValue != std::min(1., percent / 88.) || surface.alphaValue != 1 ||
            panel.hasShadow != (percent > 0) || app->layout.glass != (tint > 0) ||
            (app->layout.glass && app->layout.glassOpacity != tint) ||
            [container hitTest:NSMakePoint(55, 3)] != surface)
            throw std::runtime_error("native gadget effect, tint, shadow and input surface at selected opacity");
    }
    checkToolbarPointer(app);
    click(surface, actionPoint(app->layout, Action::Detail), 2);
    if (!app->model->config.isCompact() || !loadConfigFile(fixture.path).isCompact() || app->layout.glass ||
        container.layer.cornerRadius != 15 || NSMaxY(panel.frame) != NSMaxY(normal) ||
        NSMinX(panel.frame) != NSMinX(normal))
        throw std::runtime_error("double click must persist Compact and keep its pill anchored at top left");

    // Releasing over the same account after a drag must suppress the click.
    const NSRect beforeDrag = panel.frame;
    const NSPoint slot = actionPoint(app->layout, Action::Detail);
    [surface mouseDown:mouse(surface, slot, NSEventTypeLeftMouseDown)];
    [surface mouseDragged:mouse(surface, NSMakePoint(slot.x - 4, slot.y), NSEventTypeLeftMouseDragged)];
    if (!NSEqualRects(beforeDrag, panel.frame)) throw std::runtime_error("four-point jitter moved the widget");
    [surface mouseDragged:mouse(surface, NSMakePoint(slot.x - 45, slot.y + 18), NSEventTypeLeftMouseDragged)];
    if (!NSEqualRects(NSOffsetRect(beforeDrag, -45, -18), panel.frame) || app->statusPanel.visible)
        throw std::runtime_error("drag must move the panel in screen coordinates and hide overlays");
    [surface mouseUp:mouse(surface, slot, NSEventTypeLeftMouseUp)];
    const auto saved = loadConfigFile(fixture.path);
    const NSRect moved = panel.frame;
    const CGFloat primaryTop = NSMaxY(NSScreen.screens.firstObject.frame);
    if (!saved.isCompact() || !app->model->config.isCompact() || saved.left != NSMinX(moved) ||
        saved.top != primaryTop - NSMaxY(moved))
        throw std::runtime_error("drag must persist top-down coordinates and suppress the dock click");
    [surface mouseDown:mouse(surface, slot, NSEventTypeLeftMouseDown)];
    [surface mouseDragged:mouse(surface, NSMakePoint(slot.x - 10, slot.y), NSEventTypeLeftMouseDragged)];
    if (NSEqualRects(panel.frame, moved)) throw std::runtime_error("second drag never moved");
    escape(surface);
    [surface mouseUp:mouse(surface, slot, NSEventTypeLeftMouseUp)];
    const auto cancelled = loadConfigFile(fixture.path);
    if (!NSEqualRects(panel.frame, moved) || cancelled.left != saved.left || cancelled.top != saved.top ||
        !cancelled.isCompact())
        throw std::runtime_error("Escape must roll back an active drag and discard the release");

    [surface rightMouseDown:mouse(surface, NSMakePoint(40, 20), NSEventTypeRightMouseDown)];
    if (!app->menuPanel.visible || app->menuLayout.glass || app->menuPanel.parentWindow != surface.window ||
        !NSContainsRect(surface.window.screen.visibleFrame, app->menuPanel.frame))
        throw std::runtime_error("card quick menu placement and native glass");
    auto menuView = app->menuPanel.contentView.subviews.lastObject;
    const NSPoint settingsRow = actionPoint(app->menuLayout, Action::Settings);
    hover(menuView, settingsRow);
    if (!app->menuLayout.items.front().rect.contains(settingsRow.x, settingsRow.y) ||
        NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("menu hover missed Settings");
    [app showStatus:L"Sync status\nDetails"];
    for (const auto* theme : {"dark", "light", "auto"}) {
        app->model->config.theme = theme;
        [app arrange];
        const auto light = app->layout.light;
        require(app->menuPanel.visible && app->menuPanel.contentView.subviews.lastObject == menuView &&
                    app->menuLayout.light == light && !app->menuLayout.glass &&
                    app->menuLayout.items.front().rect.contains(settingsRow.x, settingsRow.y) &&
                    app->menuPanel.appearance == panel.appearance && app->statusPanel.visible &&
                    app->statusLayout.light == light && app->statusLayout.items.back().text == L"Details",
                "a live theme change preserves menu hover, native material and status text");
    }
    [app hideStatus];
    const auto hideRow = actionPoint(app->menuLayout, Action::Hide);
    const auto divider = NSMakePoint(settingsRow.x, (settingsRow.y + hideRow.y) / 2);
    for (auto empty : {divider, NSMakePoint(1, 1)}) {
        hover(menuView, empty);
        if (app->menuLayout.items.front().rect.w || NSCursor.currentCursor != NSCursor.arrowCursor)
            throw std::runtime_error("quick menu margin and divider must clear hover and use the arrow");
    }
    hover(menuView, settingsRow);
    [menuView mouseExited:mouse(menuView, NSZeroPoint, NSEventTypeMouseMoved, 0)];
    if (app->menuLayout.items.front().rect.w || NSCursor.currentCursor != NSCursor.arrowCursor)
        throw std::runtime_error("quick menu exit must clear hover and restore the arrow");
    [menuView mouseUp:mouse(menuView, settingsRow, NSEventTypeLeftMouseUp)];
    [menuView rightMouseUp:mouse(menuView, settingsRow, NSEventTypeRightMouseUp)];
    [menuView mouseDown:mouse(menuView, settingsRow, NSEventTypeLeftMouseDown)];
    [menuView mouseUp:mouse(menuView, hideRow, NSEventTypeLeftMouseUp)];
    if (!app->menuPanel.visible || !panel.visible || app->model->view.face != Face::Gadget)
        throw std::runtime_error("quick menu must ignore stray releases and releases on a different action");
    click(menuView, settingsRow);
    if (app->menuPanel.visible || app->model->view.face != Face::Settings)
        throw std::runtime_error("Settings click did not activate and dismiss the menu");
    if (container.layer.cornerRadius != 16 || app->layout.glass || NSMaxY(panel.frame) != NSMaxY(moved))
        throw std::runtime_error("Settings native glass and top-edge anchor");
    checkSettingsPointer(app);
    checkOpacitySlider(app, fixture.path);
    click(surface, actionPoint(app->layout, Action::AlwaysOnTop));
    if (panel.level != NSNormalWindowLevel || app->model->config.alwaysOnTop ||
        loadConfigFile(fixture.path).alwaysOnTop)
        throw std::runtime_error("Settings Always on top must persist and lower the panel");
    click(surface, actionPoint(app->layout, Action::Remove));
    click(surface, actionPoint(app->layout, Action::UndoRemove));
    require(loadConfigFile(fixture.path).rows.size() == 1 && !app->model->view.undoCount,
            "native Undo restores the removed account");
    click(surface, actionPoint(app->layout, Action::Remove));
    click(surface, actionPoint(app->layout, Action::Done));
    require(!app->model->view.undoCount && app->model->view.status.empty(), "Done discards the removal banner");
    if (app->model->view.face != Face::Gadget || !app->jobs.empty() || effect.alphaValue != 0 ||
        surface.alphaValue != 1 || panel.hasShadow)
        throw std::runtime_error("Settings Done hit target and isolated work suppression");
    auto checkVisible = [&](bool visible) {
        if (panel.visible != visible || app->model->config.hidden == visible ||
            loadConfigFile(fixture.path).hidden == visible)
            throw std::runtime_error("widget visibility must match the persisted hidden setting");
    };
    clickStatus(button, NSEventTypeLeftMouseUp);
    checkVisible(false);
    clickStatus(button, NSEventTypeLeftMouseUp);
    checkVisible(true);
    for (bool visible : {true, false}) {
        clickStatus(button, NSEventTypeRightMouseUp);
        checkVisible(visible);
        if (!app->menuPanel.visible || app->menuPanel.parentWindow ||
            !NSContainsRect(button.window.screen.visibleFrame, app->menuPanel.frame)) {
            NSString* reason =
                [NSString stringWithFormat:@"status quick menu (card %d, menu %d): frame %@, work %@", visible,
                                           app->menuPanel.visible, NSStringFromRect(app->menuPanel.frame),
                                           NSStringFromRect(button.window.screen.visibleFrame)];
            throw std::runtime_error(reason.UTF8String);
        }
        click(app->menuPanel.contentView.subviews.lastObject,
              actionPoint(app->menuLayout, visible ? Action::Hide : Action::Show));
        checkVisible(!visible);
    }
    clickStatus(button, NSEventTypeRightMouseUp);
    menuView = app->menuPanel.contentView.subviews.lastObject;
    [menuView mouseDown:mouse(menuView, settingsRow, NSEventTypeLeftMouseDown)];
    auto release = mouse(menuView, settingsRow, NSEventTypeLeftMouseUp);
    escape(menuView);
    [menuView mouseUp:release];
    if (app->menuPanel.visible || !panel.visible || app->model->view.face != Face::Gadget)
        throw std::runtime_error("quick menu Escape must dismiss only the menu and discard the release");

    auto& rows = app->model->config.rows;
    rows.clear();
    for (int i = 0; i < 6; ++i) {
        rows.push_back({{ProviderKind::Codex, {}}, {}});
        rows.back().quota.email = "fixture" + std::to_string(i) + "@example.test";
        rows.back().quota.windows = {{"5h", 0, 0}, {"week", 0, 0}};
    }
    [app arrange];
    if (button.toolTip.length <= 127 || ![button.toolTip containsString:@"fixture5"] ||
        [button.toolTip componentsSeparatedByString:@"\n"].count != rows.size())
        throw std::runtime_error("status item must keep all six account summaries past the Windows size limit");
}

void checkMenuBarFlyout(bool alwaysOnTop) {
    WidgetFixture fixture;
    auto app = fixture.app;
    app->model->config.alwaysOnTop = alwaysOnTop;
    auto& quota = app->model->config.rows.front().quota;
    quota.windows = {{"Gemini 5h", 28, 0}, {"Claude Wk", 90, 0}};
    quota.fetchedEpoch = nowEpochSeconds();
    fixture.launch();
    auto button = app->statusItem.button;
    auto panel = app->cardPanel;
    const NSRect floating = panel.frame;
    const auto floatingLevel = alwaysOnTop ? NSFloatingWindowLevel : NSNormalWindowLevel;
    const auto dock = [&] {
        [app activate:{Action::ModeTaskbar, -1, {}}];
        require(loadConfigFile(fixture.path).isDocked() && !panel.visible && !button.image.isTemplate &&
                    NSEqualSizes(button.image.size, NSMakeSize(52, 22)),
                "docking replaces the status symbol with quota");
        NSImage* strip = button.image;
        [app updateStatusItem];
        require(button.image == strip, "unchanged quota reuses the Retina strip");
        for (const auto* theme : {"light", "dark", "auto"}) {
            app->model->config.theme = theme;
            [app updateStatusItem];
            require(button.image == strip, "forcing an app theme cannot recolor the system status item");
        }
        NSAppearance* original = button.appearance;
        button.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
        [app updateStatusItem];
        NSImage* lightStrip = button.image;
        button.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        [app updateStatusItem];
        require(button.image != lightStrip, "the button appearance determines the Retina strip palette");
        button.appearance = original;
        quota.fetchedEpoch = nowEpochSeconds() - 901;
        [app updateStatusItem];
        require(NSEqualSizes(button.image.size, NSMakeSize(58, 22)),
                "stale strip reserves six points for the status dot");
        quota.fetchedEpoch = nowEpochSeconds();
        [app updateStatusItem];
        require(NSEqualSizes(button.image.size, NSMakeSize(52, 22)), "fresh quota removes the status dot");
        strip = button.image;
        auto& used = quota.windows.front().usedPercent;
        const auto previous = used;
        used = 100;
        [app updateStatusItem];
        require(button.image != strip, "changed quota replaces the Retina strip");
        used = previous;
        [app updateStatusItem];
        const auto buttonRect = [&] {
            NSWindow* window = button.window;
            return window ? [window convertRectToScreen:[button convertRect:button.bounds toView:nil]]
                          : NSZeroRect;
        };
        const auto settled = [&] {
            NSScreen* screen = button.window.screen;
            if (NSWidth(button.bounds) < button.image.size.width || !screen) return false;
            const NSRect rect = buttonRect(), screenFrame = screen.frame;
            return NSIntersectsRect(rect, screenFrame) && NSMinY(rect) >= NSMinY(screenFrame);
        };
        NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:5];
        while (!settled() && deadline.timeIntervalSinceNow > 0)
            [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        if (!settled()) {
            NSScreen* screen = button.window.screen;
            NSString* reason =
                [NSString stringWithFormat:@"status button did not settle (width %g): button %@, screen %@",
                                           NSWidth(button.bounds), NSStringFromRect(buttonRect()),
                                           screen ? NSStringFromRect(screen.frame) : @"<none>"];
            throw std::runtime_error(reason.UTF8String);
        }
    };
    dock();
    clickStatus(button, NSEventTypeLeftMouseUp);
    const NSRect anchor = [button.window convertRectToScreen:[button convertRect:button.bounds toView:nil]];
    const NSRect work = button.window.screen.visibleFrame;
    const auto x =
        std::clamp(NSMidX(anchor) - NSWidth(panel.frame) / 2, NSMinX(work), NSMaxX(work) - NSWidth(panel.frame));
    const auto y = std::min(NSMaxY(work), NSMinY(anchor)) - 6;
    const bool positioned = std::abs(NSMinX(panel.frame) - x) <= 1 && std::abs(NSMaxY(panel.frame) - y) <= 1 &&
                            NSContainsRect(work, panel.frame);
    if (!panel.visible || !app->model->view.barFlyout || app->layout.width != normalCardWidth ||
        panel.level != NSStatusWindowLevel || !positioned) {
        NSString* reason = [NSString stringWithFormat:@"status click anchors the full card below the button "
                                                      @"(visible %d, barFlyout %d, width %g, level %ld): "
                                                      @"frame %@, anchor %@, work %@",
                                                      panel.visible, app->model->view.barFlyout, app->layout.width,
                                                      (long)panel.level, NSStringFromRect(panel.frame),
                                                      NSStringFromRect(anchor), NSStringFromRect(work)];
        throw std::runtime_error(reason.UTF8String);
    }
    for (const auto point : {NSMakePoint(25, 26), actionPoint(app->layout, Action::Detail)}) {
        require(app->layout.togglesOnDoubleClick(point.x, point.y, Face::Gadget),
                "double-click fixture must hit the card");
        click(app->card, point, 2);
        require(panel.visible && app->model->view.barFlyout && app->model->config.style == DisplayStyle::Taskbar,
                "double-click inside the flyout must not undock it");
    }
    [NSWorkspace.sharedWorkspace.notificationCenter postNotificationName:NSWorkspaceDidWakeNotification
                                                                  object:nil];
    require(panel.visible && panel.level == NSStatusWindowLevel, "wake must retain the anchored flyout level");
    click(app->card, actionPoint(app->layout, Action::Freshness));
    require(app->statusPanel.visible, "flyout has visible sync feedback before Escape");
    escape(app->card);
    require(!panel.visible && !app->model->view.barFlyout && !app->statusPanel.visible,
            "Escape dismisses the anchored card and its status");
    [app activate:{Action::Settings, -1, {}}];
    require(panel.visible && panel.level == NSStatusWindowLevel && app->model->view.face == Face::Settings,
            "Settings opens at the anchored level while docked");
    [app applicationDidResignActive:[NSNotification notificationWithName:NSApplicationDidResignActiveNotification
                                                                  object:NSApp]];
    require(!panel.visible && !button.image.isTemplate, "resigning active closes Settings without undocking");
    [app activate:{Action::ModeNormal, -1, {}}];
    require(panel.visible && panel.level == floatingLevel && NSEqualRects(panel.frame, floating) &&
                button.image.isTemplate,
            "Float restores the original window level, desktop frame and monochrome symbol");
    dock();
    clickStatus(button, NSEventTypeLeftMouseUp);
    const auto row = actionPoint(app->layout, Action::Detail);
    [app->card mouseDown:mouse(app->card, row, NSEventTypeLeftMouseDown)];
    [app->card mouseDragged:mouse(app->card, NSMakePoint(row.x, row.y + 48), NSEventTypeLeftMouseDragged)];
    const auto drop = panel.frame;
    [app->card mouseUp:mouse(app->card, row, NSEventTypeLeftMouseUp)];
    const auto saved = loadConfigFile(fixture.path);
    require(saved.style == DisplayStyle::Normal && saved.left == NSMinX(drop) &&
                saved.top == NSMaxY(NSScreen.screens.firstObject.frame) - NSMaxY(drop) &&
                NSEqualRects(drop, panel.frame) && panel.level == floatingLevel && button.image.isTemplate,
            "drag detaches at the drop point and restores the floating level");
    app->model->config.rows.clear();
    [app activate:{Action::ModeTaskbar, -1, {}}];
    require(button.image.isTemplate && !panel.visible, "zero accounts still leave a usable square status item");
}

void checkWidgetStartup() {
    for (bool noTray : {false, true}) {
        WidgetFixture fixture(noTray, true);
        auto app = fixture.app;
        auto& config = app->model->config;
        config.launchAtStartup = config.hidden = true;
        config.alwaysOnTop = false;
        const auto primary = NSScreen.screens.firstObject;
        const NSPoint stored = NSMakePoint(NSMinX(primary.visibleFrame) + 24, NSMaxY(primary.visibleFrame) - 38);
        config.left = noTray ? stored.x : -100000;
        config.top = noTray ? NSMaxY(primary.frame) - stored.y : -100000;
        fixture.launch();
        if (noTray) {
            if (app->statusItem || !app->cardPanel.visible)
                throw std::runtime_error("no-tray widget must start visible");
            if (NSMinX(app->cardPanel.frame) != stored.x || NSMaxY(app->cardPanel.frame) != stored.y)
                throw std::runtime_error("startup must restore saved top-down coordinates");
        } else {
            if (!app->statusItem || app->cardPanel.visible)
                throw std::runtime_error("login startup must honor hidden");
            clickStatus(app->statusItem.button, NSEventTypeLeftMouseUp);
        }
        if (!app->cardPanel.visible || app->cardPanel.level != NSNormalWindowLevel ||
            !NSContainsRect(app->cardPanel.screen.visibleFrame, app->cardPanel.frame))
            throw std::runtime_error("startup must restore the panel level and keep the widget on screen");
    }
}

void checkCardRecovery() {
    for (bool alwaysOnTop : {false, true}) {
        WidgetFixture fixture(true);
        auto app = fixture.app;
        app->model->config.alwaysOnTop = alwaysOnTop;
        fixture.launch();
        NSPanel* panel = app->cardPanel;
        const auto expectedLevel = alwaysOnTop ? NSFloatingWindowLevel : NSNormalWindowLevel;
        for (bool wake : {false, true}) {
            NSNotificationCenter* center =
                wake ? NSWorkspace.sharedWorkspace.notificationCenter : NSNotificationCenter.defaultCenter;
            NSNotificationName name =
                wake ? NSWorkspaceDidWakeNotification : NSApplicationDidChangeScreenParametersNotification;
            [panel setFrameOrigin:NSMakePoint(wake ? -100000 : 100000, 100000)];
            panel.level = NSNormalWindowLevel;
            NSWindow* key = NSApp.keyWindow;
            [center postNotificationName:name object:nil];
            if (!panel.visible || !panel.screen || !NSContainsRect(panel.screen.visibleFrame, panel.frame) ||
                panel.level != expectedLevel || NSApp.keyWindow != key)
                throw std::runtime_error(
                    "screen and wake recovery must restore placement and level without taking focus");

            [panel orderOut:nil];
            panel.level = NSNormalWindowLevel;
            key = NSApp.keyWindow;
            [center postNotificationName:name object:nil];
            if (panel.visible || panel.level != expectedLevel || NSApp.keyWindow != key)
                throw std::runtime_error(
                    "screen and wake recovery must restore the level without showing a hidden card");
            [app setCardVisible:YES];
        }
    }
}

void checkResetMenu() {
    WidgetFixture fixture(true);
    fixture.launch();
    auto app = fixture.app;
    auto& rows = app->model->config.rows;
    rows = {{{ProviderKind::Codex, L"acct_other"}, {}}, {{ProviderKind::Codex, L"acct_fixture"}, {}}};
    auto& target = rows.back();
    target.quota.savedResets = 2;
    target.quota.email = "second@example.test";
    auto card = (NSView*)app->card;
    for (bool compact : {false, true}) {
        app->model->config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        bool above = false;
        const auto checkPillClearance = [&] {
            if (!compact) return;
            const NSRect pill = app->cardPanel.frame, menu = app->menuPanel.frame;
            const CGFloat gap = above ? NSMinY(menu) - NSMaxY(pill) : NSMinY(pill) - NSMaxY(menu);
            if (NSHeight(pill) != 30 || gap != 6 || !NSContainsRect(app->cardPanel.screen.visibleFrame, menu))
                throw std::runtime_error("Compact menus must stay six points clear of the pill on screen");
        };
        const auto open = [&] {
            [app arrange];
            const NSPoint point = compact ? NSMakePoint(70, 20) : NSMakePoint(25, 140);
            if (compact)
                [card mouseDown:mouse(card, point, NSEventTypeLeftMouseDown, 1, NSEventModifierFlagControl)];
            else
                [card rightMouseDown:mouse(card, point, NSEventTypeRightMouseDown)];
            if (!app->menuPanel.visible || app->model->selectedResetRow() != &target)
                throw std::runtime_error("right-click and Control-click must target the second Codex row");
            checkPillClearance();
            return app->menuPanel.contentView.subviews.lastObject;
        };
        const auto checkDisabled = [&](std::wstring_view label) {
            auto menu = open();
            const auto& layout = app->menuLayout;
            if (layout.hit(20, 20).index != -1 || std::ranges::none_of(layout.items, [&](const Item& i) {
                    return i.text == label && i.ink == Ink::SecondaryText;
                }))
                throw std::runtime_error("disabled reset must show its reason and have no hit target");
            click(menu, NSMakePoint(20, 20));
            if (!app->menuPanel.visible || !app->jobs.empty())
                throw std::runtime_error("clicking a disabled saved reset must leave the menu open");
            escape(menu);
        };
        target.quota.windows.clear();
        checkDisabled(L"Unavailable (2)");
        target.quota.windows = {{"5h", 0, 0}, {"Week", 0, 0}};
        checkDisabled(L"At 100% (2)");
        target.quota.windows.back().usedPercent = 82;
        app->model->view.resetting = target.account;
        checkDisabled(L"Refreshing… (2)");
        app->model->view.resetting.reset();
        target.quota.error = "Fixture unavailable";
        checkDisabled(L"Unavailable (2)");
        target.quota.error.clear();
        const auto confirmMenu = [&] {
            auto menu = open();
            const auto panel = app->menuPanel;
            checkMenuRows(app->menuLayout, buildWidgetContextMenu(app->model->config.style, &target));
            if (std::ranges::none_of(app->menuLayout.items,
                                     [](const Item& i) { return i.text == L"Use Reset (2)"; }))
                throw std::runtime_error("18% remaining must offer Use Reset (2)");
            click(menu, actionPoint(app->menuLayout, Action::UseReset));
            checkPillClearance();
            checkMenuRows(app->menuLayout, buildResetConfirmation(target, app->model->view.now));
            if (app->menuPanel != panel || !panel.visible || panel.contentView.subviews.lastObject != menu ||
                app->menuLayout.glass || !app->jobs.empty() ||
                std::ranges::none_of(app->menuLayout.items,
                                     [](const Item& i) { return i.text == L"Codex · second@example.test"; }))
                throw std::runtime_error("Use Reset must confirm the selected account inside the same panel");
            return menu;
        };
        const auto checkClosed = [&](std::wstring_view expected) {
            require(!app->menuPanel.visible && app->jobs.empty() && !app->model->view.resetting &&
                        target.quota.savedResets == 2 && app->model->view.status == expected &&
                        app->statusPanel.visible == !expected.empty(),
                    "dismissal or rejection closes the menu without spending a credit and only rejection shows "
                    "status");
            if (!expected.empty()) {
                [app arrange];
                require(app->statusPanel.visible, "layout preserves reset feedback until the next pointer event");
                auto status = (DrawingView*)app->statusPanel.contentView;
                require(std::ranges::any_of(
                            status->drawing->items,
                            [&](const Item& item) { return item.mark == Mark::Text && item.text == expected; }),
                        "visible reset panel shows the exact status message");
            }
            app->model->view.status.clear();
        };
        const auto checkDismissal = [&](auto dismiss) {
            dismiss(confirmMenu());
            checkClosed({});
        };
        checkDismissal([&](NSView* menu) { click(menu, actionPoint(app->menuLayout, Action::CancelReset)); });
        checkDismissal(escape);
        if (compact) {
            [app->cardPanel setFrameOrigin:NSMakePoint(NSMinX(app->cardPanel.frame),
                                                       NSMinY(app->cardPanel.screen.visibleFrame))];
            above = true;
        }
        checkDismissal(
            [&](NSView*) { [NSApp sendEvent:mouse(card, NSMakePoint(1, 1), NSEventTypeOtherMouseDown)]; });
        const auto confirmation = confirmMenu();
        click(confirmation, actionPoint(app->menuLayout, Action::ConfirmReset));
        checkClosed(L"Saved resets are unavailable in isolated mode.");
        for (const auto action : {Action::UseReset, Action::ConfirmReset}) {
            auto menu = action == Action::UseReset ? open() : confirmMenu();
            auto* fetch = app->jobs.start(FetchResult{target.account, app->model->home, false, false, {}});
            click(menu, actionPoint(app->menuLayout, action));
            const auto result = app->jobs.finish(fetch);
            require(result && app->jobs.empty() && !std::get<FetchResult>(*result).repeatManual,
                    "racing reset does not change the queued fetch or start work");
            checkClosed(L"Still refreshing — try again in a moment.");
        }
    }
}

void checkCardPixels() {
    AppConfig config;
    config.rows = {{{ProviderKind::Codex, {}}, {}}};
    config.rows.front().quota.windows = {{"Week", 0, 0}};
    constexpr int64_t now = 1000;
    View state;
    state.now = now;
    config.rows.front().quota.fetchedEpoch = now;
    require(!isQuotaStale(config.rows.front().quota, now), "opacity fixture requires fresh quota");
    constexpr PreviewPixel backdrop{182, 19, 207, 255};
    for (bool light : {false, true}) {
        state.light = light;
        state.face = Face::Gadget;
        for (bool compact : {false, true}) {
            config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
            for (int percent : {0, 50, 88, 100}) {
                config.opacity = percent;
                const auto layout = makeLayout(config, state);
                const int width = std::ceil(2 * layout.width);
                const auto clear = renderCard(layout, {});
                const auto colored = renderCard(layout, backdrop);
                const int sample = 2 * width + width / 2;
                const int alpha = clear[sample][3];
                if (std::abs(alpha - std::lround(percent * 2.55)) > 1)
                    throw std::runtime_error("card background alpha must follow the percentage");
                for (int channel = 0; channel < 3; ++channel) {
                    const auto composite = clear[sample][channel] + backdrop[channel] * (1 - alpha / 255.);
                    if (std::abs(colored[sample][channel] - composite) > 1.5)
                        throw std::runtime_error("background must composite over a colored desktop");
                }
                if (percent != 0) continue;
                for (Mark mark : {Mark::Arc, Mark::Text}) {
                    const auto item = std::ranges::find_if(layout.items, [&](const Item& i) {
                        return i.mark == mark && (mark == Mark::Arc || i.text == L"100%");
                    });
                    if (item == layout.items.end())
                        throw std::runtime_error("missing percentage or gauge fixture");
                    auto rect = item->rect;
                    if (mark == Mark::Arc) rect.h = item->size; // Top of the ring, outside the provider icon.
                    int opaque = 0;
                    for (int y = std::ceil(2 * rect.y); y < 2 * (rect.y + rect.h); ++y) {
                        for (int x = std::ceil(2 * rect.x); x < 2 * (rect.x + rect.w); ++x) {
                            const auto i = y * width + x;
                            if (clear[i][3] == 255 && clear[i] == colored[i]) ++opaque;
                        }
                    }
                    if (opaque < 5)
                        throw std::runtime_error("ring and percentage must retain opaque pixels at zero");
                }
            }
        }
        config.opacity = 0;
        state.face = Face::Settings;
        const auto settings = makeLayout(config, state);
        const int width = std::ceil(2 * settings.width);
        const int alpha = renderCard(settings, {})[2 * width + width / 2][3];
        if (std::abs(alpha - 255 * paletteColor(Ink::Glass, light).a) > 1)
            throw std::runtime_error("Settings must keep its fixed glass opacity");
    }
}
} // namespace

void macPresentationTests() {
    // Simulate utility completions reaching the main queue out of submission order.
    WorkerQueue queue;
    const AccountSpec account{ProviderKind::Codex, {}};
    auto* fetch = queue.start(FetchResult{account, {}, false, false, {}});
    auto* signIn = queue.start(AddAccountResult{account, {}, false, {}, true, false, {}});
    queue.cancelSignIn();
    const auto added = queue.finish(signIn);
    require(added && std::get<AddAccountResult>(*added).cancelled && queue.fetching(account) &&
                queue.mergeRefresh(account, true),
            "cancellation at handoff wins over a completed sign-in without losing an unrelated fetch");
    const auto fetched = queue.finish(fetch);
    require(fetched && std::get<FetchResult>(*fetched).repeatManual && queue.empty(),
            "pending automatic fetch keeps its manual follow-up across other completions");
    testMacRenderer();
    checkCardPixels();
    const AppConfig config;
    const auto settings = makeSettingsLayout(config, {});
    if (std::ranges::any_of(settings.items, [](const Item& i) { return i.text == L"Close"; }))
        throw std::runtime_error("redundant Close in macOS Settings");
    for (const auto* label : {L"Settings", L"Theme", L"Opacity", L"✓ Always on top", L"Launch at login",
                              L"✓ Auto-update", appVersionWide.data(), L"Check", L"Quit"})
        if (std::ranges::none_of(settings.items, [&](const Item& i) { return i.text == label; }))
            throw std::runtime_error("macOS Settings labels");
    for (bool compact : {false, true}) {
        const auto menu = buildTrayContextMenu(true, compact ? DisplayStyle::Compact : DisplayStyle::Normal);
        const auto popup = buildPopupMenuLayout(menu, false, 2.f, 0);
        checkMenuRows(popup, menu);
        const auto& hover = popup.items.front();
        if (hover.mark != Mark::Box || hover.radius <= 0 || !hover.rect.contains(40, 20) ||
            std::ranges::any_of(popup.items, [](const Item& i) { return i.text == L"✓"; }))
            throw std::runtime_error("quick menu hover or trailing checkmark");
        const auto status = buildStatusLayout(L"Sync failed\nNetwork offline", false, 800, 600);
        const CGRect owner = CGRectMake(compact ? -380.5 : -180, 540, 156, 40),
                     screen = CGRectMake(-800, 0, 800, 600);
        const CGRect placed{macStatusOrigin(owner, screen, {status.width, status.height}, compact),
                            {status.width, status.height}};
        if (!CGRectContainsRect(screen, placed) || CGRectIntersectsRect(placed, owner) ||
            (compact && std::abs(CGRectGetMidX(placed) - CGRectGetMidX(owner)) > 0.001))
            throw std::runtime_error("status screen placement");
    }
    checkWidgetControls();
    for (bool alwaysOnTop : {false, true})
        checkMenuBarFlyout(alwaysOnTop);
    checkWidgetStartup();
    checkCardRecovery();
    checkResetMenu();
}
} // namespace qg::test

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc == 3 && std::string_view(argv[1]) == "--render-previews") return qg::renderMacPreviews(argv[2]);
        if (argc != 1) return 2;
        [WidgetTestApplication sharedApplication];
        return qg::test::runAll();
    }
}
