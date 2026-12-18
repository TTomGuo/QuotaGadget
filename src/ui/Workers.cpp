// ui — Execute provider tasks and transfer finished jobs back to their owner.
// Workers never mutate the model. Only the UI thread can move results or free a job.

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
    for (const auto& provider : providerLabels) {
        if (stop.stop_requested()) break;
        AccountSpec account{provider.kind, defaultProfileDir(provider.kind)};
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

struct WorkerQueue::Job {
    WorkerResult payload;
    CancelSource cancellation;

    explicit Job(WorkerResult&& work) : payload(std::move(work)) {}
#ifdef _WIN32
    HWND window{};
    KernelHandle thread;
    decltype(&PostMessageW) post{};
    std::atomic<bool> postFailed{};

    static DWORD WINAPI run(LPVOID data) noexcept {
        auto* job = static_cast<Job*>(data);
        execute(job);
        if (!job->post(job->window, finishedMessage, 0, reinterpret_cast<LPARAM>(job)))
            job->postFailed.store(true, std::memory_order_release);
        return 0;
    }
#endif
};

WorkerQueue::WorkerQueue() = default;

WorkerQueue::~WorkerQueue() {
    cancelAll();
#ifdef _WIN32
    // Each token borrows its node. The list and cancellation handles must outlive every worker.
    for (const auto& job : jobs)
        WaitForSingleObject(job.thread.value, INFINITE);
    if (!jobs.empty()) KillTimer(jobs.front().window, drainTimer);
#endif
}

#ifdef _WIN32
void WorkerQueue::start(HWND window, WorkerResult task, decltype(&PostMessageW) post) {
    if (!window || !post || (!jobs.empty() && jobs.front().window != window))
        fail("Invalid worker completion target");
    auto& job = jobs.emplace_back(std::move(task));
    job.window = window;
    job.post = post;
    if (jobs.size() == 1 && !SetTimer(window, drainTimer, 100, nullptr)) {
        jobs.pop_back();
        fail("Could not start the worker drain timer");
    }
    job.thread.value = CreateThread(nullptr, 0, Job::run, &job, 0, nullptr);
    if (!job.thread) {
        jobs.pop_back();
        if (jobs.empty()) KillTimer(window, drainTimer);
        fail("Could not start the worker thread");
    }
}

std::optional<WorkerResult> WorkerQueue::finishFailed() {
    for (auto job = jobs.begin(); job != jobs.end(); ++job) {
        if (job->postFailed.load(std::memory_order_acquire) &&
            WaitForSingleObject(job->thread.value, 0) == WAIT_OBJECT_0)
            return take(job);
    }
    return std::nullopt;
}
#else
WorkerQueue::Job* WorkerQueue::start(WorkerResult task) {
    return &jobs.emplace_back(std::move(task));
}
#endif

void WorkerQueue::execute(Job* job) noexcept {
    try {
        executeWorkerTask(job->payload, job->cancellation.token());
    } catch (...) {
        // Complete with the current payload. Discovery can retain accounts found before the exception.
    }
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

std::optional<WorkerResult> WorkerQueue::finish(Job* completed) {
    const auto job = std::ranges::find_if(jobs, [&](const auto& candidate) { return &candidate == completed; });
    if (job == jobs.end()) return std::nullopt;
#ifdef _WIN32
    // Posting may precede thread exit. The wait publishes all result writes before move and destruction.
    WaitForSingleObject(job->thread.value, INFINITE);
#endif
    return take(job);
}

std::optional<WorkerResult> WorkerQueue::take(std::list<Job>::iterator job) {
#ifdef _WIN32
    if (jobs.size() == 1) KillTimer(job->window, drainTimer);
#endif
    if (auto* add = std::get_if<AddAccountResult>(&job->payload))
        add->cancelled = job->cancellation.token().stop_requested();
    std::optional<WorkerResult> result(std::in_place, std::move(job->payload));
    jobs.erase(job);
    return result;
}

} // namespace qg
