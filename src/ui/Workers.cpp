// ui — Execute provider tasks and transfer finished Win32 jobs back to their owner.
// Workers never mutate the model. The message thread joins before it moves results or frees a job.

#include "Workers.h"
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
        return !email.empty() && std::ranges::any_of(task.existing, [&](const auto& entry) {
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

bool isFetchFor(const WorkerResult& pending, const AccountSpec& account) noexcept {
    const auto* fetch = std::get_if<FetchResult>(&pending);
    return fetch && fetch->account == account;
}

bool mergeRefresh(WorkerResult& pending, const AccountSpec& account, bool manual) {
    if (!isFetchFor(pending, account)) return false;
    if (manual) {
        auto& fetch = std::get<FetchResult>(pending);
        if (!fetch.manual) fetch.repeatManual = true;
    }
    return true;
}

#ifdef _WIN32
struct WorkerQueue::Job {
    HWND window;
    WorkerResult payload;
    CancelSource cancellation;
    KernelHandle thread;

    Job(HWND target, WorkerResult&& work) : window(target), payload(std::move(work)) {}
};

WorkerQueue::WorkerQueue() = default;

WorkerQueue::~WorkerQueue() {
    cancelAll();
    // Each token borrows its node. The list and cancellation handles must outlive every worker.
    for (const auto& job : jobs)
        WaitForSingleObject(job.thread.value, INFINITE);
}

void WorkerQueue::start(HWND window, WorkerResult task) {
    auto& job = jobs.emplace_back(window, std::move(task));
    job.thread.value = CreateThread(nullptr, 0, execute, &job, 0, nullptr);
    if (!job.thread) {
        jobs.pop_back();
        fail("Could not start the worker thread");
    }
}

DWORD WINAPI WorkerQueue::execute(LPVOID data) noexcept {
    auto& job = *static_cast<Job*>(data);
    const auto stop = job.cancellation.token();
    try {
        executeWorkerTask(job.payload, stop);
    } catch (...) {
        // Complete with the current payload. Discovery can retain accounts found before the exception.
    }
    PostMessageW(job.window, finishedMessage, 0, reinterpret_cast<LPARAM>(&job));
    return 0;
}

bool WorkerQueue::mergeRefresh(const AccountSpec& account, bool manual) {
    for (auto& job : jobs)
        if (qg::mergeRefresh(job.payload, account, manual)) return true;
    return false;
}

bool WorkerQueue::fetching() const {
    return std::ranges::any_of(jobs,
                               [](const auto& job) { return std::holds_alternative<FetchResult>(job.payload); });
}

bool WorkerQueue::fetching(const AccountSpec& account) const {
    return std::ranges::any_of(jobs, [&](const auto& job) { return isFetchFor(job.payload, account); });
}

void WorkerQueue::cancelSignIn() noexcept {
    for (auto& job : jobs) {
        if (std::holds_alternative<AddAccountResult>(job.payload)) job.cancellation.requestStop();
    }
}

void WorkerQueue::cancelAll() noexcept {
    for (auto& job : jobs)
        job.cancellation.requestStop();
}

std::optional<WorkerResult> WorkerQueue::finish(LPARAM message) {
    const auto job = std::ranges::find_if(
        jobs, [&](const auto& candidate) { return &candidate == reinterpret_cast<Job*>(message); });
    if (job == jobs.end()) return std::nullopt;
    // Posting may precede thread exit. The wait publishes all result writes before move and destruction.
    WaitForSingleObject(job->thread.value, INFINITE);
    if (auto* add = std::get_if<AddAccountResult>(&job->payload))
        add->cancelled = job->cancellation.token().stop_requested();
    std::optional<WorkerResult> result(std::in_place, std::move(job->payload));
    jobs.erase(job);
    return result;
}
#endif

} // namespace qg
