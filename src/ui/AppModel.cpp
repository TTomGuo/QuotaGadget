// ui — Commit account, preference and reset transitions and report platform effects.
// UI thread only. Input positions are DIPs. Wall-clock seconds and animation milliseconds never mix.

#include "AppModel.h"
#include "core/Types.h"
#include "providers/ProviderCommon.h"
#include <algorithm>
#include <utility>

namespace qg {

AppModel::AppModel(AppOptions opt)
    : options(std::move(opt)), home(parentPath(options.config)), cache(joinPath(home, L"cache.json")),
      config(loadConfigFile(options.config)),
      appDue(appUpdate::initialDue(nowEpochSeconds(), config.lastAppUpdateUtc, config.appUpdateRetryUtc)) {
    loadCacheFile(cache, config);
    view.appUpdateAvailable = !options.isolated;
}

bool AppModel::saveConfigChecked() {
    // An unrelated settings write during a drag must persist the committed opacity.
    const int liveOpacity = config.opacity;
    config.opacity = opacityAtPress.value_or(liveOpacity);
    bool saved = false;
    try {
        saveConfigFile(options.config, config);
        saved = true;
    } catch (...) {
        view.status = L"Could not save settings. Check folder permissions.";
    }
    config.opacity = liveOpacity;
    return saved;
}

void AppModel::beginOpacity(float dipX) {
    if (!opacityAtPress) opacityAtPress = config.opacity;
    dragOpacity(dipX);
}

bool AppModel::dragOpacity(float dipX) {
    const int next = opacityFromSliderDip(dipX);
    if (!opacityAtPress || next == config.opacity) return false;
    config.opacity = next;
    return true;
}

void AppModel::finishOpacity(bool commit) {
    if (!opacityAtPress) return;
    const int original = *opacityAtPress;
    opacityAtPress.reset();
    if (!commit || !saveConfigChecked()) config.opacity = original;
}

void AppModel::saveCacheChecked() {
    try {
        saveCacheFile(cache, config);
    } catch (...) {
        view.status = L"Could not save the latest quotas.";
    }
}

bool AppModel::insertAccountRow(const AccountSpec& account, bool* cancelReorder) {
    if (config.findAccount(account) != config.rows.end()) return false;
    if (cancelReorder) *cancelReorder = true;
    view.reorder.clear();
    config.rows.push_back({account, {}});
    if (saveConfigChecked()) {
        if (std::erase_if(removedRows, [&](const auto& entry) { return entry.row.account == account; }))
            updateUndoStatus();
        return true;
    }
    config.rows.pop_back();
    return false;
}

void AppModel::removeAccountRow(int index) {
    if (index < 0 || static_cast<size_t>(index) >= config.rows.size()) return;
    view.reorder.clear();
    auto& rows = config.rows;
    auto removed = std::move(rows[index]);
    auto next = rows.erase(rows.begin() + index);
    if (!saveConfigChecked()) {
        rows.insert(next, std::move(removed));
        return;
    }
    removedRows.push_back({std::move(removed), static_cast<size_t>(index)});
    updateUndoStatus();
    saveCacheChecked();
}

void AppModel::updateUndoStatus() {
    view.undoCount = removedRows.size();
    view.status.clear();
    if (!removedRows.empty()) {
        const auto& row = removedRows.back().row;
        const auto email = quotaEmail(row.quota.email);
        view.status = L"Removed " +
                      utf8ToWide(email.empty() ? providerLabel(row.account.provider).name
                                               : email.substr(0, email.find('@'))) +
                      L".";
    }
}

bool AppModel::undoRemoveAccount() {
    if (removedRows.empty()) return false;
    auto& rows = config.rows;
    const auto& entry = removedRows.back();
    const auto restored = rows.insert(rows.begin() + std::min(entry.index, rows.size()), entry.row);
    view.reorder.clear();
    if (!saveConfigChecked()) {
        rows.erase(restored);
        return false;
    }
    removedRows.pop_back();
    updateUndoStatus();
    saveCacheChecked();
    return true;
}

bool AppModel::moveAccount(int from, int to) {
    const int count = static_cast<int>(config.rows.size());
    if (from < 0 || to < 0 || from >= count || to >= count) return false;
    if (from == to) return true;
    ReorderState::moveToSlot(config.rows, from, to);
    if (saveConfigChecked()) return true;
    ReorderState::moveToSlot(config.rows, to, from);
    return false;
}

void AppModel::commitAccountReorder(uint64_t now) {
    auto& drag = view.reorder;
    if (!drag.dragging()) return;
    int from = drag.lifted(), to = drag.target();
    drag.finish(moveAccount(from, to), now);
}

std::optional<AddAccountResult> AppModel::prepareAddAccount(ProviderKind provider) {
    if (view.signingIn) return {};
    AccountSpec local{provider, defaultProfileDir(provider)};
    if (provider != ProviderKind::Codex && config.hasProvider(provider)) return {};
    if (options.isolated) {
        view.status = L"Sign-in is unavailable in isolated mode.";
        return {};
    }
    bool tryDefault = config.findAccount(local) == config.rows.end();
    AddAccountResult task{std::move(local), home, tryDefault, {}, false, false, {}};
    for (const auto& row : config.rows)
        if (row.account.provider == provider) task.existing.emplace_back(row.account, row.quota.email);
    view.status.clear();
    view.signingInProvider = provider;
    view.signingIn = true;
    return task;
}

std::optional<AppUpdateTaskResult> AppModel::prepareAppUpdate(bool manual, int64_t now) {
    if (options.isolated || view.updatingApp || (!manual && (!config.autoUpdateApp || now < appDue))) return {};
    view.manualUpdateFeedback = manual;
    view.appUpdateStatus.clear();
    view.updatingApp = true;
    return AppUpdateTaskResult{};
}

const AccountRow* AppModel::selectResetRow(Hit hit) {
    resetTarget.reset();
    if (view.face != Face::Gadget || hit.action != Action::Detail || hit.index < 0 ||
        static_cast<size_t>(hit.index) >= config.rows.size())
        return nullptr;
    const auto& row = config.rows[hit.index];
    if (!activeSavedResets(row, view.now).count) return nullptr;
    // A refresh or reorder can change the row behind a still-open menu. Never authorize by index alone.
    resetTarget = row.account;
    resetEmail = row.quota.email;
    resetAccountId = row.quota.codexAccountId;
    return &row;
}

const AccountRow* AppModel::selectedResetRow() {
    if (!resetTarget) return nullptr;
    const auto row = config.findAccount(*resetTarget);
    return row != config.rows.end() && row->quota.email == resetEmail &&
                   row->quota.codexAccountId == resetAccountId
               ? &*row
               : nullptr;
}

std::wstring_view AppModel::resetBlockedReason(const AccountRow* row, bool fetching) const {
    if (view.resetting) return L"A saved reset is already in progress.";
    if (!row) return L"Account changed — open the menu again.";
    if (fetching) return L"Still refreshing — try again in a moment.";
    const auto active = activeSavedResets(*row, view.now);
    if (!canUseSavedReset(*row, active)) {
        const auto& quota = row->quota;
        if (active.count && quota.error.empty() && !quota.windows.empty()) return L"Quota is already at 100%.";
        return L"Saved reset is no longer available.";
    }
    return {};
}

const AccountRow* AppModel::confirmResetRow(bool fetching) {
    if (!resetTarget) return nullptr;
    const auto* row = selectedResetRow();
    if (const auto reason = resetBlockedReason(row, fetching); !reason.empty()) {
        resetTarget.reset();
        view.status = reason;
        return nullptr;
    }
    return row;
}

std::optional<ConsumeResetTask> AppModel::prepareReset(bool fetching) {
    const auto* row = confirmResetRow(fetching);
    if (!row) return {};
    resetTarget.reset();
    if (options.isolated) {
        view.status = L"Saved resets are unavailable in isolated mode.";
        return {};
    }
    view.status.clear();
    view.resetting = row->account;
    return ConsumeResetTask{row->account, home, resetAccountId};
}

WorkerEffects AppModel::accept(ConsumeResetTask& task, int64_t) {
    view.resetting.reset();
    if (config.findAccount(task.account) == config.rows.end()) return {};
    view.status = utf8ToWide(task.error);
    if (task.error.empty()) return {{&task.account, 1}, true};
    return {};
}

WorkerEffects AppModel::acceptWorkerResult(WorkerResult& result, int64_t now) {
    return std::visit([&](auto& task) { return accept(task, now); }, result);
}

WorkerEffects AppModel::accept(FetchResult& task, int64_t now) {
    const auto row = config.findAccount(task.account);
    if (row == config.rows.end()) return {};
    auto& fresh = task.quota;
    if (quotaEmail(fresh.email).empty()) fresh.email.clear();
    if (quotaLabel(fresh.tier).empty()) fresh.tier.clear();
    if (fresh.windows.empty() && fresh.error.empty()) fresh.error = "No quota windows returned";
    // An ordinary fetch failure leaves the prior windows visible. A known identity change must discard them.
    if (!fresh.windows.empty() ||
        (!row->quota.email.empty() && !fresh.email.empty() && !sameAccountEmail(row->quota.email, fresh.email))) {
        if (!fresh.fetchedEpoch && !fresh.windows.empty()) fresh.fetchedEpoch = now;
        row->quota = std::move(fresh);
        saveCacheChecked();
    } else {
        // An empty row can acquire a label on its first failure. Never attach that identity
        // to anonymous cached windows or copy reset authority from an unsuccessful fetch.
        if (row->quota.windows.empty()) {
            if (!fresh.email.empty()) row->quota.email = std::move(fresh.email);
            if (!fresh.tier.empty()) row->quota.tier = std::move(fresh.tier);
        }
        row->quota.error = fresh.error;
    }
    if (task.repeatManual) return {{&task.account, 1}, true};
    return {};
}

WorkerEffects AppModel::accept(AddAccountResult& task, int64_t) {
    view.signingIn = false;
    if (task.cancelled)
        view.status = L"Sign-in cancelled.";
    else if (task.success) {
        view.status.clear();
        WorkerEffects effects;
        if (insertAccountRow(task.account, &effects.cancelReorder)) effects.fetch = {&task.account, 1};
        return effects;
    } else
        view.status = task.error.empty() ? L"Sign-in failed. Check the installed CLI." : utf8ToWide(task.error);
    return {};
}

WorkerEffects AppModel::accept(DiscoverResult& task, int64_t) {
    bool changed = false;
    std::erase_if(task.found, [&](const AccountSpec& account) { return !insertAccountRow(account, &changed); });
    return {task.found, false, changed};
}

WorkerEffects AppModel::accept(AppUpdateTaskResult& task, int64_t now) {
    using appUpdate::Result;
    view.updatingApp = false;
    if (task.result == Result::Failed) {
        appDue = config.appUpdateRetryUtc = afterSeconds(now, appUpdate::retryInterval);
        view.appUpdateStatus = L"App check failed";
    } else {
        config.appUpdateRetryUtc = 0;
        config.lastAppUpdateUtc = now;
        appDue = afterSeconds(now, appUpdate::interval);
        if (task.result == Result::NotWritable)
#ifdef _WIN32
            view.appUpdateStatus = L"Run installer to update";
#else
            view.appUpdateStatus = L"Move to Applications to update";
#endif
        else if (task.result == Result::Installed)
            view.appUpdateStatus = L"Updated · Restarting…";
        else
            view.appUpdateStatus = L"Up to date";
    }
    saveConfigChecked();
    return {{}, false, false, task.result == Result::Installed};
}

bool AppModel::toggleSetting(bool& setting) {
    setting = !setting;
    if (saveConfigChecked()) return true;
    setting = !setting;
    return false;
}

bool AppModel::setDisplayStyle(DisplayStyle style) {
    const auto previous = config.setDisplayStyle(style);
    if (previous == style || saveConfigChecked()) return true;
    config.style = previous;
    return false;
}

bool AppModel::toggleStartup(bool (*setStartup)(bool), std::wstring_view failureMessage) {
    const bool previous = config.launchAtStartup;
    if (!options.isolated && !setStartup(!previous)) {
        view.status = failureMessage;
        return false;
    }
    if (toggleSetting(config.launchAtStartup)) return true;
    if (!options.isolated) setStartup(previous);
    return false;
}

ActionEffects AppModel::applyAction(Hit hit, bool canDock, bool rollbackThemeOnFailure) {
    ActionEffects effects;
    effects.handled = true;
    switch (hit.action) {
    case Action::ModeNormal:
    case Action::ModeCompact:
    case Action::ToggleCompact:
    case Action::ModeTaskbar: {
        auto next = DisplayStyle::Normal;
        if (hit.action == Action::ModeTaskbar) {
            if (!canDock) break;
            next = DisplayStyle::Taskbar;
        } else if (hit.action == Action::ModeCompact ||
                   (hit.action == Action::ToggleCompact && config.style == DisplayStyle::Normal))
            next = DisplayStyle::Compact;
        if (!setDisplayStyle(next)) break;
        effects.transition = true;
        view.barFlyout = false;
        [[fallthrough]];
    }
    case Action::Done:
    case Action::Settings:
        if (hit.action != Action::Settings && view.undoCount) {
            removedRows.clear();
            updateUndoStatus();
        }
        view.setFace(hit.action == Action::Settings ? Face::Settings : Face::Gadget);
        effects.cancelReorder = true;
        effects.showFloatingCard = !config.isDocked();
        break;
    case Action::Remove:
        effects.cancelReorder = true;
        removeAccountRow(hit.index);
        break;
    case Action::UndoRemove:
        effects.cancelReorder = true;
        undoRemoveAccount();
        break;
    case Action::AlwaysOnTop:
        effects.alwaysOnTopChanged = toggleSetting(config.alwaysOnTop);
        break;
    case Action::ThemeAuto:
    case Action::ThemeDark:
    case Action::ThemeLight: {
        auto previous = std::move(config.theme);
        config.theme = hit.action == Action::ThemeDark    ? "dark"
                       : hit.action == Action::ThemeLight ? "light"
                                                          : "auto";
        if (!saveConfigChecked() && rollbackThemeOnFailure)
            config.theme = std::move(previous);
        else
            effects.themeChanged = true;
        break;
    }
    case Action::AutoUpdateApp:
        if (toggleSetting(config.autoUpdateApp)) effects.autoUpdateEnabled = config.autoUpdateApp;
        break;
    default:
        return {};
    }
    if (effects.cancelReorder) view.reorder.clear();
    return effects;
}

} // namespace qg
