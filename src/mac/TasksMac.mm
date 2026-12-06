#import "MacApp.h"
#include "platform/AppInstall.h"
#include <algorithm>
#include <crt_externs.h>
#include <spawn.h>

using namespace qg;

@implementation MacApp (Tasks)
- (void)fetch:(const AccountSpec&)account manual:(BOOL)manual {
    if (model->options.isolated || closing || model->view.resetting == account) return;
    for (const auto& job : jobs)
        if (mergeRefresh(job->result, account, manual)) return;
    [self startJob:FetchResult{account, model->home, static_cast<bool>(manual), false, {}}];
}
- (void)refresh:(BOOL)manual {
    for (const auto& row : model->config.rows) [self fetch:row.account manual:manual];
}
- (void)add:(ProviderKind)provider {
    if (auto task = model->prepareAddAccount(provider))
        [self startJob:std::move(*task)];
}
- (void)scheduleAppUpdate {
    [appUpdateTimer invalidate];
    appUpdateTimer = nil;
    if (model->options.isolated || !model->config.autoUpdateApp || model->view.updatingApp) return;
    const auto delay = std::max<int64_t>(1, model->appDue - nowEpochSeconds());
    appUpdateTimer = [NSTimer scheduledTimerWithTimeInterval:delay repeats:NO block:^(NSTimer*) {
        [self checkAppUpdate:NO];
    }];
}
- (void)checkAppUpdate:(BOOL)manual {
    if (auto task = model->prepareAppUpdate(manual, nowEpochSeconds()))
        [self startJob:std::move(*task)];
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
    for (const auto& account : effects.fetch) [self fetch:account manual:effects.manual];
    [self arrange];
    if (std::holds_alternative<ConsumeResetTask>(job->result)) [self showResetStatus];
}
- (void)startJob:(WorkerResult)work {
    auto job = std::make_shared<MacJob>(std::move(work));
    jobs.push_back(job);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        @autoreleasepool {
            try {
                executeWorkerTask(job->result, job->cancel.token());
            } catch (...) {
                // Each task's initial result represents failure.
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{ [self finish:job]; });
    });
    [self animate];
}
@end
