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
                                    const wchar_t* arguments, decltype(RpcHandshake::next) next,
                                    uint64_t deadline = steadyMillis() + 20000) {
    const RpcHandshake handshake{R"({"id":1,"method":"initialize","params":{"clientInfo":)"
                                 R"({"name":"quota-gadget","title":null,"version":"1.0"},"capabilities":null}})",
                                 std::move(next)};
    return runHiddenProcess(cli, ProcessMode::Usage, profile,
                            {{L"CODEX_HOME", profile}, {L"OPENAI_API_KEY", L""}, {L"CODEX_API_KEY", L""}},
                            arguments, stop, deadline, &handshake);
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

constexpr auto expired = "Login expired — re-login";
constexpr auto unexpected = "Unexpected response format";

std::string responseError(const HttpReply& reply, bool refresh) {
    const auto code = reply.status;
    if (reply.failure == HttpFailure::Cancelled) return "Refresh cancelled";
    if (reply.failure == HttpFailure::Timeout) return refresh ? "Token refresh timed out" : "Request timed out";
    if (reply.failure == HttpFailure::InvalidResponse) return unexpected;
    if (!code) return "Network error — check connection";
    if (code == 401 || code == 403 || (refresh && code == 400)) return expired;
    if (code == 429) return "Rate limited — try again later";
    if (code >= 200 && code < 300) return reply.data.kind == Json::Object ? "" : unexpected;
    const auto cause = refresh ? "Token refresh failed" : code >= 500 ? "Service error" : "Request failed";
    return std::string(cause) + " (HTTP " + std::to_string(code) + ")";
}

std::string exchange(Json& auth, CancelToken stop, provider::OAuthRequest send) {
    Json tokens = auth["tokens"];
    if (tokens["refresh_token"].stringView().empty()) return expired;
    Json form = Json::object();
    form.setString("grant_type", "refresh_token");
    form.setString("client_id", "app_EMoamEEZ73f0CkXaXp7hrann");
    form.set("refresh_token", tokens["refresh_token"]);
    const auto res =
        send(L"auth.openai.com", L"/oauth/token", L"Content-Type: application/json", form.dump(), stop);
    if (auto error = responseError(res, true); !error.empty()) return error;
    const auto& result = res.data;
    if (!provider::visibleAscii(result["access_token"].stringView())) return unexpected;
    tokens.set("access_token", result["access_token"]);
    if (!result["refresh_token"].stringView().empty()) tokens.set("refresh_token", result["refresh_token"]);
    if (result["id_token"].kind == Json::String) tokens.set("id_token", result["id_token"]);
    auth.setString("last_refresh", formatIsoTimestamp(nowEpochSeconds()));
    auth.set("tokens", std::move(tokens));
    return {};
}
} // namespace

AccountQuota provider::fetchOAuth(const AccountSpec& account, const std::wstring& home, CancelToken stop,
                                  OAuthRequest send, decltype(&fetchCodexCli) fallback) try {
    const bool owned = ownedProfilePath(home, account.profileDir);
    const auto path = checkedCodexPath(account, owned);
    if (path.empty()) return failed("Invalid profile");
    if (!fileExists(path)) return failed("Sign in to load quota");
    const auto original = readFileBytes(path);
    auto auth = Json::parseFileBytes(original);
    // A failed CLI probe must never obscure a more specific primary failure. A profile with only
    // an account ID can still use app-server, in which case the CLI is the sole diagnostic source.
    const auto tryCli = [&](AccountQuota primary, bool cliOnly = false) {
        if (owned && fallback && !stop.stop_requested()) {
            try {
                if (auto quota = fallback(account, home, stop); quota && (cliOnly || !quota->windows.empty()))
                    return std::move(*quota);
            } catch (const std::exception&) {
                // A changed profile or invalid CLI response leaves the original reason intact.
            }
        }
        return primary;
    };
    HttpReply response;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (stop.stop_requested()) return failed("Refresh cancelled");
        const auto& tokens = auth["tokens"];
        const auto& id = tokens["account_id"];
        const auto& access = tokens["access_token"];
        if (auth.kind != Json::Object || (tokens.kind != Json::Null && tokens.kind != Json::Object) ||
            (id.kind != Json::Null && id.kind != Json::String) ||
            (access.kind != Json::Null && access.kind != Json::String))
            return failed("Invalid profile");
        if (id.stringView().empty()) return failed("Sign in to load quota");
        if (!visibleAscii(id.stringView())) return failed("Invalid profile");
        if (access.stringView().empty()) return tryCli(failed("Sign in to load quota"), true);
        if (!visibleAscii(access.stringView())) return failed("Invalid profile");
        response = codexUsageRequest(auth, stop, send, false);
        if (attempt || response.status != 401 || !owned || stop.stop_requested()) break;
        // Revalidate an intervening sign-in on the retry. The user's default profile is read-only.
        if (auto error = exchange(auth, stop, send); !error.empty()) return failed(std::move(error));
        if (stop.stop_requested()) return failed("Refresh cancelled");
        if (!ownedProfilePath(home, account.profileDir) || !isSafeIsolatedPath(path))
            return failed("Invalid profile");
        const auto current = readFileBytes(path);
        if (current == original)
            writeFileAtomic(path, auth.dump());
        else
            auth = Json::parseFileBytes(current);
    }
    if (auto error = responseError(response, false); !error.empty()) {
        if (response.status == 401 || response.status == 403 || response.status == 429 ||
            response.failure == HttpFailure::Cancelled)
            return failed(std::move(error));
        return tryCli(failed(std::move(error)));
    }
    auto quota = provider::parseUsage(account.provider, response.data);
    if (quota.windows.empty()) return tryCli(std::move(quota));
    if (quota.savedResets > 0 && !stop.stop_requested())
        readCredits(quota, codexUsageRequest(auth, stop, send, true).data, false);
    readCodexIdentity(auth, quota);
    return quota;
} catch (const std::exception&) {

    return failed("Invalid profile");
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
    if (!visibleAscii(expectedAccount)) return {};

    const auto cli = findProviderCli(ProviderKind::Codex);
    if (cli.empty()) return failed("codex CLI not found");
    const auto deadline = steadyMillis() + 20000;
    const auto result = codexRpc(
        cli, account.profileDir, stop, L"app-server --listen stdio://",
        [](const Json&, const std::wstring&) -> std::optional<std::string> {
            return "{\"method\":\"initialized\"}\n{\"id\":2,\"method\":\"account/rateLimits/read\"}";
        },
        deadline);
    if (stop.stop_requested()) return {};
    if (!result) return failed(steadyMillis() >= deadline ? "codex CLI timed out" : "Check codex CLI login");
    const auto json = Json::parse(*result);
    const auto reportedAccount = json["accountId"].stringView();
    if (!reportedAccount.empty() && reportedAccount != expectedAccount) return failed("Check codex CLI login");

    const auto& metered = json["rateLimitsByLimitId"]["codex"];
    const auto& limits = metered.kind == Json::Object ? metered : json["rateLimits"];
    AccountQuota quota;
    readWindows(quota, limits, true);
    if (quota.windows.empty()) return failed("No quota windows returned");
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
        auto lock = providerGate(ProviderKind::Codex, stop);
        if (!lock) return "Reset cancelled";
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
