#include "WorkerTask.h"
#include "providers/ProviderCommon.h"
#include <algorithm>

namespace qg {
namespace {

void executeTask(FetchResult& task, CancelToken stop) {
    task.quota = fetchQuota(task.account, task.home, task.manual, stop);
}

void executeTask(ConsumeResetTask& task, CancelToken stop) {
    task.error = consumeCodexReset(task.account, task.home, task.expectedAccountId, stop);
}

void executeTask(AddAccountResult& task, CancelToken stop) {
    const auto kind = task.account.provider;
    if (kind != ProviderKind::Codex) {
        task.success = canImport(task.account, stop);
        if (task.success || stop.stop_requested()) return;
        if (kind == ProviderKind::Claude)
            task.error = "Open Claude Desktop to add Claude.";
        else if (provider::findProviderCli(kind).empty())
            task.error = "Open Antigravity Desktop or install agy.";
        else
            task.success = login(task.account, task.home, stop);
        return;
    }
    const auto duplicate = [&](const AccountSpec& account) {
        if (task.existing.empty()) return false;
        const auto email = localEmail(account, task.home);
        return !email.empty() && std::any_of(task.existing.begin(), task.existing.end(), [&](const auto& entry) {
            const auto current = localEmail(entry.first, task.home);
            return sameAccountEmail(current.empty() ? entry.second : current, email);
        });
    };
    if (task.tryDefault && canImport(task.account, stop) && !duplicate(task.account)) {
        task.success = !stop.stop_requested();
        return;
    }
    if (stop.stop_requested()) return;
    task.account.profileDir = joinPath(joinPath(task.home, L"profiles"), randomPathId());
    task.success = login(task.account, task.home, stop);
    if (task.success && duplicate(task.account)) {
        task.success = false;
        task.error = "This account is already shown.";
    }
}

void executeTask(DiscoverResult& task, CancelToken stop) {
    for (const auto provider : {ProviderKind::Codex, ProviderKind::Claude, ProviderKind::Antigravity}) {
        if (stop.stop_requested()) break;
        AccountSpec account{provider, defaultProfileDir(provider)};
        if (canImport(account, stop)) task.found.push_back(std::move(account));
    }
}

void executeTask(AppUpdateTaskResult& task, CancelToken stop) {
    task.result = appUpdate::run(stop);
}

} // namespace

void executeWorkerTask(WorkerResult& result, CancelToken stop) {
    std::visit([&](auto& task) { executeTask(task, stop); }, result);
}

} // namespace qg
