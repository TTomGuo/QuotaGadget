#include "ProviderFixtures.h"
#include "core/Types.h"
#include <algorithm>

namespace qg::test {
namespace {

struct Fixture : FileFixture {
    std::wstring home = root.wstring();
    AppOptions options{joinPath(home, L"accounts.json")};
    AccountSpec local{ProviderKind::Antigravity, {}};
    AccountSpec owned{ProviderKind::Codex, joinPath(joinPath(home, L"profiles"), randomPathId())};
};

void fetchQuery() {
    Fixture fixture;
    const AccountSpec otherProfile{fixture.owned.provider, joinPath(fixture.owned.profileDir, L"other")};
    const AccountSpec otherProvider{ProviderKind::Claude, fixture.owned.profileDir};
    for (bool manual : {false, true}) {
        for (bool repeat : {false, true}) {
            const WorkerResult pending = FetchResult{fixture.owned, fixture.home, manual, repeat, {}};
            const auto& fetch = std::get<FetchResult>(pending);
            require(isFetchFor(pending, fixture.owned) && !isFetchFor(pending, otherProfile) &&
                        !isFetchFor(pending, otherProvider) && fetch.repeatManual == repeat,
                    "only the same provider and profile match, without changing refresh coalescing");
        }
    }
    const WorkerResult others[]{AddAccountResult{fixture.owned, fixture.home, false, {}, false, false, {}},
                                DiscoverResult{{fixture.owned}}, AppUpdateTaskResult{},
                                ConsumeResetTask{fixture.owned, fixture.home, {}}};
    for (const auto& pending : others)
        require(!isFetchFor(pending, fixture.owned), "other jobs do not count as quota fetches");
}

void firstSyncIdentities() {
    Fixture fixture;
    AppModel model(fixture.options);
#ifdef _WIN32
    Variable path(L"PATH", fixture.root), local(L"LOCALAPPDATA", fixture.root), roaming(L"APPDATA", fixture.root);
    require(provider::findProviderCli(ProviderKind::Codex).empty(), "no Codex CLI in the isolated profile");
    constexpr auto profile = R"({"tokens":{"account_id":"acct_fixture","id_token":"x.)";
    constexpr auto reason = L"codex CLI not found";
#else
    // macOS also searches system applications. Omit the account ID so a real CLI is never eligible.
    constexpr auto profile = R"({"tokens":{"id_token":"x.)";
    constexpr auto reason = L"Sign in to load quota";
#endif
    const auto add = [&](const char* claims) {
        const AccountSpec account{ProviderKind::Codex,
                                  joinPath(joinPath(fixture.home, L"profiles"), randomPathId())};
        writeFileAtomic(joinPath(account.profileDir, L"auth.json"), std::string(profile) + claims + R"(.y"}})");
        require(model.insertAccountRow(account), "insert fresh profile");
        WorkerResult work = FetchResult{account, fixture.home, false, false, {}};
        executeWorkerTask(work, {});
        model.acceptWorkerResult(work, 20000);
    };
    add("eyJlbWFpbCI6Im5vcnRoQGV4YW1wbGUudGVzdCIsImh0dHBzOi8vYXBpLm9wZW5haS5jb20vYXV0aCI6eyJjaGF0Z3B0X3Bs"
        "YW5fdHlwZSI6InBybyJ9fQ");
    add("eyJlbWFpbCI6Im5leHQ9YWxpYXMrd29ya0BleGFtcGxlLnRlc3QiLCJodHRwczovL2FwaS5vcGVuYWkuY29tL2F1dGgiOnsi"
        "Y2hhdGdwdF9wbGFuX3R5cGUiOiJwbHVzIn19");
    auto& rows = model.config.rows;
    const auto detail = freshnessDetail(rows, model.view);
    const auto tray = formatTraySummary(rows, 127);
    const auto account = [&](std::wstring name) {
        return detail.find(L"Codex · " + name + L"@example.test\n" + reason + L"\nNo successful sync yet") !=
                   detail.npos &&
               tray.find(L"Codex (" + name + L") · " + reason) != tray.npos;
    };
    require(account(L"north") && account(L"next=alias+work") && rows[0].quota.tier == "Pro" &&
                rows[1].quota.tier == "Plus" &&
                std::ranges::all_of(rows,
                                    [](const AccountRow& row) {
                                        return row.quota.windows.empty() && row.quota.codexAccountId.empty() &&
                                               !row.quota.fetchedEpoch;
                                    }),
            "first failures preserve distinct validated profiles through worker, merge, banner and tray");
    auto& unknown = rows[0].quota;
    unknown = {};
    unknown.windows.emplace_back("Week", 43, 0);
    unknown.fetchedEpoch = 123;
    WorkerResult result = FetchResult{rows[0].account, fixture.home, false, false, rows[1].quota};
    model.acceptWorkerResult(result, 20001);
    require(unknown.email.empty() && unknown.tier.empty() && unknown.fetchedEpoch == 123 &&
                unknown.windows.size() == 1 && !unknown.error.empty(),
            "never apply new identity claims to anonymous cached readings");
}

void mailboxCache() {
    Fixture fixture;
    AppModel model(fixture.options);
    require(model.insertAccountRow(fixture.local), "insert mailbox fixture");
    const auto& quota = model.config.rows.at(0).quota;
    const auto observe = [&](std::string_view email, bool reading) {
        auto status = Json::object();
        status.set("userStatus", Json::object()).setString("email", email);
        const auto summary =
            reading ? Json::parse(R"({"groups":[{"buckets":[{"bucketId":"gemini-5h","remainingFraction":0.5}]}]})")
                    : Json{};
        WorkerResult work =
            FetchResult{fixture.local, fixture.home, false, false, provider::parseDaemon(summary, status)};
        model.acceptWorkerResult(work, 12345);
    };
    observe("previous@example.test", true);
    for (const auto email : mailboxAliases) {
        require(quota.windows.size() == 1 && !quota.email.empty() && quota.email != email,
                "start with another account's successful reading");
        observe(email, false);
        require(quota.email == email && quota.windows.empty() && quota.error == "No quota windows returned" &&
                    freshnessDetail(model.config.rows, model.view).find(utf8ToWide(email)) != std::wstring::npos &&
                    Json::parse(readFileBytes(model.cache)).items().empty() &&
                    AppModel(fixture.options).config.rows.at(0).quota.windows.empty(),
                "failed sync for a new mailbox evicts the old reading in memory and on disk");
        observe(email, true);
        const AppModel reopened(fixture.options);
        const auto& saved = reopened.config.rows.at(0).quota;
        require(saved.email == email && saved.windows.size() == 1 && saved.error.empty(),
                "the new mailbox survives a successful retry and cache reload");
    }
    for (const auto email : credentialAddresses) {
        observe(email, true);
        const auto cache = readFileBytes(model.cache);
        require(quota.email.empty() && cache.find(email) == std::string::npos &&
                    AppModel(fixture.options).config.rows.at(0).quota.email.empty(),
                "a credential-shaped mailbox never enters the model or cache");
        auto legacy = Json::parse(cache);
        legacy.items().front().setString("Email", email);
        AppConfig copy;
        copy.rows = model.config.rows;
        copy.rows.front().quota.email = email;
        require(serializeCacheJson(copy).find(email) == std::string::npos,
                "cache writer rejects unsafe mailboxes");
        applyCacheJson(legacy.dump(), copy);
        require(copy.rows.front().quota.email.empty() && copy.rows.front().quota.windows.size() == 1,
                "cache reader drops unsafe mailboxes without losing valid windows");
    }
}

void mergeFetches() {
    Fixture fixture;
    AppModel model(fixture.options);
    require(model.insertAccountRow(fixture.local), "insert quota fixture");
    WorkerResult work = FetchResult{fixture.local, fixture.home, false, false, {}};
    auto& fetch = std::get<FetchResult>(work);
    require(!mergeRefresh(work, fixture.owned, true), "different accounts need separate refreshes");
    require(mergeRefresh(work, fixture.local, false) && !fetch.repeatManual, "poll joins a pending poll");
    require(mergeRefresh(work, fixture.local, true) && mergeRefresh(work, fixture.local, true) &&
                fetch.repeatManual,
            "manual refreshes queue one follow-up for a running poll");
    fetch.quota.windows.emplace_back("5h", 42, 0);
    fetch.quota.email = "before@example.test";
    const auto effects = model.acceptWorkerResult(work, 12345);
    require(effects.manual && effects.fetch.size() == 1 && effects.fetch.front() == fixture.local,
            "completed poll requests the manual follow-up");
    const auto& quota = model.config.rows.at(0).quota;
    require(quota.fetchedEpoch == 12345 && quota.windows.at(0).usedPercent == 42 &&
                AppModel(fixture.options).config.rows.at(0).quota.email == "before@example.test",
            "successful fetch stamps and persists the quota");

    work = FetchResult{fixture.local, fixture.home, true, false, {}};
    require(mergeRefresh(work, fixture.local, true) && !std::get<FetchResult>(work).repeatManual,
            "a running manual fetch satisfies another manual refresh");
    auto& empty = std::get<FetchResult>(work).quota;
    empty.email = "BEFORE@example.test";
    empty.error = "Antigravity error (HTTP 503)";
    require(model.acceptWorkerResult(work, 12400).fetch.empty() && quota.windows.size() == 1 &&
                quota.error == empty.error && quota.fetchedEpoch == 12345 &&
                readFileBytes(model.cache).find(empty.error) == std::string::npos,
            "failed fetch for the same identity keeps previous quota");
    empty = provider::parseDaemon({}, Json::parse(R"({"userStatus":{"email":"next=alias@example.test"}})"));
    model.acceptWorkerResult(work, 12401);
    require(quota.windows.empty() && quota.email == "next=alias@example.test" &&
                quota.error == "No quota windows returned" &&
                freshnessDetail(model.config.rows, model.view).find(L"next=alias@example.test") !=
                    std::wstring::npos &&
                AppModel(fixture.options).config.rows.at(0).quota.windows.empty(),
            "an alias identity change discards the previous quota from memory and cache");
    work = FetchResult{fixture.local, fixture.home, false, false, {}};
    std::get<FetchResult>(work).quota.windows.emplace_back("Gemini 5h", 18, 0);
    model.acceptWorkerResult(work, 12402);
    require(quota.error.empty() && quota.fetchedEpoch == 12402 && quota.windows.size() == 1,
            "a successful retry clears the previous diagnostic");

    model.removeAccountRow(0);
    work = FetchResult{fixture.local, fixture.home, false, true, {}};
    std::get<FetchResult>(work).quota.windows.emplace_back("5h", 9, 0);
    require(model.acceptWorkerResult(work, 12500).fetch.empty() && model.config.rows.empty() &&
                Json::parse(readFileBytes(model.cache)).items().empty(),
            "a late fetch cannot resurrect a removed row or request another fetch");
}

void savedResetSelection() {
    Fixture fixture;
    AppModel model(fixture.options);
    auto& rows = model.config.rows;
    rows = {{fixture.local, {}}, {fixture.owned, {}}};
    auto& quota = rows.back().quota;
    quota.savedResets = 2;
    quota.email = "fixture@example.test";
    quota.codexAccountId = "acct_before";
    quota.windows.emplace_back("5h", 20, 0);
    const Hit hit{Action::Detail, 1, {}};
    require(!model.selectResetRow({Action::Detail, 0, {}}) && !model.selectResetRow({}),
            "only a Codex detail hit can select a reset target");
    model.selectResetRow(hit);
    quota.email = "changed@example.test";
    require(!model.prepareReset(false), "profile identity changed since the menu opened");
    model.selectResetRow(hit);
    quota.codexAccountId = "acct_after";
    require(!model.prepareReset(false), "a workspace switch with the same email invalidates confirmation");
    model.selectResetRow(hit);
    quota.windows[0].usedPercent = 0;
    require(!model.prepareReset(false), "confirm checks quota again after opening the menu");
    quota.windows[0].usedPercent = 20;
    model.selectResetRow(hit);
    require(!model.prepareReset(true), "an in-flight fetch prevents using an outdated quota");
    model.selectResetRow(hit);
    std::swap(rows[0], rows[1]);
    auto task = model.prepareReset(false);
    require(task && task->account == fixture.owned && task->expectedAccountId == "acct_after" &&
                model.view.resetting == fixture.owned && !model.prepareReset(false),
            "reordered row still targets the selected profile and duplicate confirm is ignored");
    model.view.spin = 36;
    for (bool compact : {false, true}) {
        model.config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        const auto layout = makeLayout(model.config, model.view);
        require(std::ranges::count_if(layout.items,
                                      [](const Item& item) {
                                          return item.mark == Mark::Refresh && item.angle == 36 &&
                                                 item.ink == Ink::Accent;
                                      }) == 1,
                "only the selected account displays the reset spinner");
    }
    model.selectResetRow({Action::Detail, 0, {}});
    require(!model.prepareReset(false), "another menu cannot dispatch while a reset is pending");
    WorkerResult result = std::move(*task);
    std::get<ConsumeResetTask>(result).error = "No saved resets available.";
    require(model.acceptWorkerResult(result, 123).fetch.empty() && !model.view.resetting &&
                model.view.status == L"No saved resets available.",
            "a failed reset clears busy state and shows its status");
    model.selectResetRow({Action::Detail, 0, {}});
    rows.erase(rows.begin());
    require(!model.prepareReset(false), "removed account cannot be reset");
}

void resetDiagnostics() {
    Fixture fixture;
    enum class Change { None, Full, Error, NoCredits, Expired, NoWindows, Removed, Email, Workspace };
    for (auto change : {Change::None, Change::Full, Change::Error, Change::NoCredits, Change::Expired,
                        Change::NoWindows, Change::Removed, Change::Email, Change::Workspace}) {
        for (unsigned flags = 0; flags < 8; ++flags) {
            for (bool confirm : {false, true}) {
                const bool busy = (flags & 1) != 0, fetching = (flags & 2) != 0, isolated = (flags & 4) != 0;
                AppModel model(fixture.options);
                model.options.isolated = isolated;
                model.config.rows = {{fixture.owned, {}}};
                auto& row = model.config.rows.front();
                row.quota.savedResets = 2;
                row.quota.windows = {{"5h", 0, 0}, {"Week", 14, 0}};
                row.quota.email = "fixture@example.test";
                row.quota.codexAccountId = "acct_fixture";
                require(model.selectResetRow({Action::Detail, 0, {}}) == &row, "select valid reset fixture");
                if (confirm)
                    require(model.confirmResetRow(false) == &row, "opening confirmation leaves the target armed");
                model.view.status = L"Previous feedback.";
                if (busy) model.view.resetting = fixture.local;
                switch (change) {
                case Change::None:
                    break;
                case Change::Full:
                    row.quota.windows.back().usedPercent = 0;
                    break;
                case Change::Error:
                    row.quota.error = "Fixture unavailable";
                    break;
                case Change::NoCredits:
                    row.quota.savedResets = 0;
                    break;
                case Change::Expired:
                    row.quota.resetExpiries = {99, 100};
                    model.view.now = 100;
                    break;
                case Change::NoWindows:
                    row.quota.windows.clear();
                    break;
                case Change::Removed:
                    model.config.rows.clear();
                    break;
                case Change::Email:
                    row.quota.email = "changed@example.test";
                    break;
                case Change::Workspace:
                    row.quota.codexAccountId = "acct_changed";
                    break;
                }
                std::wstring_view expected;
                if (busy)
                    expected = L"A saved reset is already in progress.";
                else if (change == Change::Removed || change == Change::Email || change == Change::Workspace)
                    expected = L"Account changed — open the menu again.";
                else if (fetching)
                    expected = L"Still refreshing — try again in a moment.";
                else if (change == Change::Full)
                    expected = L"Quota is already at 100%.";
                else if (change != Change::None)
                    expected = L"Saved reset is no longer available.";
                else if (confirm && isolated)
                    expected = L"Saved resets are unavailable in isolated mode.";

                if (confirm) {
                    auto task = model.prepareReset(fetching);
                    require(task.has_value() == expected.empty() && model.view.status == expected,
                            "Confirm dispatches once or explains why reset is blocked");
                    require((model.view.resetting == fixture.local) == busy &&
                                (model.view.resetting == fixture.owned) == task.has_value(),
                            "Confirm never changes the active reset on rejection");
                } else {
                    const auto* target = model.confirmResetRow(fetching);
                    if (expected.empty()) {
                        require(target == &row && model.selectedResetRow() == &row && !model.view.resetting &&
                                    model.view.status == L"Previous feedback.",
                                "Use Reset only opens confirmation, including in isolated mode");
                        continue;
                    }
                    require(!target && model.view.status == expected &&
                                (model.view.resetting == fixture.local) == busy,
                            "Use Reset explains the block without starting or replacing a reset");
                }
                require(!model.selectedResetRow() && !model.confirmResetRow(false) && !model.prepareReset(false) &&
                            model.view.status == expected,
                        "stale or duplicate actions leave feedback untouched after disarming the target");
            }
        }
    }
}

void accountChanges() {
    Fixture fixture;
    AppModel model(fixture.options);
    WorkerResult discovery = DiscoverResult{{fixture.local, fixture.owned, fixture.local}};
    require(!mergeRefresh(discovery, fixture.local, true), "discovery is independent of quota refreshes");
    const auto effects = model.acceptWorkerResult(discovery, 100);
    require(effects.fetch.size() == 2 && effects.fetch[0] == fixture.local && effects.fetch[1] == fixture.owned &&
                !effects.manual && model.config.rows.size() == 2,
            "discovery persists unique rows and fetches each once");
    model.view.reorder.begin(2, 0);
    model.view.reorder.move(60, 0, 100);
    model.commitAccountReorder(101);
    require(model.config.rows.front().account == fixture.owned &&
                loadConfigFile(fixture.options.config).rows.front().account == fixture.owned,
            "drag completion persists the new order");

    // A directory in place of the destination reliably fails atomic replacement on both hosts.
    model.options.config = joinPath(fixture.home, L"blocked");
    createDirectories(model.options.config);
    model.view.reorder.begin(2, 0);
    model.view.reorder.move(60, 0, 200);
    model.commitAccountReorder(201);
    require(model.config.rows.front().account == fixture.owned && !model.view.reorder.dragging(),
            "failed reorder restores the original slots and releases the drag");
    model.removeAccountRow(0);
    require(model.config.rows.size() == 2 && model.config.rows.front().account == fixture.owned &&
                !model.view.undoCount,
            "failed removal restores the row at its original slot");
    const AccountSpec another{ProviderKind::Claude, joinPath(joinPath(fixture.home, L"profiles"), randomPathId())};
    require(!model.insertAccountRow(another) && model.config.rows.size() == 2,
            "failed insert leaves no in-memory row");
    require(!model.toggleSetting(model.config.alwaysOnTop) && model.config.alwaysOnTop &&
                !model.view.status.empty(),
            "failed setting save restores the previous value and reports the failure");
    require(!model.setDisplayStyle(DisplayStyle::Compact) && model.config.style == DisplayStyle::Normal,
            "failed Compact save restores the previous style");
    require(!model.setDisplayStyle(DisplayStyle::Taskbar) && model.config.style == DisplayStyle::Normal &&
                !model.config.isDocked(),
            "failed display style save restores the previous style");
    require(!model.toggleSetting(model.config.autoUpdateApp) && model.config.autoUpdateApp,
            "failed auto-update preference save restores the app preference");
    static std::vector<bool> startupRequests;
    startupRequests.clear();
    const auto setStartup = [](bool enable) {
        startupRequests.push_back(enable);
        return true;
    };
    require(!model.toggleStartup(setStartup, L"Startup failed") && !model.config.launchAtStartup &&
                startupRequests == std::vector<bool>{true, false},
            "failed startup preference save restores the native startup registration");
    model.options.config = fixture.options.config;
    model.removeAccountRow(1);
    require(model.setDisplayStyle(DisplayStyle::Taskbar) &&
                AppModel(fixture.options).config.style == DisplayStyle::Taskbar &&
                model.setDisplayStyle(DisplayStyle::Compact) && AppModel(fixture.options).config.isCompact() &&
                !AppModel(fixture.options).config.isDocked() &&
                loadConfigFile(fixture.options.config).rows.size() == 1,
            "successful removal and display style changes survive a reload");
}

void undoRemoval() {
    Fixture fixture;
    AppModel model(fixture.options);
    auto& rows = model.config.rows;
    rows = {{fixture.local, {}},
            {fixture.owned, {}},
            {{ProviderKind::Claude, defaultProfileDir(ProviderKind::Claude)}, {}}};
    auto document = serializeConfigJson(model.config);
    auto& records = document.set("accounts", document["accounts"]);
    records.items()[1].set("future", Json::parse(R"({"field":1e300,"name":"alpha","name":"beta"})"));
    fixture.write("accounts.json", document.dump());
    model.config = loadConfigFile(fixture.options.config);
    rows[1].quota.email = "alex@example.test";
    rows[1].quota.windows = {{"5h", 42, 8200}};
    rows[1].quota.fetchedEpoch = 4600;
    rows[1].quota.codexAccountId = "fixture-workspace"; // Not serialized.
    require(model.saveConfigChecked(), "save fixture settings");
    model.saveCacheChecked();
    const auto accounts = readFileBytes(fixture.options.config), cache = readFileBytes(model.cache);
    model.removeAccountRow(1);
    require(model.view.undoCount && model.view.status == L"Removed alex." &&
                loadConfigFile(fixture.options.config).rows.size() == 2 &&
                Json::parse(readFileBytes(model.cache)).items().empty(),
            "removal offers one labeled undo and persists immediately");
    require(model.undoRemoveAccount() && !model.view.undoCount && model.view.status.empty() &&
                rows.at(1).account == fixture.owned && rows[1].quota.codexAccountId == "fixture-workspace" &&
                readFileBytes(fixture.options.config) == accounts && readFileBytes(model.cache) == cache &&
                !model.undoRemoveAccount(),
            "undo restores the original slot, live identity, config and quota cache exactly once");

    model.removeAccountRow(1);
    model.options.config = joinPath(fixture.home, L"blocked");
    createDirectories(model.options.config);
    require(!model.undoRemoveAccount() && rows.size() == 2 &&
                model.config.findAccount(fixture.owned) == rows.end() && model.view.undoCount == 1 &&
                model.view.status.starts_with(L"Could not save settings") &&
                Json::parse(readFileBytes(model.cache)).items().empty(),
            "failed undo rolls back and retains the save error");
    model.options.config = fixture.options.config;
    require(model.undoRemoveAccount() && rows[1].account == fixture.owned &&
                readFileBytes(fixture.options.config) == accounts,
            "retried Undo restores extension fields, duplicate keys and unknown number spellings");
    model.removeAccountRow(1);
    model.removeAccountRow(0);
    require(model.view.undoCount == 2 && model.undoRemoveAccount() && rows.front().account == fixture.local &&
                model.view.undoCount == 1 && model.view.status == L"Removed alex.",
            "LIFO restores the latest removal");
    model.view.reorder.begin(2, 0);
    model.view.reorder.move(60, 0, 100);
    model.commitAccountReorder(101);
    require(model.undoRemoveAccount() && rows[1].account == fixture.owned && !model.view.undoCount &&
                Json::parse(readFileBytes(fixture.options.config))["accounts"].items()[1]["future"].dump() ==
                    records.items()[1]["future"].dump(),
            "committed reorder preserves pending undo");
    model.removeAccountRow(1);
    require(model.insertAccountRow(fixture.owned) && !model.undoRemoveAccount() && model.view.status.empty(),
            "re-adding an account retires only its own undo record");
}

void opacityGesture() {
    Fixture fixture;
    fixture.options.isolated = true;
    AppModel model(fixture.options);
    model.beginOpacity(95);
    require(model.config.opacity == 0 && !fileExists(fixture.options.config),
            "slider press previews the minimum immediately");
    require(model.dragOpacity(164) && model.config.opacity == 50 && !model.dragOpacity(164.1f) &&
                !fileExists(fixture.options.config),
            "dragging updates the preview when the rounded percentage changes");
    require(model.toggleSetting(model.config.alwaysOnTop) &&
                loadConfigFile(fixture.options.config).opacity == 88 && model.config.opacity == 50,
            "unrelated saves preserve the committed opacity during a drag");
    require(model.dragOpacity(240) && model.config.opacity == 100 &&
                loadConfigFile(fixture.options.config).opacity == 88,
            "captured drag clamps beyond the right endpoint without saving");
    model.finishOpacity(true);
    require(loadConfigFile(fixture.options.config).opacity == 100, "release persists the final percentage");
    model.beginOpacity(101);
    model.finishOpacity(false);
    require(model.config.opacity == 100 && loadConfigFile(fixture.options.config).opacity == 100,
            "cancellation restores the last committed opacity");
    model.options.config = joinPath(fixture.home, L"blocked");
    createDirectories(model.options.config);
    model.finishOpacity(true);
    require(model.view.status.empty(), "unpaired release does not attempt to save");
    model.beginOpacity(164);
    model.finishOpacity(true);
    require(model.config.opacity == 100 && !model.view.status.empty(), "failed save reverts the live preview");
}

void signIn() {
    Fixture fixture;
    fixture.options.isolated = true;
    AppModel isolated(fixture.options);
    require(!isolated.prepareAddAccount(ProviderKind::Codex) && !isolated.view.signingIn &&
                !isolated.prepareAppUpdate(true, 100) && !isolated.view.updatingApp,
            "isolated mode suppresses sign-in and manual updates");
    fixture.options.isolated = false;
    AppModel model(fixture.options);
    auto add = model.prepareAddAccount(ProviderKind::Antigravity);
    require(add && add->tryDefault && model.view.signingIn && !model.prepareAddAccount(ProviderKind::Claude),
            "first local sign-in reserves a single sign-in slot");
    WorkerResult work = std::move(*add);
    std::get<AddAccountResult>(work).cancelled = true;
    require(model.acceptWorkerResult(work, 100).fetch.empty() && !model.view.signingIn &&
                model.config.rows.empty(),
            "cancelled sign-in releases its slot without inserting an account");
    auto retry = model.prepareAddAccount(ProviderKind::Antigravity);
    require(retry.has_value(), "retry local sign-in after cancellation");
    retry->success = true;
    work = std::move(*retry);
    const auto added = model.acceptWorkerResult(work, 101);
    require(!model.view.signingIn && added.fetch.size() == 1 && added.fetch[0] == fixture.local &&
                !model.prepareAddAccount(ProviderKind::Antigravity) && !model.view.signingIn,
            "completed local sign-in fetches once and prevents duplicate Antigravity sign-in");
    const auto claude = model.prepareAddAccount(ProviderKind::Claude);
    require(claude && claude->tryDefault, "Claude can be added alongside Antigravity");
    work = *claude;
    std::get<AddAccountResult>(work).success = true;
    require(model.acceptWorkerResult(work, 102).fetch.size() == 1 &&
                !model.prepareAddAccount(ProviderKind::Claude),
            "adding Claude fetches once and prevents a second Claude account");
}

void actionTransitions() {
    Fixture fixture;
    AppModel model(fixture.options);
    const auto act = [&](Action action, bool canDock = true) {
        return model.applyAction({action, 0, {}}, canDock, true);
    };
    require(!act(Action::Refresh).handled, "host handles refresh");
    require(act(Action::Settings).showFloatingCard && model.view.face == Face::Settings, "open floating settings");
    model.config.rows.push_back({fixture.local, {}});
    require(act(Action::Remove).cancelReorder && model.config.rows.empty() && model.view.undoCount,
            "removal enables undo");
    require(act(Action::UndoRemove).cancelReorder && model.config.rows.front().account == fixture.local,
            "undo restores row");
    act(Action::Remove);
    model.view.barFlyout = true;
    const auto denied = act(Action::ModeTaskbar, false);
    require(denied.handled && !denied.transition && model.view.face == Face::Settings && model.view.undoCount,
            "unavailable dock preserves the settings session");
    const auto dock = act(Action::ModeTaskbar);
    require(dock.transition && !dock.showFloatingCard && model.config.isDocked() &&
                model.view.face == Face::Gadget && !model.view.barFlyout && !model.view.undoCount,
            "docking closes settings and clears undo");
    require(!act(Action::Settings).showFloatingCard && act(Action::Done).cancelReorder &&
                model.view.face == Face::Gadget,
            "docked settings do not open a floating card");
    require(act(Action::ModeCompact).showFloatingCard && model.config.isCompact() &&
                act(Action::ToggleCompact).transition && model.config.style == DisplayStyle::Normal &&
                act(Action::ToggleCompact).transition && model.config.isCompact(),
            "double click toggles both floating modes");
    require(act(Action::AlwaysOnTop).alwaysOnTopChanged && !model.config.alwaysOnTop &&
                act(Action::AutoUpdateApp).autoUpdateEnabled == false &&
                act(Action::AutoUpdateApp).autoUpdateEnabled == true,
            "host receives persisted topmost and update timer changes");
    model.options.config = fixture.home; // A directory cannot be atomically replaced.
    require(!act(Action::ModeNormal).transition && model.config.isCompact() &&
                !act(Action::AutoUpdateApp).autoUpdateEnabled,
            "failed saves leave the style and native timer unchanged");
    require(!act(Action::ThemeDark).themeChanged && model.config.theme == "auto" &&
                model.applyAction({Action::ThemeLight, -1, {}}, true, false).themeChanged &&
                model.config.theme == "light",
            "theme save failure follows the host rollback policy");
}

void appUpdates() {
    using namespace appUpdate;
    const auto now = nowEpochSeconds();
    for (const auto last : {int64_t{0}, now - interval, now + 90})
        require(initialDue(now, last, 0) == now + 10,
                "a first, overdue or future-dated check starts after ten seconds");
    require(initialDue(now, now - 90, 0) == now - 90 + 12 * 3600, "recent checks retain the twelve-hour deadline");
    require(initialDue(now, now, now + 120) == now + 120 && initialDue(now, now, now - 60) == now + 10 &&
                initialDue(now, now, now + 7200) == now + 3600,
            "startup bounds the persisted retry deadline");
    require(initialDue(INT64_MAX, 0, 0) == INT64_MAX && initialDue(INT64_MAX - 5, INT64_MAX - 5, 0) == INT64_MAX &&
                initialDue(INT64_MAX - 100, INT64_MIN, 0) == INT64_MAX - 90 &&
                initialDue(INT64_MAX - 100, INT64_MIN, INT64_MAX) == INT64_MAX,
            "automatic update deadlines saturate across clock jumps and near the last second");

    Fixture fixture;
    AppModel model(fixture.options);
    require(model.toggleSetting(model.config.autoUpdateApp) && !model.config.autoUpdateApp,
            "toggle disables automatic app checks");
    require(!model.prepareAppUpdate(false, model.appDue), "disabled automatic check stays idle when due");
    auto manual = model.prepareAppUpdate(true, now);
    require(manual && model.view.updatingApp && model.view.manualUpdateFeedback &&
                !model.prepareAppUpdate(true, now),
            "manual check bypasses the preference and prevents overlap");
    manual->result = Result::Current;
    WorkerResult work = *manual;
    require(!model.acceptWorkerResult(work, now).relaunch && !model.view.updatingApp &&
                model.view.appUpdateStatus == L"Up to date" && model.appDue == now + interval &&
                loadConfigFile(fixture.options.config).lastAppUpdateUtc == now,
            "current release persists the next normal check");
    require(model.toggleSetting(model.config.autoUpdateApp) && model.config.autoUpdateApp &&
                !model.prepareAppUpdate(false, model.appDue - 1),
            "automatic checks resume at the scheduled time");
    const auto failedAt = model.appDue;
    auto background = model.prepareAppUpdate(false, failedAt);
    require(background && !model.view.manualUpdateFeedback, "due automatic checks run in the background");
    work = *background;
    require(!model.acceptWorkerResult(work, failedAt).relaunch &&
                model.view.appUpdateStatus == L"App check failed" && model.appDue == failedAt + retryInterval &&
                model.config.lastAppUpdateUtc == now &&
                loadConfigFile(fixture.options.config).appUpdateRetryUtc == model.appDue,
            "transient failure schedules a retry in one hour and retains the last successful check");
    require(!model.prepareAppUpdate(false, model.appDue - 1), "failed checks wait until the retry deadline");
    const auto retriedAt = model.appDue;
    auto retry = model.prepareAppUpdate(false, retriedAt);
    require(retry.has_value(), "failed check retries on its deadline");
    retry->result = Result::NotWritable;
    work = *retry;
#ifdef _WIN32
    constexpr auto guidance = L"Run installer to update";
#else
    constexpr auto guidance = L"Move to Applications to update";
#endif
    require(!model.acceptWorkerResult(work, retriedAt).relaunch && model.view.appUpdateStatus == guidance &&
                model.appDue == retriedAt + interval && !model.config.appUpdateRetryUtc,
            "read-only install returns platform guidance and resumes the normal schedule");
    manual = model.prepareAppUpdate(true, retriedAt);
    require(manual.has_value(), "manual check can immediately follow an automatic one");
    manual->result = Result::Installed;
    work = *manual;
    require(model.acceptWorkerResult(work, retriedAt).relaunch &&
                model.view.appUpdateStatus == L"Updated · Restarting…" &&
                model.config.lastAppUpdateUtc == retriedAt,
            "successful install saves the check and requests relaunch");
}
} // namespace

void appModelTests() {
    actionTransitions();
    savedResetSelection();
    resetDiagnostics();
    fetchQuery();
    firstSyncIdentities();
    mailboxCache();
    mergeFetches();
    accountChanges();
    undoRemoval();
    opacityGesture();
    signIn();
    appUpdates();
}
} // namespace qg::test
