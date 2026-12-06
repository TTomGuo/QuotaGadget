#include "WorkerQueue.h"
#include <algorithm>

namespace qg {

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
    for (const auto& job : jobs) WaitForSingleObject(job.thread.value, INFINITE);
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
        // Default results carry an unsuccessful status for every task.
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
    return std::any_of(jobs.begin(), jobs.end(),
                       [](const auto& job) { return std::holds_alternative<FetchResult>(job.payload); });
}

void WorkerQueue::cancelSignIn() noexcept {
    for (auto& job : jobs) {
        if (std::holds_alternative<AddAccountResult>(job.payload)) job.cancellation.requestStop();
    }
}

void WorkerQueue::cancelAll() noexcept {
    for (auto& job : jobs) job.cancellation.requestStop();
}

std::optional<WorkerResult> WorkerQueue::finish(LPARAM message) {
    const auto job = std::find_if(jobs.begin(), jobs.end(), [&](const auto& candidate) {
        return &candidate == reinterpret_cast<Job*>(message);
    });
    if (job == jobs.end()) return std::nullopt;
    WaitForSingleObject(job->thread.value, INFINITE);
    if (auto* add = std::get_if<AddAccountResult>(&job->payload))
        add->cancelled = job->cancellation.token().stop_requested();
    std::optional<WorkerResult> result(std::in_place, std::move(job->payload));
    jobs.erase(job);
    return result;
}

} // namespace qg
