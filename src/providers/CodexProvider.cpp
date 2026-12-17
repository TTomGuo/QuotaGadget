// providers — Resolve Codex identity, quota and saved resets through HTTPS or the local CLI.
// Workers hold the Codex gate for import probes, login, quota requests and reset redemption.
// Duplicate checks and email lookups after a failed fetch read the profile outside that gate.

#include "ProviderCommon.h"
#include "platform/Process.h"
#include <algorithm>
#include <exception>

namespace qg {

namespace {
using namespace provider;

Json claims(std::string_view jwt) {
    // Decode display claims only. A locally decoded JWT payload carries no proof of identity.
    const auto firstDot = jwt.find('.'), secondDot = jwt.find('.', firstDot == jwt.npos ? 0 : firstDot + 1);
    if (firstDot == jwt.npos || secondDot == jwt.npos || jwt.find('.', secondDot + 1) != jwt.npos ||
        secondDot - firstDot > 65536)
        return {};
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string payload;
    unsigned bits = 0, accumulator = 0;
    for (auto i = firstDot + 1; i < secondDot; ++i) {
        const auto digit = alphabet.find(jwt[i]);
        if (digit == alphabet.npos) return {};
        accumulator = (accumulator << 6) | static_cast<unsigned>(digit);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            payload += static_cast<char>((accumulator >> bits) & 255);
        }
    }
    try {
        return Json::parse(payload);
    } catch (const std::exception&) {
        return {};
    }
}

std::string windowName(int64_t seconds, bool primary) {
    if (seconds == 18000) return "5h";
    if (seconds == 604800) return "Week";
    if (seconds == 86400) return "Day";
    if (seconds <= 0) return primary ? "Primary" : "Secondary";
    const auto tenths = (seconds + 180) / 360;
    auto result = std::to_string(tenths / 10);
    if (tenths % 10) {
        result += '.';
        result += static_cast<char>('0' + tenths % 10);
    }
    result += 'h';
    return result;
}

void readWindows(AccountQuota& quota, const Json& limits, bool cli) {
    for (bool primary : {true, false}) {
        const auto& win =
            limits[cli ? (primary ? "primary" : "secondary") : (primary ? "primary_window" : "secondary_window")];
        // The CLI reports minutes and the HTTP endpoint reports seconds. Bound before multiplying.
        const int unit = cli ? 60 : 1;
        const auto seconds =
            unit * integer(win[cli ? "windowDurationMins" : "limit_window_seconds"], INT32_MAX / unit);
        const auto reset = std::max(int64_t{0}, integer(win[cli ? "resetsAt" : "reset_at"], 253402300799LL));
        addPercent(quota, windowName(seconds, primary), win[cli ? "usedPercent" : "used_percent"], reset);
    }
}

void readCredits(AccountQuota& quota, const Json& data, bool cli) {
    const auto count = integer(data[cli ? "availableCount" : "available_count"], INT32_MAX);
    // An unavailable detail response must preserve the count from the usage endpoint.
    if (count < 0) return;
    quota.savedResets = count ? static_cast<int>(count) : -1;
    if (!count) return;
    for (const auto& credit : data["credits"].items()) {
        const auto expiry = cli ? integer(credit["expiresAt"], 253402300799LL)
                                : parseIsoTimestamp(credit["expires_at"].stringView());
        if ((cli ? expiry > 0 : expiry != 0) && credit["status"].stringView() == "available")
            quota.resetExpiries.push_back(expiry);
    }
    std::ranges::sort(quota.resetExpiries);
}
} // namespace

void provider::parseCodexUsage(AccountQuota& quota, const Json& usage) {
    readWindows(quota, usage["rate_limit"], false);
    auto count = integer(usage["rate_limit_reset_credits"]["available_count"], INT32_MAX);
    if (count > 0) quota.savedResets = static_cast<int>(count);
}

void provider::readCodexIdentity(const Json& auth, AccountQuota& quota) {
    quota.codexAccountId = auth["tokens"]["account_id"].stringView();
    const auto identity = claims(auth["tokens"]["id_token"].stringView());
    quota.email = address(identity["email"]);
    quota.tier = normalizePlan(identity["https://api.openai.com/auth"]["chatgpt_plan_type"].stringView());
}

namespace {
using namespace provider;

std::optional<std::string> codexRpc(const std::wstring& cli, const std::wstring& profile, CancelToken stop,
                                    const wchar_t* arguments, decltype(RpcHandshake::next) next) {
    const RpcHandshake handshake{R"({"id":1,"method":"initialize","params":{"clientInfo":)"
                                 R"({"name":"quota-gadget","title":null,"version":"1.0"},"capabilities":null}})",
                                 std::move(next)};
    return runHiddenProcess(cli, ProcessMode::Usage, profile,
                            {{L"CODEX_HOME", profile}, {L"OPENAI_API_KEY", L""}, {L"CODEX_API_KEY", L""}},
                            arguments, stop, steadyMillis() + 20000, &handshake);
}

HttpReply codexUsageRequest(const Json& auth, CancelToken stop, OAuthRequest send, bool details) {
    const auto& tokens = auth["tokens"];
    const auto token = tokens["access_token"].stringView(), account = tokens["account_id"].stringView();
    if (!visibleAscii(token) || !visibleAscii(account)) return {};
    const auto headers =
        joinText({L"Authorization: Bearer ", utf8ToWide(token), L"\r\nChatGPT-Account-Id: ", utf8ToWide(account)});
    return send(L"chatgpt.com",
                details ? L"/backend-api/wham/rate-limit-reset-credits" : L"/backend-api/wham/usage", headers, "",
                stop);
}

std::wstring checkedCodexPath(const AccountSpec& account, bool owned) {
    if (account.provider != ProviderKind::Codex || (!owned && !isDefaultProfile(account))) return {};
    auto path = joinPath(account.profileDir, L"auth.json");
    if (owned && !isSafeIsolatedPath(path)) return {};
    return path;
}

bool exchange(Json& auth, CancelToken stop, provider::OAuthRequest send) {
    Json tokens = auth["tokens"];
    if (tokens["refresh_token"].stringView().empty()) return false;
    Json form = Json::object();
    form.setString("grant_type", "refresh_token");
    form.setString("client_id", "app_EMoamEEZ73f0CkXaXp7hrann");
    form.set("refresh_token", tokens["refresh_token"]);
    const auto res =
        send(L"auth.openai.com", L"/oauth/token", L"Content-Type: application/json", form.dump(), stop);
    const auto& result = res.data;
    if (!provider::visibleAscii(result["access_token"].stringView())) return false;
    tokens.set("access_token", result["access_token"]);
    if (!result["refresh_token"].stringView().empty()) tokens.set("refresh_token", result["refresh_token"]);
    if (result["id_token"].kind == Json::String) tokens.set("id_token", result["id_token"]);
    auth.setString("last_refresh", formatIsoTimestamp(nowEpochSeconds()));
    auth.set("tokens", std::move(tokens));
    return true;
}
} // namespace

AccountQuota provider::fetchOAuth(const AccountSpec& account, const std::wstring& home, CancelToken stop,
                                  OAuthRequest send) {
    const bool owned = ownedProfilePath(home, account.profileDir);
    const auto path = checkedCodexPath(account, owned);
    if (path.empty()) return failed("Invalid profile");
    if (!fileExists(path)) return failed("Sign in to load quota");
    const auto original = readFileBytes(path);
    auto auth = Json::parseFileBytes(original);
    auto response = codexUsageRequest(auth, stop, send, false);
    // A default profile belongs to the user's CLI. Recheck an owned path and reread the bytes after
    // exchange so a login that completed during the request takes precedence over our refresh.
    if (response.status == 401 && owned && !stop.stop_requested()) {
        if (!exchange(auth, stop, send)) return failed("Login expired — re-login");
        if (!ownedProfilePath(home, account.profileDir) || !isSafeIsolatedPath(path))
            return failed("Invalid profile");
        const auto current = readFileBytes(path);
        if (current == original)
            writeFileAtomic(path, auth.dump());
        else
            auth = Json::parseFileBytes(current);
        response = codexUsageRequest(auth, stop, send, false);
    }
    if (response.status == 401) return failed("Login expired — re-login");
    if (response.status == 429) return failed("Rate limited — try again later");
    if (response.data.kind != Json::Object) return failed("Check login or connection");
    auto quota = provider::parseUsage(account.provider, response.data);
    if (quota.savedResets > 0 && !stop.stop_requested())
        readCredits(quota, codexUsageRequest(auth, stop, send, true).data, false);
    readCodexIdentity(auth, quota);
    return quota;
}

std::string provider::localCodexEmail(const AccountSpec& account, const std::wstring& home) {
    const auto path = checkedCodexPath(account, ownedProfilePath(home, account.profileDir));
    if (path.empty() || !fileExists(path)) return {};
    AccountQuota quota;
    readCodexIdentity(readJsonFile(path), quota);
    return quota.email;
}

std::optional<AccountQuota> provider::fetchCodexCli(const AccountSpec& account, const std::wstring& home,
                                                    CancelToken stop) {
    if (stop.stop_requested() || !ownedProfilePath(home, account.profileDir)) return {};
    const auto path = joinPath(account.profileDir, L"auth.json");
    if (!isSafeIsolatedPath(path) || !fileExists(path)) return {};
    const auto auth = readJsonFile(path);
    const auto expectedAccount = auth["tokens"]["account_id"].stringView();
    if (expectedAccount.empty()) return {};

    const auto result =
        codexRpc(findProviderCli(ProviderKind::Codex), account.profileDir, stop, L"app-server --listen stdio://",
                 [](const Json&, const std::wstring&) -> std::optional<std::string> {
                     return "{\"method\":\"initialized\"}\n{\"id\":2,\"method\":\"account/rateLimits/read\"}";
                 });
    if (!result || stop.stop_requested()) return {};
    const auto json = Json::parse(*result);
    const auto reportedAccount = json["accountId"].stringView();
    if (!reportedAccount.empty() && reportedAccount != expectedAccount) return {};

    const auto& metered = json["rateLimitsByLimitId"]["codex"];
    const auto& limits = metered.kind == Json::Object ? metered : json["rateLimits"];
    AccountQuota quota;
    readWindows(quota, limits, true);
    if (quota.windows.empty()) return {};
    orderQuotaWindows(quota);
    readCodexIdentity(auth, quota);
    if (quota.tier.empty()) quota.tier = normalizePlan(limits["planType"].stringView());
    readCredits(quota, json["rateLimitResetCredits"], true);
    return quota;
}

std::string consumeCodexReset(const AccountSpec& account, const std::wstring& home,
                              std::string_view expectedAccountId, CancelToken stop,
                              decltype(&provider::findProviderCli) findCli) {
    constexpr auto unconfirmed = "Could not confirm reset. Refresh to check quota.";
    constexpr auto changed = "Account changed. Refresh quota before using a reset.";
    try {
        if (account.provider != ProviderKind::Codex) return "Invalid profile";
        SrwLockGuard lock(providerGate(ProviderKind::Codex), stop);
        if (!lock || stop.stop_requested()) return "Reset cancelled";
        const auto auth = joinPath(account.profileDir, L"auth.json");
        if (!isDefaultProfile(account) && !ownedProfilePath(home, account.profileDir)) return "Invalid profile";
        // The menu may outlive a sign-in change. Check disk identity before starting the CLI and again
        // inside the handshake, immediately before the only request allowed to spend a credit.
        const auto matchesAccount = [&] {
            try {
                return !expectedAccountId.empty() && isSafeIsolatedPath(auth) && fileExists(auth) &&
                       provider::readJsonFile(auth)["tokens"]["account_id"].stringView() == expectedAccountId;
            } catch (const std::exception&) {
                return false;
            }
        };
        if (!matchesAccount()) return changed;
        const auto cli = findCli(ProviderKind::Codex);
        if (cli.empty()) return "Install codex CLI to use saved resets.";
        bool accountChanged = false;
        const auto result = codexRpc(cli, account.profileDir, stop,
                                     L"-c cli_auth_credentials_store=file app-server --listen stdio://",
                                     [&](const Json&, const std::wstring&) -> std::optional<std::string> {
                                         if (!matchesAccount()) {
                                             accountChanged = true;
                                             return {};
                                         }
                                         return "{\"method\":\"initialized\"}\n{\"id\":2,\"method\":\"account/"
                                                "rateLimitResetCredit/consume\","
                                                "\"params\":{\"idempotencyKey\":\"" +
                                                wideToUtf8(randomUuid()) + "\"}}";
                                     });
        if (accountChanged) return changed;
        if (result) {
            const auto reply = Json::parse(*result);
            const auto outcome = reply["outcome"].stringView();
            if (outcome == "reset" || outcome == "alreadyRedeemed") return {};
            if (outcome == "nothingToReset") return "Quota is already at 100%.";
            if (outcome == "noCredit") return "No saved resets available.";
        }
    } catch (const std::exception&) {
        // A lost response may follow a successful redemption. Never repeat the request.
    }
    return unconfirmed;
}

bool provider::signInCodex(const std::wstring& cli, const std::wstring& profile, CancelToken stop) {
#ifdef __APPLE__
    return runHiddenProcess(cli, ProcessMode::Login, profile, {{L"CODEX_HOME", profile}},
                            L"-c cli_auth_credentials_store=file login", stop)
#else
    return runHiddenProcess(cli, ProcessMode::Login, profile, {{L"CODEX_HOME", profile}}, L"login", stop)
#endif
        .has_value();
}
} // namespace qg
