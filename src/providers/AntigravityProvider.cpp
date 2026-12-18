// providers — Map Antigravity daemon and CLI quota buckets to named pools.
// Workers hold the provider gate across live probes and tier cache access. Pure decoders need no lock.

#include "ProviderCommon.h"
#include <algorithm>
#include <array>
#include <exception>

namespace qg {

namespace {
using namespace provider;

bool enabled(const Json& record) {
    return !record["disabled"].flag() && record["enabled"].flag(true);
}

void addFraction(AccountQuota& quota, std::string_view name, const Json& bucket, bool desktop) {
    const double remainingFraction = bucket[desktop ? "remainingFraction" : "remaining_fraction"].number(-1);
    if (name.empty() || !enabled(bucket) || !(remainingFraction >= 0 && remainingFraction <= 1)) return;
    QuotaWindow window{name, 100 * (1 - remainingFraction),
                       parseIsoTimestamp(bucket[desktop ? "resetTime" : "reset_time"].stringView())};
    // A shared bucket can appear in multiple groups. Retain the most used observation for each name.
    auto it = std::ranges::find(quota.windows, name, &QuotaWindow::name);
    if (it == quota.windows.end())
        quota.windows.push_back(std::move(window));
    else if (it->usedPercent < window.usedPercent || (it->usedPercent == window.usedPercent && !it->resetEpoch))
        *it = std::move(window);
}

void groups(AccountQuota& quota, const Json& data, bool desktop) {
    for (const auto& group : data.items()) {
        auto pool = group[desktop ? "displayName" : "name"].stringView();
        if (pool == "Gemini Models" || pool == "Gemini")
            pool = "Gemini";
        else if (pool == "Claude and GPT models" || pool == "Claude" || pool == "Claude/GPT")
            pool = "Claude";
        else
            pool = {};
        for (const auto& bucket : group["buckets"].items()) {
            struct Bucket {
                std::string_view id, name;
            };

            static constexpr Bucket labels[]{{"gemini-5h", "Gemini 5h"},
                                             {"gemini-weekly", "Gemini Week"},
                                             {"3p-5h", "Claude 5h"},
                                             {"3p-weekly", "Claude Week"}};
            if (desktop) {
                const auto known = std::ranges::find(labels, bucket["bucketId"].stringView(), &Bucket::id);
                if (known != std::end(labels)) {
                    addFraction(quota, known->name, bucket, true);
                    continue;
                }
            }
            const auto period = bucket["window"].stringView();
            if (pool.empty() || period.find(' ') != period.npos) continue;
            const bool weekly = period == "weekly" || quotaPeriod(period) == QuotaPeriod::Weekly;
            if (weekly || period == "5h")
                addFraction(quota, std::string(pool) + (weekly ? " Week" : " 5h"), bucket, desktop);
        }
    }
}

std::string tierName(std::string_view name) {
    constexpr std::string_view prefix = "Google AI ";
    if (name.starts_with(prefix)) name.remove_prefix(prefix.size());
    if (name == "Ultra (5x)") return "Ultra 5×";
    if (name == "Ultra (20x)") return "Ultra 20×";
    if (name == "Google AI") return {};
    if (const auto known = normalizePlan(name); !known.empty()) return std::string(known);
    return std::string(quotaLabel(name));
}

std::string formatTier(const Json& tier) {
    auto id = tier["id"].stringView();
    if (id.size() > 8 && id.starts_with("g1-") && id.ends_with("-tier")) {
        auto name = normalizePlan(id.substr(3, id.size() - 8));
        if (!name.empty()) return std::string(name);
    }
    return tierName(tier["name"].stringView());
}

struct HubFile {
    uint64_t modified{};
    std::wstring path;
};

std::array<HubFile, 10> hubs() {
    // Bound probing to the ten newest candidates. Break timestamp ties by path for stable discovery.
    std::array<HubFile, 10> matches;
#ifdef __APPLE__
    constexpr RelativeToEnvironment roots[]{{L"HOME", L".gemini/antigravity/daemon"},
                                            {L"HOME", L"Library/Application Support/Antigravity/daemon"}};
#else
    constexpr RelativeToEnvironment roots[]{{L"USERPROFILE", L".gemini/antigravity/daemon"},
                                            {L"LOCALAPPDATA", L"Antigravity/daemon"},
                                            {L"APPDATA", L"Antigravity/daemon"}};
#endif
    for (const auto& root : roots) {
        const auto dir = under(root.variable, root.path);
        if (dir.empty() || !isSafeIsolatedPath(dir)) continue;
        visitDirectory(dir, [&](const DirectoryEntry& entry) {
            if (entry.directory || entry.reparsePoint || !entry.name.starts_with(L"hub_") ||
                !entry.name.ends_with(L".json"))
                return;
            auto path = joinPath(dir, entry.name);
            const auto position = std::ranges::find_if(matches, [&](const HubFile& match) {
                return match.path.empty() || entry.modified > match.modified ||
                       (entry.modified == match.modified && path >= match.path);
            });
            if (position != matches.end()) {
                std::move_backward(position, matches.end() - 1, matches.end());
                *position = {entry.modified, std::move(path)};
            }
        });
    }
    return matches;
}

std::string_view errorCode(const Json& data) {
    return data["error"].kind == Json::Object ? data["error"]["code"].stringView() : data["code"].stringView();
}

bool loginRequired(std::string_view code) {
    return code == "unauthenticated" || code == "permission_denied";
}

// Keep the most actionable observation across both methods, ports and candidate hubs.
struct RpcFailure {
    enum Cause { None, Empty, Invalid, Unreachable, Timeout, Rpc, Http, Login } cause{};

    unsigned long status{};

    void observe(const HttpReply& reply) {
        const auto code = errorCode(reply.data);
        if (reply.status == 401 || reply.status == 403 || loginRequired(code))
            cause = Login;
        else if (reply.status && (reply.status < 200 || reply.status >= 300)) {
            if (cause < Http) {
                cause = Http;
                status = reply.status;
            }
        } else if (reply.failure == HttpFailure::Timeout || code == "deadline_exceeded")
            cause = std::max(cause, Timeout);
        else if (reply.failure == HttpFailure::InvalidResponse ||
                 (reply.status && reply.data.kind != Json::Object))
            cause = std::max(cause, Invalid);
        else if (!reply.status || code == "unavailable")
            cause = std::max(cause, Unreachable);
        else if (!code.empty() || reply.data["error"].kind != Json::Null)
            cause = std::max(cause, Rpc);
    }

    std::string message() const {
        switch (cause) {
        case Login:
            return "Check agy login";
        case Http:
            return "Antigravity error (HTTP " + std::to_string(status) + ")";
        case Rpc:
            return "Antigravity RPC failed";
        case Invalid:
            return "Unexpected response format";
        case Empty:
            return "No quota windows returned";
        case Timeout:
            return "Antigravity request timed out";
        case Unreachable:
            return "Antigravity server unreachable";
        case None:
            return "Open Antigravity Desktop to refresh";
        }
        return {};
    }
};

Json liveHub(const std::wstring& path, RpcFailure& failure) {
    try {
        if (!isSafeIsolatedPath(path) || fileSize(path) > 65536) return {};
        auto record = readJsonFile(path);
        auto pid = integer(record["pid"], UINT32_MAX);
        if (pid <= 0 || !liveProcess(pid)) return {};
        if (!visibleAscii(record["csrfToken"].stringView()))
            failure.cause = RpcFailure::Login;
        else if (integer(record["httpPort"], 65535) <= 0 && integer(record["httpsPort"], 65535) <= 0)
            failure.cause = std::max(failure.cause, RpcFailure::Unreachable);
        else
            return record;
    } catch (const std::exception&) {
    }
    return {};
}
} // namespace

void provider::parseAntigravityUsage(AccountQuota& quota, const Json& json) {
    const bool usage = json["command"]["name"].stringView() == "usage";
    const auto& data = json["command"]["data"];
    if (usage) {
        quota.email = address(data["email"]);
        quota.tier = formatTier(data["userTier"]);
    }
    if (json["status"].stringView() == "ERROR") {
        quota.error = loginRequired(errorCode(json)) ? "Check agy login" : "agy CLI failed";
        return;
    }
    if (!usage || json["status"].stringView() != "SUCCESS" || data["groups"].kind != Json::Array) {
        quota.error = "agy CLI returned invalid data";
        return;
    }
    groups(quota, data["groups"], false);
}

AccountQuota provider::parseDaemon(const Json& summary, const Json& data) {
    AccountQuota quota;
    const auto& nested = summary["response"]["groups"];
    groups(quota, nested.kind == Json::Array ? nested : summary["groups"], true);
    const auto& status = data["userStatus"];
    quota.email = address(status["email"]);
    quota.tier = formatTier(status["userTier"]);
    if (quota.tier.empty()) quota.tier = tierName(status["planStatus"]["planInfo"]["planName"].stringView());
    if (quota.windows.empty()) {
        for (const auto& model : status["cascadeModelConfigData"]["clientModelConfigs"].items()) {
            if (!enabled(model)) continue;
            auto label = model["label"].text();
            std::ranges::transform(label, label.begin(), lowerAscii);
            if (label.starts_with("gemini") && label.find("argon") == label.npos)
                addFraction(quota, "Gemini", model["quotaInfo"], true);
            if (label.starts_with("claude") || label.starts_with("gpt"))
                addFraction(quota, "Claude", model["quotaInfo"], true);
        }
    }
    orderQuotaWindows(quota);
    if (quota.windows.empty()) quota.error = "No quota windows returned";
    return quota;
}

std::string provider::displayTier(const Json& data) {
    return formatTier(data["_meta"]["antigravity"]["tier"]);
}

namespace {
std::optional<AccountQuota> daemonQuota(CancelToken stop, RpcFailure& failure) {
    const auto deadline = steadyMillis() + 14000;
    for (const auto& hub : hubs()) {
        if (hub.path.empty() || stop.stop_requested() || steadyMillis() >= deadline) break;
        const auto record = liveHub(hub.path, failure);
        if (record.kind != Json::Object) continue;
        auto headers =
            joinText({L"Content-Type: application/json\r\nConnect-Protocol-Version: 1\r\nX-Codeium-Csrf-Token: ",
                      utf8ToWide(record["csrfToken"].stringView())});
        for (bool tls : {false, true}) {
            const auto port = integer(record[tls ? "httpsPort" : "httpPort"], 65535);
            if (port < 1 || stop.stop_requested() || steadyMillis() >= deadline) continue;
            auto rpc = [&](const wchar_t* method) {
                return loopbackRequest(static_cast<unsigned short>(port), tls,
                                       joinText({L"/exa.language_server_pb.LanguageServerService/", method}),
                                       headers,
                                       R"({"metadata":{"ideName":"antigravity",)"
                                       R"("extensionName":"quota-gadget","locale":"en"}})",
                                       stop);
            };
            auto summary = rpc(L"RetrieveUserQuotaSummary");
            auto status = rpc(L"GetUserStatus");
            auto quota = provider::parseDaemon(summary.data, status.data);
            RpcFailure current;
            current.observe(summary);
            current.observe(status);
            // Recognized daemon replies stay authoritative even when this account has no quota windows.
            if (status.data["userStatus"].kind == Json::Object || summary.data["groups"].kind == Json::Array ||
                summary.data["response"]["groups"].kind == Json::Array) {
                if (quota.windows.empty() && current.cause) quota.error = current.message();
                return quota;
            }
            if (!current.cause) current.cause = RpcFailure::Empty;
            if (current.cause > failure.cause) failure = current;
        }
    }
    return {};
}
} // namespace

bool provider::hasAntigravityDesktop() {
#ifdef __APPLE__
    const auto app = under(L"HOME", L"Applications/Antigravity.app");
    if (isSafeIsolatedPath(app) && directoryExists(app)) return true;
    const auto home = environment(L"HOME");
    constexpr auto systemApp = L"/Applications/Antigravity.app";
    if (home.starts_with(L"/Users/") && isSafeIsolatedPath(home) && isSafeIsolatedPath(systemApp) &&
        directoryExists(systemApp))
        return true;
    constexpr RelativeToEnvironment markers[]{
        {L"HOME", L"Library/Application Support/Antigravity/app_storage.json"},
        {L"HOME", L".gemini/antigravity/antigravity_state.pbtxt"}};
#else
    constexpr RelativeToEnvironment markers[]{{L"LOCALAPPDATA", L"Programs/Antigravity/Antigravity.exe"},
                                              {L"APPDATA", L"Antigravity/app_storage.json"},
                                              {L"LOCALAPPDATA", L"Antigravity/app_storage.json"},
                                              {L"USERPROFILE", L".gemini/antigravity/antigravity_state.pbtxt"}};
#endif
    for (const auto& marker : markers) {
        const auto path = under(marker.variable, marker.path);
        if (isSafeIsolatedPath(path) && fileExists(path)) return true;
    }
    return !hubs().front().path.empty();
}

namespace {
constexpr std::string_view acpHello =
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":1,"clientCapabilities":{}}})";

std::optional<std::string> sessionRequest(const Json&, const std::wstring& cwd) {
    Json request = Json::parse(R"({"jsonrpc":"2.0","id":2,"method":"session/new"})");
    Json params = Json::object();
    params.setString("cwd", wideToUtf8(cwd));
    params.set("mcpServers", Json::array());
    request.set("params", std::move(params));
    return request.dump();
}

std::optional<std::string> authRequest(const Json& result, const std::wstring&) {
    const auto& methods = result["authMethods"].items();
    if (std::none_of(methods.begin(), methods.end(),
                     [](const Json& method) { return method["id"].stringView() == "oauth-personal"; }))
        return std::nullopt;
    return R"({"jsonrpc":"2.0","id":2,"method":"authenticate","params":{"methodId":"oauth-personal"}})";
}

const RpcHandshake tierHandshake{acpHello, sessionRequest};
const RpcHandshake authHandshake{acpHello, authRequest};

#ifdef __APPLE__
constexpr auto acpArgs = L"acp --log-file /dev/null";
constexpr auto usageArgs = L"-p /usage --output-format json --log-file /dev/null";
constexpr auto tierArgs = L"acp --log-file /dev/null --include-default-customizations=false --disable-telemetry";
constexpr auto homeVariable = L"HOME";
#else
constexpr auto acpArgs = L"acp --log-file NUL";
constexpr auto usageArgs = L"-p /usage --output-format json --log-file NUL";
constexpr auto tierArgs = L"acp --log-file NUL --include-default-customizations=false --disable-telemetry";
constexpr auto homeVariable = L"USERPROFILE";
#endif

// fetchQuota holds the Antigravity provider gate throughout the lookup.
struct TierCache {
    int64_t next{};
    std::string email;
    std::string tier;
};

TierCache tierCache;
} // namespace

bool provider::authenticateAntigravity(const std::wstring& cli, const std::wstring& home, CancelToken stop) {
    if (!isSafeIsolatedPath(home)) return false;
    createDirectories(home);
    return runHiddenProcess(cli, ProcessMode::Login, home, {}, acpArgs, stop, steadyMillis() + 600000,
                            &authHandshake)
               .status == ProcessStatus::Success;
}

ProcessResult provider::agyCommand(const std::wstring& cli, bool tier, CancelToken stop) {
    if (!tier) return runHiddenProcess(cli, ProcessMode::Usage, temporaryDirectory(), {}, usageArgs, stop);
    auto dir = joinPath(temporaryDirectory(), joinText({L"QuotaGadget-", randomPathId()}));
    if (!createNewDirectory(dir)) return {};

    struct Cleanup {
        const std::wstring& dir;

        ~Cleanup() { removeTemporaryTree(dir); }
    } cleanup{dir};

    return runHiddenProcess(
        cli, ProcessMode::Usage, dir,
        {{homeVariable, dir}, {L"ANTIGRAVITY_GEMINI_DIR", L""}, {L"ANTIGRAVITY_APP_DATA_DIR", L""}}, tierArgs,
        stop, steadyMillis() + 15000, &tierHandshake);
}

AccountQuota provider::fetchAntigravity(bool manual, CancelToken stop, int64_t (*epoch)()) {
    RpcFailure failure;
    if (auto quota = daemonQuota(stop, failure)) return std::move(*quota);
    if (stop.stop_requested()) return failed("Refresh cancelled");
    const auto cli = findProviderCli(ProviderKind::Antigravity);
    if (cli.empty()) return failed(failure.message());
    const auto usage = agyCommand(cli, false, stop);
    if (stop.stop_requested()) return failed("Refresh cancelled");
    AccountQuota quota;
    if (!usage) {
        quota.error = cliError(ProviderKind::Antigravity, usage.status);
    } else {
        try {
            // Keep a valid empty reply distinct from a CLI error until the daemon evidence is ranked.
            parseAntigravityUsage(quota, Json::parse(usage.output));
            orderQuotaWindows(quota);
        } catch (const std::exception&) {
            quota = failed(cliError(ProviderKind::Antigravity, ProcessStatus::InvalidData));
        }
    }
    if (quota.windows.empty()) {
        if (quota.error.empty() || failure.cause >= RpcFailure::Unreachable) {
            failure.cause = std::max(failure.cause, RpcFailure::Empty);
            quota.error = failure.message();
        }
        return quota;
    }
    const auto& email = quota.email;
    // A tier belongs to a specific account. An anonymous or changed identity invalidates the previous label.
    if (email.empty() || email != tierCache.email) {
        tierCache.email = email;
        tierCache.tier.clear();
        tierCache.next = 0;
    }
    if (!manual && epoch() < tierCache.next) {
        if (!tierCache.tier.empty()) quota.tier = tierCache.tier;
        return quota;
    }
    std::optional<std::string> tier;
    try {
        const auto reply = agyCommand(cli, true, stop);
        if (reply) {
            const auto session = Json::parse(reply.output);
            if (session.kind == Json::Object) tier = provider::displayTier(session);
        }
    } catch (const std::exception&) {
    }
    tierCache.next = tier ? epoch() + 21600 : 0;
    if (tier) tierCache.tier = std::move(*tier);
    if (!tierCache.tier.empty()) quota.tier = tierCache.tier;
    return quota;
}

} // namespace qg
