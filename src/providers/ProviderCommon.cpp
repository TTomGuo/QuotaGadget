#include "ProviderCommon.h"
#include <algorithm>
#include <cmath>
#include <exception>
#include <ranges>

namespace qg {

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
           std::ranges::all_of(s, [](unsigned char c) { return c >= '!' && c <= '~'; });
}
bool plainText(std::string_view s) {
    return s.size() <= 320 && std::ranges::none_of(s, [](unsigned char c) { return c < 32 || c == 127; });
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
    return Json::parseFileBytes(readFileBytes(path));
}
std::wstring under(const wchar_t* key, std::wstring_view relative) {
    const auto root = environment(key);
    return pathRoot(root).empty() ? std::wstring{} : joinPath(root, relative);
}
} // namespace provider

SrwLock& providerGate(ProviderKind provider) {
    static constinit SrwLock gates[3];
    return gates[static_cast<size_t>(provider)];
}

namespace {
std::wstring findExecutableOnPath(std::wstring_view path, std::wstring_view name) {
#ifdef _WIN32
    constexpr auto separator = L';';
#else
    constexpr auto separator = L':';
#endif
    for (const auto part : path | std::views::split(separator)) {
        std::wstring_view dir(part.begin(), part.end());
#ifdef _WIN32
        if (dir.size() > 1 && dir.front() == L'"' && dir.back() == L'"') dir = dir.substr(1, dir.size() - 2);
        if (pathRoot(dir).empty()) continue;
        for (auto ext : {L".exe", L".cmd"}) {
            auto candidate = joinPath(dir, name) + ext;
            if (fileExists(candidate)) return candidate;
        }
#else
        if (!dir.starts_with(L'/')) continue;
        auto candidate = joinPath(dir, name);
        if (isExecutable(candidate)) return candidate;
#endif
    }
    return {};
}
} // namespace

std::wstring provider::findProviderCli(ProviderKind p) {
    if (p == ProviderKind::Claude) return {};
    const auto name = p == ProviderKind::Codex ? L"codex" : L"agy";
#ifdef _WIN32
    if (auto found = findExecutableOnPath(environment(L"PATH"), name); !found.empty()) return found;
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
#else
    const auto home = environment(L"HOME");
    const bool useSystemPaths = p != ProviderKind::Antigravity ||
                                (home.starts_with(L"/Users/") && isSafeIsolatedPath(home));
    const auto cli = findExecutableOnPath(useSystemPaths ? cliSearchPath() : environment(L"PATH"), name);
    if (!cli.empty()) return cli;
    if (p == ProviderKind::Antigravity) {
        auto local = under(L"HOME", L".antigravity/bin/agy");
        if (isExecutable(local)) return local;
        if (!useSystemPaths) return {};
    }
    const std::wstring bundled = p == ProviderKind::Codex ? L"/Applications/Codex.app/Contents/Resources/codex"
                                       : L"/Applications/Antigravity.app/Contents/Resources/app/bin/agy";
    return isExecutable(bundled) ? bundled : std::wstring{};
#endif
}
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
std::string localEmail(const AccountSpec& a, const std::wstring& home) {
    if (a.provider == ProviderKind::Antigravity) return {};
    try {
        if (a.provider == ProviderKind::Claude) {
            if (!isDefaultProfile(a)) return {};
            const auto path = joinPath(parentPath(a.profileDir), L".claude.json");
            if (!isSafeIsolatedPath(path) || !fileExists(path)) return {};
            return provider::address(provider::readJsonFile(path)["oauthAccount"]["emailAddress"]);
        }
        return provider::localCodexEmail(a, home);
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
        const auto cli = provider::findProviderCli(a.provider);
        if (cli.empty()) return false;
        const auto usage = Json::parse(provider::agyCommand(cli, false, stop));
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
