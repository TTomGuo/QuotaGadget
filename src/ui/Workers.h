// ui — Exchange typed requests and results between a native host and provider workers.
// Only the UI thread owns the queue. A worker writes its own result fields until completion.

#pragma once
#include "core/Types.h"
#include "platform/Handles.h"
#include "providers/AppUpdater.h"
#include <variant>

#ifdef _WIN32
#include <list>
#include <optional>
#endif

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

#ifdef _WIN32
// Win32 message-thread owner. List nodes stay at fixed addresses until the corresponding thread exits.
class WorkerQueue {
public:
    // LPARAM is an opaque node address. Deliver it to finish on the owning message thread.
    static constexpr UINT finishedMessage = WM_APP + 1;
    WorkerQueue();
    ~WorkerQueue();
    WorkerQueue(const WorkerQueue&) = delete;
    WorkerQueue& operator=(const WorkerQueue&) = delete;

    // Move the task into the queue before launch. Keep the target HWND available for completion delivery.
    void start(HWND window, WorkerResult task);
    bool mergeRefresh(const AccountSpec& account, bool manual);
    bool fetching() const;
    bool fetching(const AccountSpec& account) const;

    bool empty() const noexcept { return jobs.empty(); }

    // Cancellation is cooperative. Both methods leave the nodes and their handles alive until join.
    void cancelSignIn() noexcept;
    void cancelAll() noexcept;
    // Unknown addresses are ignored. Join and remove a matched node before returning its owned result.
    std::optional<WorkerResult> finish(LPARAM message);

private:
    struct Job;
    static DWORD WINAPI execute(LPVOID data) noexcept;
    std::list<Job> jobs;
};
#endif

} // namespace qg
