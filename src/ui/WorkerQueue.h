#pragma once

#include "WorkerTask.h"
#include "platform/Handles.h"
#include <list>
#include <optional>

namespace qg {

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
    bool empty() const noexcept { return jobs.empty(); }
    void cancelSignIn() noexcept;
    void cancelAll() noexcept;
    std::optional<WorkerResult> finish(LPARAM message);

private:
    struct Job;
    static DWORD WINAPI execute(LPVOID data) noexcept;
    std::list<Job> jobs;
};

} // namespace qg
