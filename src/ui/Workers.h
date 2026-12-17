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

struct FetchResult {
    AccountSpec account;
    std::wstring home;
    bool manual = false;
    bool repeatManual = false;
    AccountQuota quota;
};

struct AddAccountResult {
    AccountSpec account;
    std::wstring home;
    bool tryDefault = false;
    std::vector<std::pair<AccountSpec, std::string>> existing;
    bool success = false;
    bool cancelled = false;
    std::string error;
};

struct ConsumeResetTask {
    AccountSpec account;
    std::wstring home;
    std::string expectedAccountId;
    std::string error = "Could not use saved reset.";
};

struct DiscoverResult {
    std::vector<AccountSpec> found;
};

struct AppUpdateTaskResult {
    appUpdate::Result result = appUpdate::Result::Failed;
};

using WorkerResult =
    std::variant<FetchResult, AddAccountResult, DiscoverResult, AppUpdateTaskResult, ConsumeResetTask>;

void executeWorkerTask(WorkerResult&, CancelToken);
bool isFetchFor(const WorkerResult& pending, const AccountSpec& account) noexcept;
bool mergeRefresh(WorkerResult&, const AccountSpec&, bool manual);

#ifdef _WIN32
class WorkerQueue {
public:
    static constexpr UINT finishedMessage = WM_APP + 1;
    WorkerQueue();
    ~WorkerQueue();
    WorkerQueue(const WorkerQueue&) = delete;
    WorkerQueue& operator=(const WorkerQueue&) = delete;

    void start(HWND window, WorkerResult task);
    bool mergeRefresh(const AccountSpec& account, bool manual);
    bool fetching() const;
    bool fetching(const AccountSpec& account) const;

    bool empty() const noexcept { return jobs.empty(); }

    void cancelSignIn() noexcept;
    void cancelAll() noexcept;
    std::optional<WorkerResult> finish(LPARAM message);

private:
    struct Job;
    static DWORD WINAPI execute(LPVOID data) noexcept;
    std::list<Job> jobs;
};
#endif

} // namespace qg
