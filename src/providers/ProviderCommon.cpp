#include "ProviderCommon.h"
#include <algorithm>
#include <cmath>
#include <exception>

namespace qg {

namespace {
Json parseFileBytes(std::string_view bytes) {
    if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
    return Json::parse(bytes);
}
} // namespace

bool sameAccountEmail(const std::string& a, const std::string& b) {
#ifdef __APPLE__
    return !a.empty() && std::equal(a.begin(), a.end(), b.begin(), b.end(),
                                    [](char l, char r) { return provider::lowerAscii(l) == provider::lowerAscii(r); });
#else
    return !a.empty() && !b.empty() &&
           CompareStringOrdinal(utf8ToWide(a).c_str(), -1, utf8ToWide(b).c_str(), -1, TRUE) == CSTR_EQUAL;
#endif
}

AccountQuota provider::failed(const char* reason) {
    AccountQuota q;
    q.error = reason;
    return q;
}
namespace provider {
bool visibleAscii(std::string_view s) {
    return !s.empty() && s.size() <= 65536 &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '!' && c <= '~'; });
}
bool plainText(std::string_view s) {
    return s.size() <= 320 && std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
std::string address(const Json& j) {
    auto s = j.stringView();
    auto at = s.find('@');
    if (!plainText(s) || at == 0 || at == s.npos || at + 1 == s.size() || s.find('@', at + 1) != s.npos ||
        s.find_first_of(" <>") != s.npos)
        return {};
    return std::string(s);
}
int64_t integer(const Json& j, int64_t max) {
    const double n = j.number(-1);
    return n >= 0 && n <= static_cast<double>(max) && std::floor(n) == n ? static_cast<int64_t>(n) : -1;
}
void addPercent(AccountQuota& q, std::string_view name, const Json& usage, int64_t reset) {
    auto n = usage.number(-1);
    if (n >= 0 && n <= 100) q.windows.emplace_back(name, n, reset);
}
std::string_view normalizePlan(std::string_view plan) {
    for (const auto& [id, name] : {std::pair{"pro", "Pro"},
                                   {"prolite", "Pro Lite"},
                                   {"plus", "Plus"},
                                   {"free", "Free"},
                                   {"team", "Team"},
                                   {"business", "Business"},
                                   {"enterprise", "Enterprise"},
                                   {"ultra", "Ultra"},
                                   {"ultra-lite", "Ultra Lite"}})
        if (plan == id) return name;
    return {};
}
Json readJsonFile(const std::wstring& path) {
    return parseFileBytes(readFileBytes(path));
}
std::wstring under(const wchar_t* key, std::wstring_view relative) {
    const auto root = environment(key);
    return pathRoot(root).empty() ? std::wstring{} : joinPath(root, relative);
}
} // namespace provider

#ifdef _WIN32
namespace {
std::wstring findExecutableOnPath(std::wstring_view name) {
    const auto paths = environment(L"PATH");
    std::wstring_view remaining(paths);
    while (!remaining.empty()) {
        const auto end = remaining.find(L';');
        auto dir = remaining.substr(0, end);
        if (dir.size() > 1 && dir.front() == L'"' && dir.back() == L'"')
            dir = dir.substr(1, dir.size() - 2);
        if (!pathRoot(dir).empty())
            for (auto ext : {L".exe", L".cmd"}) {
                auto path = joinPath(dir, name) + ext;
                if (fileExists(path)) return path;
            }
        if (end == remaining.npos) break;
        remaining.remove_prefix(end + 1);
    }
    return {};
}
} // namespace
#endif

SrwLock& providerGate(ProviderKind provider) {
    static constinit SrwLock gates[3];
    return gates[static_cast<size_t>(provider)];
}

#ifdef _WIN32
std::wstring provider::findProviderCli(ProviderKind p) {
    if (p == ProviderKind::Claude) return {};
    const wchar_t* name = p == ProviderKind::Codex ? L"codex" : L"agy";
    if (auto found = findExecutableOnPath(name); !found.empty()) return found;
    static constexpr struct {
        ProviderKind provider;
        RelativeToEnvironment location;
    } installs[] = {{ProviderKind::Antigravity, {L"LOCALAPPDATA", L"agy/bin/agy.exe"}},
                    {ProviderKind::Codex, {L"LOCALAPPDATA", L"OpenAI/Codex/bin/codex.exe"}},
                    {ProviderKind::Codex, {L"APPDATA", L"npm/codex.cmd"}}};
    for (const auto& [kind, location] : installs) {
        if (p != kind) continue;
        auto path = under(location.variable, location.path);
        if (fileExists(path)) return path;
    }
    return {};
}
#endif
AccountQuota provider::parseUsage(ProviderKind p, const Json& j) {
    AccountQuota q;
    if (p == ProviderKind::Codex)
        parseCodexUsage(q, j);
    else if (p == ProviderKind::Antigravity)
        parseAntigravityUsage(q, j);
    orderQuotaWindows(q);
    if (q.windows.empty()) q.error = "Quota unavailable";
    return q;
}
namespace {
std::wstring checkedCodexPath(const AccountSpec& a, bool owned) {
    if (a.provider != ProviderKind::Codex || (!owned && !isDefaultProfile(a))) return {};
    auto path = joinPath(a.profileDir, L"auth.json");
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
    const auto res = send(L"auth.openai.com", L"/oauth/token", L"Content-Type: application/json", form.dump(), stop);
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
AccountQuota provider::fetchOAuth(const AccountSpec& a, const std::wstring& home, CancelToken stop,
                                  OAuthRequest send) {
    const bool owned = ownedProfilePath(home, a.profileDir);
    const auto path = checkedCodexPath(a, owned);
    if (path.empty()) return failed("Invalid profile");
    if (!fileExists(path)) return failed("Sign in to load quota");
    const auto original = readFileBytes(path);
    auto auth = parseFileBytes(original);
    auto response = codexUsageRequest(auth, stop, send, false);
    if (response.status == 401 && owned && !stop.stop_requested()) {
        if (!exchange(auth, stop, send)) return failed("Login expired — re-login");
        if (!ownedProfilePath(home, a.profileDir) || !isSafeIsolatedPath(path)) return failed("Invalid profile");
        const auto current = readFileBytes(path);
        if (current == original)
            writeFileAtomic(path, auth.dump());
        else
            auth = parseFileBytes(current);
        response = codexUsageRequest(auth, stop, send, false);
    }
    if (response.status == 401) return failed("Login expired — re-login");
    if (response.status == 429) return failed("Rate limited — try again later");
    if (response.data.kind != Json::Object) return failed("Check login or connection");
    auto q = provider::parseUsage(a.provider, response.data);
    loadCodexResetCredits(q, auth, stop, send);
    readCodexIdentity(auth, q);
    return q;
}
std::string localEmail(const AccountSpec& a, const std::wstring& home) {
    if (a.provider == ProviderKind::Antigravity) return {};
    try {
        if (a.provider == ProviderKind::Claude) {
            if (!isDefaultProfile(a)) return {};
            const auto path = joinPath(parentPath(a.profileDir), L".claude.json");
            if (!isSafeIsolatedPath(path) || !fileExists(path)) return {};
            return provider::address(provider::readJsonFile(path)["oauthAccount"]["emailAddress"]);
        }
        const auto path = checkedCodexPath(a, ownedProfilePath(home, a.profileDir));
        if (path.empty() || !fileExists(path)) return {};
        AccountQuota q;
        provider::readCodexIdentity(provider::readJsonFile(path), q);
        return q.email;
    } catch (const std::exception&) {
        return {};
    }
}
bool login(const AccountSpec& a, const std::wstring& home, CancelToken stop) {
    try {
        SrwLockGuard lock(providerGate(a.provider), stop);
        if (stop.stop_requested() || !lock) return false;
        if (a.provider == ProviderKind::Claude) return false;
        const auto cli = provider::findProviderCli(a.provider);
        if (cli.empty()) return false;
        if (a.provider == ProviderKind::Antigravity)
            return a.profileDir.empty() && provider::authenticateAntigravity(cli, home, stop);
        if (!ownedProfilePath(home, a.profileDir)) return false;
        createDirectories(a.profileDir);
        if (!ownedProfilePath(home, a.profileDir) || !isSafeIsolatedPath(joinPath(a.profileDir, L"auth.json")))
            return false;
        return provider::signInCodex(cli, a.profileDir, stop);
    } catch (const std::exception&) {
        return false;
    }
}
bool canImport(const AccountSpec& a, CancelToken stop) {
    try {
        SrwLockGuard lock(providerGate(a.provider), stop);
        if (stop.stop_requested() || !lock) return false;
        if (!isDefaultProfile(a)) return false;
        if (a.provider == ProviderKind::Claude) return provider::hasClaudeDesktop();
        if (a.provider == ProviderKind::Codex) return fileExists(joinPath(a.profileDir, L"auth.json"));
        if (provider::hasAntigravityDesktop()) return true;
        if (provider::findProviderCli(a.provider).empty()) return false;
        const auto usage = Json::parse(provider::agyCommand(false, stop));
        return usage["status"].stringView() == "SUCCESS" && usage["command"]["name"].stringView() == "usage";
    } catch (const std::exception&) {
        return false;
    }
}

AccountQuota fetchQuota(const AccountSpec& a, const std::wstring& home, bool manual, CancelToken stop) {
    using provider::failed;
    if (stop.stop_requested()) return failed("Refresh cancelled");
    AccountQuota q;
    try {
        SrwLockGuard lock(providerGate(a.provider), stop);
        if (stop.stop_requested() || !lock) return failed("Refresh cancelled");
        if (a.provider == ProviderKind::Claude) {
            if (!isDefaultProfile(a)) return failed("Invalid profile");
            q = provider::claudeDesktopHistory(stop);
            q.email = localEmail(a, home);
        } else if (a.provider == ProviderKind::Antigravity) {
            q = provider::fetchAntigravity(manual, stop);
        } else {
            q = provider::fetchOAuth(a, home, stop);
            if (q.windows.empty() && (q.error == "Check login or connection" || q.error == "Quota unavailable")) {
                if (auto fallback = provider::fetchCodexCli(a, home, stop)) q = std::move(*fallback);
            }
        }
        if (stop.stop_requested()) return failed("Refresh cancelled");
        if (!q.fetchedEpoch && q.error.empty()) q.fetchedEpoch = nowEpochSeconds();
    } catch (const std::exception&) {
        q = failed("Check login or quota data");
    }
    if (a.provider == ProviderKind::Codex && !q.error.empty() && q.email.empty() && !stop.stop_requested())
        q.email = localEmail(a, home);
    return q;
}

} // namespace qg
