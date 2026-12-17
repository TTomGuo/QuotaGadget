// ui — Define the persistent and transient state shared by both native hosts.
// UI thread only. Apply actions and completed worker values here before requesting a new layout.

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

// Apply native side effects only after a shared action commits. An unhandled action belongs to the host.
struct ActionEffects {
    bool handled = false;
    bool transition = false; // A display-mode selection succeeded, even if the style was already active.
    bool themeChanged = false;
    bool alwaysOnTopChanged = false;
    std::optional<bool> autoUpdateEnabled; // Reschedule on enable, cancel the timer on disable.
    bool cancelReorder = false;
    bool showFloatingCard = false;
};

// Owns row storage and transient interaction state. Row pointers expire on insertion, removal or reorder.
struct AppModel {
    explicit AppModel(AppOptions);
    AppOptions options;
    std::wstring home, cache;
    AppConfig config;
    View view;
    // Unix seconds for the next automatic check. Manual requests may bypass this deadline.
    int64_t appDue{};

    // Report write failures in view.status. Config and cache have independent replacement points.
    bool saveConfigChecked();
    void saveCacheChecked();
    // Structural edits cancel row motion. A failed settings save restores the prior membership and order.
    bool insertAccountRow(const AccountSpec&, bool* cancelReorder = nullptr);
    // Only committed removals enter Undo. applyAction clears the stack on Done or an accepted mode command.
    void removeAccountRow(int index);
    // Restore the newest removal to its old index, clamped to the current end.
    bool undoRemoveAccount();
    bool moveAccount(int from, int to);
    // Settle the drag against the persisted order. now is monotonic milliseconds.
    void commitAccountReorder(uint64_t now);
    // A returned task reserves the corresponding busy flag until completion. Isolation blocks both jobs.
    std::optional<AddAccountResult> prepareAddAccount(ProviderKind);
    std::optional<AppUpdateTaskResult> prepareAppUpdate(bool manual, int64_t now);
    // May move values out of the joined task. Consume effects before destroying it. now is Unix seconds.
    WorkerEffects acceptWorkerResult(WorkerResult&, int64_t now);
    // Snapshot identity from a Gadget detail hit. The selected row must still match account, email and live ID.
    const AccountRow* selectResetRow(Hit);
    const AccountRow* selectedResetRow();
    // Both menu stages recheck eligibility and competing fetches. A failed check invalidates the selection.
    const AccountRow* confirmResetRow(bool fetching);
    // Consume the selection once. Only a non-isolated host can submit the returned task.
    std::optional<ConsumeResetTask> prepareReset(bool fetching);

    // Restore the previous preference on persistence failure.
    bool toggleSetting(bool&);
    // Dragging a docked card out calls this directly and preserves the removal stack.
    bool setDisplayStyle(DisplayStyle);
    // Capture the committed value once. Preview in Settings-local DIPs until release or cancellation.
    void beginOpacity(float dipX);
    bool dragOpacity(float dipX);
    // Cancellation and a failed write both restore the value at press.
    void finishOpacity(bool commit);
    // The host supplies dock availability and whether an unsaved theme may remain visible this session.
    ActionEffects applyAction(Hit, bool canDock, bool rollbackThemeOnFailure);
    // Apply the OS change first and attempt to undo it if persistence fails. Isolation skips OS registration.
    bool toggleStartup(bool (*setStartup)(bool), std::wstring_view failureMessage);

private:
    struct RemovedAccount {
        AccountRow row;
        size_t index{};
    };

    std::vector<RemovedAccount> removedRows;
    void updateUndoStatus();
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
