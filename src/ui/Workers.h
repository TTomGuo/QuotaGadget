// ui — Exchange typed requests and results between a native host and provider workers.
// Only the UI thread owns the queue. A worker writes its own result fields until completion.

#pragma once
#include "core/Types.h"
#include "platform/Handles.h"
#include "providers/AppUpdater.h"
#include <list>
#include <optional>
#include <variant>

namespace qg {

// account, home and manual stay immutable in flight. Only the UI sets repeatManual. Only the worker writes quota.
struct FetchResult {
    AccountSpec account;
    std::wstring home;
    bool manual = false;
    bool repeatManual = false;
    AccountQuota quota;
};

// Snapshot existing identities for duplicate checks. Cancellation at handoff overrides a late success.
struct AddAccountResult {
    AccountSpec account;
    std::wstring home;
    bool tryDefault = false;
    std::vector<std::pair<AccountSpec, std::string>> existing;
    bool success = false;
    bool cancelled = false;
    std::string error;
};

// expectedAccountId must match the live CLI account. Empty error requests a refresh after redemption.
struct ConsumeResetTask {
    AccountSpec account;
    std::wstring home;
    std::string expectedAccountId;
    std::string error = "Could not use saved reset.";
};

// Candidate default profiles only. The UI reconciles duplicates and persists accepted rows.
struct DiscoverResult {
    std::vector<AccountSpec> found;
};

// Failure is the safe result if the worker exits before completing its check.
struct AppUpdateTaskResult {
    appUpdate::Result result = appUpdate::Result::Failed;
};

// The variant owns all inputs and outputs. Its active alternative stays fixed from dispatch through join.
using WorkerResult =
    std::variant<FetchResult, AddAccountResult, DiscoverResult, AppUpdateTaskResult, ConsumeResetTask>;

// Blocking worker entry. The host retains the cancellation source until the call has returned.
void executeWorkerTask(WorkerResult&, CancelToken);
// UI queries inspect only the stable variant tag and immutable request fields during execution.
bool isFetchFor(const WorkerResult& pending, const AccountSpec& account) noexcept;
// Coalesce by account. A manual request during an automatic fetch schedules one manual follow-up.
bool mergeRefresh(WorkerResult&, const AccountSpec&, bool manual);

// UI-thread owner. A node stays at a fixed address until its native completion reaches finish.
class WorkerQueue {
public:
    struct Job;
    WorkerQueue();
    ~WorkerQueue();
    WorkerQueue(const WorkerQueue&) = delete;
    WorkerQueue& operator=(const WorkerQueue&) = delete;

#ifdef _WIN32
    // One UI-owned HWND per queue. Keep it and its drain timer alive through the last completion.
    static constexpr UINT finishedMessage = WM_APP + 1;
    static constexpr UINT_PTR drainTimer = 6;
    void start(HWND window, WorkerResult task, decltype(&PostMessageW) post = PostMessageW);
    // A successful post reserves its node for that message, even after the thread exits.
    std::optional<WorkerResult> finishFailed();
#else
    // Both dispatch blocks retain the owner. Schedule finish on the main queue after execute returns.
    Job* start(WorkerResult task);
#endif
    static void execute(Job*) noexcept;
    std::optional<WorkerResult> finish(Job* completed);

    bool mergeRefresh(const AccountSpec& account, bool manual);
    bool fetching() const;
    bool fetching(const AccountSpec& account) const;

    bool empty() const noexcept { return jobs.empty(); }

    // Cancellation is cooperative. Both methods leave the nodes and their handles alive until join.
    void cancelSignIn() noexcept;
    void cancelAll() noexcept;

private:
    std::list<Job> jobs;
    std::optional<WorkerResult> take(std::list<Job>::iterator job);
};

} // namespace qg
