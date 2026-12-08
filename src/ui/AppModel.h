#pragma once
#include "Layout.h"
#include "Workers.h"
#include "platform/FileSystem.h"
#include <span>

namespace qg {

// Follow-up fetches borrow accounts from the completed WorkerResult.
struct WorkerEffects {
    std::span<const AccountSpec> fetch;
    bool manual = false;
    bool cancelReorder = false;
    bool relaunch = false;
};

struct AppModel {
    explicit AppModel(AppOptions);
    AppOptions options;
    std::wstring home, cache;
    AppConfig config;
    View view;
    int64_t appDue{};

    bool saveConfigChecked();
    void saveCacheChecked();
    bool insertAccountRow(const AccountSpec&, bool* cancelReorder = nullptr);
    void removeAccountRow(int index);
    bool undoRemoveAccount();
    void clearUndoRemove(bool clearStatus = false);
    void commitAccountReorder(uint64_t now);
    std::optional<AddAccountResult> prepareAddAccount(ProviderKind);
    std::optional<AppUpdateTaskResult> prepareAppUpdate(bool manual, int64_t now);
    WorkerEffects acceptWorkerResult(WorkerResult&, int64_t now);
    const AccountRow* selectResetRow(Hit);
    const AccountRow* selectedResetRow();
    const AccountRow* confirmResetRow(bool fetching);
    std::optional<ConsumeResetTask> prepareReset(bool fetching);

    bool toggleSetting(bool&);
    bool setDisplayStyle(DisplayStyle);
    void beginOpacity(float dipX);
    bool dragOpacity(float dipX);
    void finishOpacity(bool commit);
    bool setTheme(Action, bool rollbackOnFailure);
    bool toggleStartup(bool (*setStartup)(bool), std::wstring_view failureMessage);

private:
    struct RemovedAccount { AccountRow row; size_t index{}; };
    std::optional<RemovedAccount> lastRemoved;
    std::optional<int> opacityAtPress;
    std::optional<AccountSpec> resetTarget;
    std::string resetEmail;
    std::string resetAccountId;
    std::wstring_view resetBlockedReason(const AccountRow* row, bool fetching) const;
    WorkerEffects accept(ConsumeResetTask&, int64_t);
    WorkerEffects accept(FetchResult&, int64_t now);
    WorkerEffects accept(AddAccountResult&, int64_t);
    WorkerEffects accept(DiscoverResult&, int64_t);
    WorkerEffects accept(AppUpdateTaskResult&, int64_t now);
};

} // namespace qg
