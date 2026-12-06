#include "ProviderCommon.h"
#include "platform/Process.h"
#include <algorithm>
#include <array>
#include <exception>

namespace qg {

namespace {
using namespace provider;
bool enabled(const Json& j) {
    return !j["disabled"].flag() && j["enabled"].flag(true);
}
void addFraction(AccountQuota& q, std::string_view name, const Json& bucket, bool desktop) {
    const double n = bucket[desktop ? "remainingFraction" : "remaining_fraction"].number(-1);
    if (name.empty() || !enabled(bucket) || !(n >= 0 && n <= 1)) return;
    QuotaWindow w{name, 100 * (1 - n),
                  parseIsoTimestamp(bucket[desktop ? "resetTime" : "reset_time"].stringView())};
    auto it = std::ranges::find(q.windows, name, &QuotaWindow::name);
    if (it == q.windows.end())
        q.windows.push_back(std::move(w));
    else if (it->usedPercent < w.usedPercent || (it->usedPercent == w.usedPercent && !it->resetEpoch))
        *it = std::move(w);
}
void groups(AccountQuota& q, const Json& data, bool desktop) {
    for (const auto& group : data.items()) {
        auto pool = group[desktop ? "displayName" : "name"].stringView();
        if (pool == "Gemini Models")
            pool = "Gemini";
        else if (pool == "Claude and GPT models")
            pool = "Claude";
        else if (desktop || !plainText(pool))
            pool = {};
        for (const auto& b : group["buckets"].items()) {
            auto id = b["bucketId"].stringView();
            auto period = b["window"].stringView();
            std::string_view name;
            if (desktop && id == "gemini-5h")
                name = "Gemini 5h";
            else if (desktop && id == "gemini-weekly")
                name = "Gemini Week";
            else if (desktop && id == "3p-5h")
                name = "Claude 5h";
            else if (desktop && id == "3p-weekly")
                name = "Claude Week";
            else if (!pool.empty() && (period == "5h" || period == "weekly" ||
                                       (!desktop && !period.empty() && plainText(period)))) {
                std::string qualified(pool);
                qualified += ' ';
                qualified += period == "weekly" ? "Week" : period;
                addFraction(q, qualified, b, desktop);
            }
            if (!name.empty()) addFraction(q, name, b, desktop);
        }
    }
}
std::string formatTier(const Json& tier) {
    auto id = tier["id"].stringView();
    if (id.size() > 8 && id.starts_with("g1-") && id.ends_with("-tier")) {
        auto name = normalizePlan(id.substr(3, id.size() - 8));
        if (!name.empty()) return std::string(name);
    }
    auto name = tier["name"].text();
    constexpr std::string_view prefix = "Google AI ";
    if (name.starts_with(prefix)) name.erase(0, prefix.size());
    if (!plainText(name) || name == "Google AI") return {};
    if (name == "Ultra (5x)") return "Ultra 5×";
    if (name == "Ultra (20x)") return "Ultra 20×";
    return name;
}
struct HubFile {
    uint64_t modified{};
    std::wstring path;
};
std::array<HubFile, 10> hubs() {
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
Json liveHub(const std::wstring& path) {
    try {
        if (!isSafeIsolatedPath(path) || fileSize(path) > 65536) return {};
        auto j = readJsonFile(path);
        auto pid = integer(j["pid"], UINT32_MAX);
        if (pid <= 0 || !visibleAscii(j["csrfToken"].stringView()) ||
            (integer(j["httpPort"], 65535) <= 0 && integer(j["httpsPort"], 65535) <= 0))
            return {};
        if (liveProcess(pid)) return j;
    } catch (const std::exception&) {
    }
    return {};
}
} // namespace
void provider::parseAntigravityUsage(AccountQuota& quota, const Json& json) {
    if (json["status"].stringView() != "SUCCESS" || json["command"]["name"].stringView() != "usage") return;
    const auto& data = json["command"]["data"];
    quota.email = address(data["email"]);
    groups(quota, data["groups"], false);
}

AccountQuota provider::parseDaemon(const Json& summary, const Json& data) {
    AccountQuota q;
    const auto& nested = summary["response"]["groups"];
    groups(q, nested.kind == Json::Array ? nested : summary["groups"], true);
    const auto& status = data["userStatus"];
    q.email = address(status["email"]);
    q.tier = formatTier(status["userTier"]);
    if (q.tier.empty()) {
        auto plan = status["planStatus"]["planInfo"]["planName"].text();
        if (plainText(plan)) q.tier = std::move(plan);
    }
    if (q.windows.empty()) {
        for (const auto& m : status["cascadeModelConfigData"]["clientModelConfigs"].items()) {
            if (!enabled(m)) continue;
            auto label = m["label"].text();
#ifdef __APPLE__
            std::transform(label.begin(), label.end(), label.begin(), lowerAscii);
#else
            CharLowerBuffA(label.data(), static_cast<DWORD>(label.size()));
#endif
            if (label.starts_with("gemini") && label.find("argon") == label.npos)
                addFraction(q, "Gemini", m["quotaInfo"], true);
            if (label.starts_with("claude") || label.starts_with("gpt"))
                addFraction(q, "Claude", m["quotaInfo"], true);
        }
    }
    orderQuotaWindows(q);
    if (q.windows.empty()) q.error = "Quota unavailable";
    return q;
}
std::string provider::displayTier(const Json& data) {
    return formatTier(data["_meta"]["antigravity"]["tier"]);
}
namespace {
std::optional<AccountQuota> daemonQuota(CancelToken stop) {
    const auto deadline = steadyMillis() + 14000;
    for (const auto& f : hubs()) {
        if (f.path.empty() || stop.stop_requested() || steadyMillis() >= deadline) break;
        const auto j = liveHub(f.path);
        if (j.kind != Json::Object) continue;
        auto headers =
            joinText({L"Content-Type: application/json\r\nConnect-Protocol-Version: 1\r\nX-Codeium-Csrf-Token: ",
                      utf8ToWide(j["csrfToken"].stringView())});
        for (bool tls : {false, true}) {
            const auto port = integer(j[tls ? "httpsPort" : "httpPort"], 65535);
            if (port < 1 || stop.stop_requested() || steadyMillis() >= deadline) continue;
            auto rpc = [&](const wchar_t* method) {
                return loopbackRequest(
                           static_cast<unsigned short>(port), tls,
                           joinText({L"/exa.language_server_pb.LanguageServerService/", method}), headers,
                           R"({"metadata":{"ideName":"antigravity","extensionName":"quota-gadget","locale":"en"}})",
                           stop)
                    .data;
            };
            auto summary = rpc(L"RetrieveUserQuotaSummary");
            auto status = rpc(L"GetUserStatus");
            auto q = provider::parseDaemon(summary, status);
            // Recognized daemon replies stay authoritative even when this account has no quota windows.
            if (status["userStatus"].kind == Json::Object || summary["groups"].kind == Json::Array ||
                summary["response"]["groups"].kind == Json::Array)
                return q;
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
    if (home.starts_with(L"/Users/") && isSafeIsolatedPath(home) &&
        isSafeIsolatedPath(systemApp) && directoryExists(systemApp)) return true;
    constexpr RelativeToEnvironment markers[]{{L"HOME", L"Library/Application Support/Antigravity/app_storage.json"},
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
    params.set("cwd", Json::str(wideToUtf8(cwd)));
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
    return runHiddenProcess(cli, ProcessMode::Login, home, {}, acpArgs, stop,
                            steadyMillis() + 600000, &authHandshake)
        .has_value();
}

std::string provider::agyCommand(bool tier, CancelToken stop) {
    const auto cli = findProviderCli(ProviderKind::Antigravity);
    if (!tier)
        return runHiddenProcess(cli, ProcessMode::Usage, temporaryDirectory(), {}, usageArgs, stop)
            .value_or("");
    auto dir = joinPath(temporaryDirectory(), joinText({L"QuotaGadget-", randomPathId()}));
    if (!createNewDirectory(dir)) return {};
    struct Cleanup {
        const std::wstring& dir;
        ~Cleanup() { removeTemporaryTree(dir); }
    } cleanup{dir};
    return runHiddenProcess(
               cli, ProcessMode::Usage, dir,
               {{homeVariable, dir}, {L"ANTIGRAVITY_GEMINI_DIR", L""}, {L"ANTIGRAVITY_APP_DATA_DIR", L""}},
               tierArgs, stop,
               steadyMillis() + 15000, &tierHandshake)
        .value_or("");
}
AccountQuota provider::fetchAntigravity(bool manual, CancelToken stop, int64_t (*epoch)()) {
    if (auto q = daemonQuota(stop)) return std::move(*q);
    if (stop.stop_requested()) return failed("Refresh cancelled");
    if (provider::findProviderCli(ProviderKind::Antigravity).empty())
        return failed("Open Antigravity Desktop to refresh");
    const auto usage = provider::agyCommand(false, stop);
    if (usage.empty()) return failed("Check agy login or connection");
    auto q = provider::parseUsage(ProviderKind::Antigravity, Json::parse(usage));
    const auto& email = q.email;
    if (!q.error.empty()) return q;
    if (email.empty() || email != tierCache.email) {
        tierCache.email = email;
        tierCache.tier.clear();
        tierCache.next = 0;
    }
    if (!manual && epoch() < tierCache.next) {
        q.tier = tierCache.tier;
        return q;
    }
    std::optional<std::string> tier;
    try {
        const auto reply = provider::agyCommand(true, stop);
        if (!reply.empty()) {
            const auto session = Json::parse(reply);
            if (session.kind == Json::Object) tier = provider::displayTier(session);
        }
    } catch (const std::exception&) {
    }
    tierCache.next = tier ? epoch() + 21600 : 0;
    if (tier) tierCache.tier = std::move(*tier);
    q.tier = tierCache.tier;
    return q;
}

} // namespace qg
