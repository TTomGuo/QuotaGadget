#pragma once
#include "providers/ProviderCommon.h"
#include "ui/AppModel.h"
#include <filesystem>
#include <set>
#include <stdexcept>

namespace qg::test {
namespace fs = std::filesystem;
inline void check(bool pass, const char* name) {
    if (!pass) throw std::runtime_error(name);
}
// The synthetic app-server records each consume request in its working directory and
// replies with that profile's fixture JSON. The caller has redirected HOME and PATH.
inline void codexResetTests(const std::wstring& home, const AccountSpec& owned, const std::wstring& mock) {
    check(provider::findProviderCli(ProviderKind::Codex) == mock, "only the mock Codex executable can run");
    const AccountSpec local{ProviderKind::Codex, defaultProfileDir(ProviderKind::Codex)};
    const auto defaultAuth = joinPath(local.profileDir, L"auth.json");
    writeFileAtomic(defaultAuth, R"({"tokens":{"account_id":"acct_fixture_default"}})");
    AppModel model({joinPath(home, L"accounts.json"), true});
    check(model.insertAccountRow(owned) && model.insertAccountRow(local), "isolated reset model rows");
    auto& quota = model.config.findAccount(owned)->quota;
    quota.windows.emplace_back("5h", 70, 0);
    quota.savedResets = 2;
    quota.codexAccountId = "acct_fixture";
    model.config.findAccount(local)->quota.codexAccountId = "acct_fixture_default";
    std::set<std::string> keys;
    const auto consume = [&](const AccountSpec& account, std::string_view reply, std::string_view status) {
        const auto calls = joinPath(account.profileDir, L"reset-calls");
        const auto before = fileExists(calls) ? readFileBytes(calls) : std::string{};
        writeFileAtomic(joinPath(account.profileDir, L"reset-reply"), reply);
        WorkerResult work = ConsumeResetTask{account, home, model.config.findAccount(account)->quota.codexAccountId};
        executeWorkerTask(work, {});
        check(std::get<ConsumeResetTask>(work).error == status, "Codex consume outcome status");
        const auto effects = model.acceptWorkerResult(work, 10);
        check(model.view.status == utf8ToWide(status), "consume status reaches the view");
        if (status.empty()) {
            check(effects.fetch.size() == 1 && effects.fetch.front() == account && effects.manual,
                  "redemption schedules an immediate selected-account refresh");
            if (account == owned) {
                WorkerResult fetch = FetchResult{effects.fetch.front(), home, effects.manual, false, {}};
                executeWorkerTask(fetch, {}); // Synthetic auth omits the access token. Only the mock CLI can respond.
                model.acceptWorkerResult(fetch, 11);
                check(quota.error.empty() && quota.codexAccountId == "acct_fixture" && quota.savedResets == 1 &&
                          quota.windows.at(0).usedPercent == 0,
                      "refresh replaces the redeemed badge and restores the selected row to full quota");
            }
        } else {
            check(effects.fetch.empty(), "failed reset keeps quota and never repeats the request");
        }
        const auto after = readFileBytes(calls);
        check(after.starts_with(before) && after.size() > before.size(), "request reached the selected profile");
        const auto request = Json::parse(std::string_view(after).substr(before.size()));
        check(request["id"].number() == 2 && request["method"].stringView() == "account/rateLimitResetCredit/consume",
              "one consume RPC per confirmation");
        const auto key = request["params"]["idempotencyKey"].text();
        check(key.size() == 36 && key[14] == '4' && std::string_view("89abAB").find(key[19]) != key.npos,
              "v4 UUID version and variant");
        for (size_t i = 0; i < key.size(); ++i) {
            const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
            check(separator ? key[i] == '-' : std::string_view("0123456789abcdefABCDEF").find(key[i]) != key.npos,
                  "UUID hexadecimal and hyphen format");
        }
        check(keys.insert(key).second, "fresh UUID on each confirmation");
    };
    consume(owned, R"({"id":2,"result":{"outcome":"reset"}})", "");
    consume(local, R"({"id":2,"result":{"outcome":"alreadyRedeemed"}})", "");
    consume(owned, R"({"id":2,"result":{"outcome":"nothingToReset"}})", "Quota is already at 100%.");
    consume(owned, R"({"id":2,"result":{"outcome":"noCredit"}})", "No saved resets available.");
    constexpr auto unconfirmed = "Could not confirm reset. Refresh to check quota.";
    consume(owned, R"({"id":2,"error":{"code":-32601,"message":"fixture"}})", unconfirmed);
    consume(owned, R"({"id":2,"result":{"outcome":"unexpected"}})", unconfirmed);

    check(consumeCodexReset(owned, home, quota.codexAccountId, {}, [](ProviderKind) { return std::wstring{}; }) ==
              "Install codex CLI to use saved resets.", "missing Codex CLI guidance");
    const auto before = readFileBytes(joinPath(owned.profileDir, L"reset-calls"));
    CancelSource cancelled;
    cancelled.requestStop();
    check(consumeCodexReset(owned, home, quota.codexAccountId, cancelled.token()) == "Reset cancelled" &&
              consumeCodexReset({ProviderKind::Claude, owned.profileDir}, home, quota.codexAccountId, {}) == "Invalid profile" &&
              consumeCodexReset({ProviderKind::Codex, home}, home, quota.codexAccountId, {}) == "Invalid profile" &&
              readFileBytes(joinPath(owned.profileDir, L"reset-calls")) == before,
          "cancelled and invalid requests never reach the CLI");
    constexpr auto changed = "Account changed. Refresh quota before using a reset.";
    check(consumeCodexReset(owned, home, "", {}) == changed, "cached quotas without a live account ID cannot redeem");
    // The mock replaces A with B after reading initialize, before it replies. The profile path stays identical.
    const auto swapped = R"({"tokens":{"account_id":"acct_fixture_switched"}})";
    writeFileAtomic(joinPath(owned.profileDir, L"swap-on-initialize"), swapped);
    WorkerResult pending = ConsumeResetTask{owned, home, quota.codexAccountId};
    executeWorkerTask(pending, {});
    check(std::get<ConsumeResetTask>(pending).error == changed && model.acceptWorkerResult(pending, 12).fetch.empty() &&
              readFileBytes(joinPath(owned.profileDir, L"auth.json")) == swapped &&
              consumeCodexReset(owned, home, quota.codexAccountId, {}) == changed &&
              readFileBytes(joinPath(owned.profileDir, L"reset-calls")) == before,
          "account swap during initialize or before spawn sends no consume and schedules no refresh");
    check(readFileBytes(model.cache).find("acct_fixture") == std::string::npos,
          "account IDs stay out of the quota cache");
    check(readFileBytes(defaultAuth) == R"({"tokens":{"account_id":"acct_fixture_default"}})",
          "default profile fixture credentials preserved");
}
#ifdef _WIN32
struct Temporary {
    fs::path dir = fs::temp_directory_path() / randomPathId();
    Temporary() {
        check(fs::create_directory(dir), "provider fixture directory");
    }
    ~Temporary() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};
struct Variable {
    const wchar_t* key;
    std::wstring previous;
    Variable(const wchar_t* k, const fs::path& value) : key(k), previous(environment(k)) {
        check(SetEnvironmentVariableW(key, value.c_str()) != FALSE, "provider fixture environment");
    }
    ~Variable() { SetEnvironmentVariableW(key, previous.empty() ? nullptr : previous.c_str()); }
};
#endif
} // namespace qg::test
