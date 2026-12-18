// mac — Coordinate status-item placement, panel visibility, timers and worker completions.
// AppKit and the model stay on the main thread. Screen-space origins use bottom-left points.

#import "MacApp.h"
#include "RendererMac.h"
#import <CoreServices/CoreServices.h>
#import <QuartzCore/CALayer.h>
#include "platform/System.h"
#include "platform/AppInstall.h"
#include <crt_externs.h>
#include <spawn.h>
#include <algorithm>
#include <cmath>

using namespace qg;

@implementation MacApp {
    NSVisualEffectView* cardEffect;
    int64_t nextRefresh;
}

- (void)setNeedsThemeUpdate {
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(arrange) object:nil];
    [self performSelector:@selector(arrange) withObject:nil afterDelay:0];
}

- (void)systemColorsChanged:(NSNotification*)notification {
    (void)notification;
    // A forced card appearance can stay fixed while the system status button changes.
    [self setNeedsThemeUpdate];
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    card = [GadgetView new];
    card->app = self;
    card->drawing = &layout;
    NSView* container = [NSView new];
    container.wantsLayer = YES;
    container.layer.masksToBounds = YES;
    cardEffect = visualEffect(NSZeroRect, NSVisualEffectMaterialPopover);
    [container addSubview:cardEffect];
    [container addSubview:card];
    card.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    cardEffect.autoresizingMask = card.autoresizingMask;
    cardPanel = panel(container, YES);
    cardPanel.collectionBehavior =
        NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    if (!model->options.noTray) {
        statusItem = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        NSStatusBarButton* button = statusItem.button;

        button.target = self;
        button.action = @selector(statusClick:);
        [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
    }
    [self arrange];
    // Login Items launches the app with an Apple event instead of the --startup argument.
    auto event = NSAppleEventManager.sharedAppleEventManager.currentAppleEvent;
    const bool startup =
        model->options.startup ||
        (event.eventID == kAEOpenApplication &&
         [event paramDescriptorForKeyword:keyAEPropData].enumCodeValue == keyAELaunchedAsLogInItem);
    if (!(startup && model->config.launchAtStartup && model->config.hidden && statusItem)) {
        if (model->config.hidden && !startup) {
            model->config.hidden = false;
            model->saveConfigChecked();
        }
        if (!model->config.isDocked() || !statusItem) {
            [cardPanel orderFrontRegardless];
            [cardPanel makeFirstResponder:card];
        }
    }
    if (!fileExists(model->options.config) && !model->options.isolated) [self startJob:DiscoverResult{}];
    [self refresh:NO];
    nextRefresh = nowEpochSeconds() + 300;
    auto refreshIfDue = ^(NSTimer*) {
        if (nowEpochSeconds() >= self->nextRefresh) {
            self->nextRefresh = nowEpochSeconds() + 300;
            [self refresh:NO];
        }
        [self arrange];
    };
    timer = [NSTimer scheduledTimerWithTimeInterval:5 repeats:YES block:refreshIfDue];
    [self scheduleAppUpdate];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self
                                                       selector:@selector(recoverCard:)
                                                           name:NSWorkspaceDidWakeNotification
                                                         object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(recoverCard:)
                                               name:NSApplicationDidChangeScreenParametersNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(systemColorsChanged:)
                                               name:NSSystemColorsDidChangeNotification
                                             object:nil];
}

- (void)recoverCard:(NSNotification*)notification {
    (void)notification;
    if (closing) return;
    [self arrange];
    if (model->config.alwaysOnTop && cardPanel.visible) [cardPanel orderFrontRegardless];
}

- (void)animate {
    if (animation) return;
    auto advanceFrame = ^(NSTimer* sourceTimer) {
        bool moving = self->model->view.reorder.advance(steadyMillis());
        bool spinning = self->model->view.resetting || self->model->view.signingIn ||
                        self->model->view.updatingApp || std::ranges::any_of(self->jobs, [](const auto& job) {
                            return std::holds_alternative<FetchResult>(job->result);
                        });
        self->model->view.spin = spinning ? std::fmod(self->model->view.spin + 12.f, 360.f) : 0;
        if (!moving && !spinning) {
            [sourceTimer invalidate];
            self->animation = nil;
        }
        [self arrange];
    };
    animation = [NSTimer timerWithTimeInterval:1.0 / 30 repeats:YES block:advanceFrame];
    [NSRunLoop.mainRunLoop addTimer:animation forMode:NSRunLoopCommonModes];
}

- (void)updateStatusItem {
    NSStatusBarButton* button = statusItem.button;
    if (!button) return;
    const auto& config = model->config;
    if (config.isDocked() && !config.rows.empty()) {
        const auto appearance = [button.effectiveAppearance
            bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
        View barView;
        barView.now = nowEpochSeconds();
        barView.light = [appearance isEqualToString:NSAppearanceNameAqua];
        if (statusItem.length != NSVariableStatusItemLength) statusItem.length = NSVariableStatusItemLength;
        auto strip = makeMenuBarLayout(config, barView);
        if (!lastMenuBarLayout || *lastMenuBarLayout != strip || button.image.isTemplate || !button.image) {
            button.image = renderMenuBarImage(strip);
            lastMenuBarLayout = std::move(strip);
        }
    } else if (!button.image.isTemplate) {
        lastMenuBarLayout.reset();
        statusItem.length = NSSquareStatusItemLength;
        button.image = [NSImage imageWithSystemSymbolName:@"gauge.medium" accessibilityDescription:@"QuotaGadget"];
        [button.image setTemplate:YES];
    }
    NSString* summary = stringValue(formatTraySummary(config.rows, 1024, nowEpochSeconds()));
    if (![button.toolTip isEqualToString:summary]) button.toolTip = summary;
}

- (void)dismissFlyout {
    if (!model->config.isDocked() || (!model->view.barFlyout && model->view.face != Face::Settings) ||
        model->view.signingIn || card->trackingPress)
        return;
    [self hideStatus];
    model->view.barFlyout = false;
    [self activate:{Action::Done, -1, {}}];
}

- (void)arrange {
    if (!cardPanel || closing) return;
    auto& state = model->view;
    const auto& config = model->config;
    [self updateStatusItem];
    const bool docked = config.isDocked() && statusItem;
    const bool anchored = docked && (state.barFlyout || state.face == Face::Settings);
    cardPanel.level =
        anchored ? NSStatusWindowLevel : (config.alwaysOnTop ? NSFloatingWindowLevel : NSNormalWindowLevel);
    const bool firstLayout = layout.height == 0;
    auto primary = NSScreen.screens.firstObject;
    auto screen = firstLayout ? primary : (cardPanel.screen ?: primary);
    const NSPoint currentTopLeft = NSMakePoint(NSMinX(cardPanel.frame), NSMaxY(cardPanel.frame));
    NSPoint topLeft = currentTopLeft;
    const bool movedExternally = firstLayout || !placedTopLeft || !anchorTopLeft ||
                                 std::abs(currentTopLeft.x - placedTopLeft->x) > 0.5 ||
                                 std::abs(currentTopLeft.y - placedTopLeft->y) > 0.5;
    if ((firstLayout && config.left && config.top) || (!card->moved && !movedExternally)) {
        topLeft = firstLayout ? NSMakePoint(*config.left, NSMaxY(primary.frame) - *config.top) : *anchorTopLeft;
        for (NSScreen* candidate in NSScreen.screens) {
            if (NSMouseInRect(topLeft, candidate.frame, NO)) {
                screen = candidate;
                break;
            }
        }
    }
    if (anchored && !card->moved) screen = statusItem.button.window.screen ?: screen;
    NSRect work = screen.visibleFrame;
    state.maxWidth = std::max(95., work.size.width - 32);
    state.maxHeight = std::max(94., work.size.height - 62);
    state.now = nowEpochSeconds();
    state.refreshing = std::ranges::any_of(
        jobs, [](const auto& job) { return std::holds_alternative<FetchResult>(job->result); });
    auto appearance = [NSApp.effectiveAppearance
        bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    state.light = config.lightTheme([appearance isEqualToString:NSAppearanceNameAqua]);
    // Inherit Auto so AppKit delivers effective-appearance changes to the tracked views.
    NSAppearance* appearanceForTheme =
        config.theme == "auto"
            ? nil
            : [NSAppearance appearanceNamed:state.light ? NSAppearanceNameAqua : NSAppearanceNameDarkAqua];
    if (cardPanel.appearance != appearanceForTheme) cardPanel.appearance = appearanceForTheme;
    [self refreshOverlayTheme];
    auto next = cardLayout(config, state);
    const bool changed = firstLayout || layout != next;
    if (changed) layout = std::move(next);
    cardEffect.alphaValue = state.face == Face::Settings
                                ? 1.0
                                : std::min(1.0, static_cast<double>(config.opacity) / AppConfig::defaultOpacity);
    state.scroll = layout.scroll;
    if (firstLayout && (!config.left || !config.top))
        topLeft = NSMakePoint(NSMaxX(work) - layout.width - 20, NSMaxY(work) - 20);
    if (anchored && !card->moved) {
        NSView* button = statusItem.button;
        NSWindow* window = button.window;
        [window layoutIfNeeded];
        const NSRect rect = window.screen
                                ? [window convertRectToScreen:[button convertRect:button.bounds toView:nil]]
                                : NSZeroRect;
        const NSRect screenFrame = screen.frame;
        // A parked status item can still overlap the bottom of the screen.
        if (NSIntersectsRect(rect, screenFrame) && NSMinY(rect) >= NSMinY(screenFrame))
            topLeft = NSMakePoint(NSMidX(rect) - layout.width / 2, std::min(NSMaxY(work), NSMinY(rect)) - 6);
        else
            topLeft = NSMakePoint(NSMaxX(work) - layout.width - 12, NSMaxY(work) - 6);
    }
    NSRect frame = NSMakeRect(topLeft.x, topLeft.y - layout.height, layout.width, layout.height);
    if (!card->moved) {
        frame.origin.x =
            std::clamp(frame.origin.x, NSMinX(work), std::max(NSMinX(work), NSMaxX(work) - layout.width));
        frame.origin.y =
            std::clamp(frame.origin.y, NSMinY(work), std::max(NSMinY(work), NSMaxY(work) - layout.height));
        const NSPoint clampedTopLeft = NSMakePoint(NSMinX(frame), NSMaxY(frame));
        if (movedExternally && !anchored) anchorTopLeft = clampedTopLeft;
        placedTopLeft = clampedTopLeft;
    }
    const bool resized = !NSEqualSizes(frame.size, cardPanel.frame.size);
    if (!NSEqualRects(frame, cardPanel.frame)) [cardPanel setFrame:frame display:YES];
    const BOOL shadow = state.face == Face::Settings || config.opacity > 0;
    if (resized || cardPanel.contentView.layer.cornerRadius != layout.cornerRadius ||
        cardPanel.hasShadow != shadow) {
        cardPanel.contentView.layer.cornerRadius = layout.cornerRadius;
        cardPanel.hasShadow = shadow;
        [cardPanel invalidateShadow];
    }
    if (changed || resized) card.needsDisplay = YES;
    [statusItem.button highlight:anchored];
    if (docked) {
        if (anchored && !cardPanel.visible) {
            [cardPanel orderFrontRegardless];
            [cardPanel makeKeyWindow];
            [cardPanel makeFirstResponder:card];
        } else if (!anchored && cardPanel.visible)
            [cardPanel orderOut:nil];
    }
    [self monitorClicks:anchored || menuPanel.visible];
    // Recheck hover without hideStatus. Preserve feedback across animation ticks and worker completions.
    [self updatePointerAt:NSEvent.mouseLocation];
}

- (void)setCardVisible:(BOOL)visible {
    if (model->config.isDocked() && statusItem) {
        if (visible) {
            model->view.barFlyout = true;
            [self arrange];
        } else
            [self dismissFlyout];
        return;
    }
    const bool hidden = !visible;
    if (hidden && card->pressed.action == Action::SetOpacity) model->finishOpacity(false);
    if (statusItem && model->config.hidden != hidden) {
        model->config.hidden = hidden;
        model->saveConfigChecked();
    }
    if (visible) {
        [self arrange];
        [cardPanel orderFrontRegardless];
        [cardPanel makeFirstResponder:card];
        return;
    }
    model->view.reorder.clear();
    if (card->moved) [cardPanel setFrameOrigin:card->originAtPress];
    card->trackingPress = false;
    card->moved = false;
    card->pressed = {};
    card.toolTip = nil;
    model->view.setPointer({});
    model->view.manualUpdateFeedback = false;
    [self hideQuickMenu];
    [self hideStatus];
    [cardPanel orderOut:nil];
    if (!statusItem) [NSApp terminate:nil];
}

- (void)statusClick:(id)sender {
    (void)sender;
    NSEvent* event = NSApp.currentEvent;
    if (event.type == NSEventTypeRightMouseUp || (event.modifierFlags & NSEventModifierFlagControl)) {
        [self quickMenu:event inView:statusItem.button];
    } else
        [self setCardVisible:!cardPanel.visible];
}

- (void)applicationDidResignActive:(NSNotification*)notification {
    (void)notification;
    [self hideStatus];
    [self hideQuickMenu];
    [self dismissFlyout];
}

- (void)activate:(Hit)hit {
    switch (hit.action) {
    case Action::UseReset:
        [self showResetConfirmation];
        return;
    case Action::ConfirmReset: {
        model->view.now = nowEpochSeconds();
        if (auto task = model->prepareReset([self fetchingRow:model->selectedResetRow()]))
            [self startJob:std::move(*task)];
        else
            [self showStatus:model->view.status];
        return;
    }
    case Action::Freshness:
        [self showStatus:freshnessDetail(model->config.rows, model->view)];
        return;
    case Action::Refresh:
        [self refresh:YES];
        break;
    case Action::AddCodex:
        [self add:ProviderKind::Codex];
        break;
    case Action::AddClaude:
        [self add:ProviderKind::Claude];
        break;
    case Action::AddAntigravity:
        [self add:ProviderKind::Antigravity];
        break;
    case Action::Cancel:
        for (const auto& j : jobs)
            if (std::holds_alternative<AddAccountResult>(j->result)) j->cancel.requestStop();
        model->view.status = L"Cancelling sign-in…";
        break;
    case Action::ToggleStartup:
        model->toggleStartup(setLaunchAtStartup, L"Check Login Items in System Settings.");
        break;
    case Action::UpdateApp:
        [self checkAppUpdate:YES];
        break;
    case Action::Hide:
        [self setCardVisible:NO];
        return;
    case Action::Show:
        [self setCardVisible:YES];
        return;
    case Action::Quit:
        [NSApp terminate:nil];
        return;
    default: {
        const auto effects = model->applyAction(hit, statusItem != nil, true);
        if (!effects.handled) return;
        if (effects.autoUpdateEnabled.has_value()) [self scheduleAppUpdate];
        if (effects.showFloatingCard && (effects.transition || !cardPanel.visible)) {
            [self setCardVisible:YES];
            return;
        }
        break;
    }
    }
    [self arrange];
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    (void)sender;
    closing = true;
    [self hideQuickMenu];
    [timer invalidate];
    [appUpdateTimer invalidate];
    [animation invalidate];
    for (const auto& job : jobs)
        job->cancel.requestStop();
    // Defer AppKit teardown until the last main-queue completion replies to the termination request.
    return jobs.empty() ? NSTerminateNow : NSTerminateLater;
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    [self monitorClicks:NO];
    (void)notification;
    [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:self
                                                              name:NSWorkspaceDidWakeNotification
                                                            object:nil];
    [NSNotificationCenter.defaultCenter removeObserver:self
                                                  name:NSApplicationDidChangeScreenParametersNotification
                                                object:nil];
    [NSNotificationCenter.defaultCenter removeObserver:self name:NSSystemColorsDidChangeNotification object:nil];
}

- (void)fetch:(const AccountSpec&)account manual:(BOOL)manual {
    if (model->options.isolated || closing || model->view.resetting == account) return;
    for (const auto& job : jobs)
        if (mergeRefresh(job->result, account, manual)) return;
    [self startJob:FetchResult{account, model->home, static_cast<bool>(manual), false, {}}];
}

- (void)refresh:(BOOL)manual {
    for (const auto& row : model->config.rows)
        [self fetch:row.account manual:manual];
}

- (void)add:(ProviderKind)provider {
    if (auto task = model->prepareAddAccount(provider)) [self startJob:std::move(*task)];
}

- (void)scheduleAppUpdate {
    [appUpdateTimer invalidate];
    appUpdateTimer = nil;
    if (model->options.isolated || !model->config.autoUpdateApp || model->view.updatingApp) return;
    const auto delay = std::max<int64_t>(1, model->appDue - nowEpochSeconds());
    auto checkForUpdate = ^(NSTimer*) {
        [self checkAppUpdate:NO];
    };
    appUpdateTimer = [NSTimer scheduledTimerWithTimeInterval:delay repeats:NO block:checkForUpdate];
}

- (void)checkAppUpdate:(BOOL)manual {
    if (auto task = model->prepareAppUpdate(manual, nowEpochSeconds())) [self startJob:std::move(*task)];
    [self scheduleAppUpdate];
}

- (void)finish:(const std::shared_ptr<MacJob>&)job {
    std::erase(jobs, job);
    if (closing) {
        if (jobs.empty()) [NSApp replyToApplicationShouldTerminate:YES];
        return;
    }
    if (auto* add = std::get_if<AddAccountResult>(&job->result))
        add->cancelled = job->cancel.token().stop_requested();
    const auto effects = model->acceptWorkerResult(job->result, nowEpochSeconds());
    if (effects.relaunch) {
        if (model->view.face == Face::Settings && model->view.manualUpdateFeedback) {
            [self arrange];
            [cardPanel displayIfNeeded];
        }
        auto exe = wideToUtf8(joinPath(installedAppPath(), L"Contents/MacOS/QuotaGadget"));
        char* argv[]{exe.data(), nullptr};
        pid_t pid;
        posix_spawnattr_t attr;
        bool spawned = false;
        if (!posix_spawnattr_init(&attr)) {
            spawned = !posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT) &&
                      !posix_spawn(&pid, exe.c_str(), nullptr, &attr, argv, *_NSGetEnviron());
            posix_spawnattr_destroy(&attr);
        }
        if (spawned) {
            [cardPanel orderOut:nil];
            if (statusItem) [NSStatusBar.systemStatusBar removeStatusItem:statusItem];
            [NSApp terminate:nil];
            return;
        }
        model->view.appUpdateStatus = L"Updated · Reopen app";
    }
    if (std::holds_alternative<AppUpdateTaskResult>(job->result)) [self scheduleAppUpdate];
    for (const auto& account : effects.fetch)
        [self fetch:account manual:effects.manual];
    [self arrange];
    if (std::holds_alternative<ConsumeResetTask>(job->result)) [self showStatus:model->view.status];
}

- (void)startJob:(WorkerResult)work {
    // Both blocks retain the job. Only dispatch to the main queue after completing all result writes.
    auto job = std::make_shared<MacJob>(std::move(work));
    jobs.push_back(job);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        @autoreleasepool {
            try {
                executeWorkerTask(job->result, job->cancel.token());
            } catch (...) {
                // Complete with the current payload. Discovery can retain accounts found before the exception.
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            [self finish:job];
        });
    });
    [self animate];
}

@end
