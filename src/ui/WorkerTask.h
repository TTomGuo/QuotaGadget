#pragma once
#include "core/Types.h"
#include "providers/AppUpdater.h"
#include <variant>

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

using WorkerResult = std::variant<FetchResult, AddAccountResult, DiscoverResult, AppUpdateTaskResult, ConsumeResetTask>;

void executeWorkerTask(WorkerResult&, CancelToken);
bool mergeRefresh(WorkerResult&, const AccountSpec&, bool manual);

} // namespace qg
