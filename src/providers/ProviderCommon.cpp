// providers — Route account operations through the appropriate provider gate and transport.
// Blocking work runs off the UI thread. Each gate serializes one provider across accounts.

#include "ProviderCommon.h"
#include <algorithm>
#include <charconv>
#include <exception>
#include <ranges>

namespace qg {

bool sameAccountEmail(const std::string& left, const std::string& right) {
#ifdef __APPLE__
    return !left.empty() && std::ranges::equal(left, right, {}, provider::lowerAscii, provider::lowerAscii);
#else
    return !left.empty() && !right.empty() &&
           CompareStringOrdinal(utf8ToWide(left).c_str(), -1, utf8ToWide(right).c_str(), -1, TRUE) == CSTR_EQUAL;
#endif
}

AccountQuota provider::failed(std::string reason) {
    AccountQuota quota;
    quota.error = std::move(reason);
    return quota;
}

namespace provider {
bool visibleAscii(std::string_view text) {
    return !text.empty() && text.size() <= 65536 &&
           std::ranges::all_of(text, [](unsigned char byte) { return byte >= '!' && byte <= '~'; });
}

bool plainText(std::string_view text) {
    // Display fields can outlive the response in cache.json. Exclude embedded headers, cookie
    // assignments, markup and serialized objects even when they arrive in a valid JSON string.
    return text.size() <= 320 && text.find_first_of("<>{}[]\":=") == text.npos &&
           !std::ranges::equal(text.substr(0, 7), std::string_view("bearer "), {}, lowerAscii) &&
           std::ranges::none_of(text, [](unsigned char byte) { return byte < 32 || byte == 127; });
}

std::string address(const Json& json) {
    auto text = json.stringView();
    auto at = text.find('@');
    if (!plainText(text) || at == 0 || at == text.npos || at + 1 == text.size() ||
        text.find('@', at + 1) != text.npos || text.find(' ') != text.npos)
        return {};
    return std::string(text);
}

int64_t integer(const Json& json, int64_t max) {
    if (json.kind != Json::Number || max < 0) return -1;
    const std::string_view token = json.value;
    const auto* end = token.data() + token.size();
    int64_t result;
    const auto parsed = std::from_chars(token.data(), end, result);
    if (parsed.ptr == end) return parsed.ec == std::errc{} && result >= 0 && result <= max ? result : -1;

    // JSON preserves the validated spelling. Move the decimal point without rounding through binary64.
    const auto marker = token.find_first_of("eE");
    const auto mantissa = token.substr(0, marker);
    if (mantissa.find_first_not_of("0.", token.starts_with('-') ? 1 : 0) == token.npos) return 0;
    if (token.starts_with('-')) return -1;
    auto places = static_cast<int64_t>(std::min(mantissa.find('.'), mantissa.size()));
    if (marker != token.npos) {
        auto exponent = token.substr(marker + 1);
        if (exponent.starts_with('+')) exponent.remove_prefix(1);
        int64_t shift;
        const auto parsedShift = std::from_chars(exponent.data(), end, shift);
        if (parsedShift.ec != std::errc{} || parsedShift.ptr != end || shift < -places ||
            shift > INT64_MAX - places)
            return -1;
        places += shift;
    }
    result = 0;
    for (const auto c : mantissa) {
        if (c == '.') continue;
        if (places == 0) {
            if (c != '0') return -1;
            continue;
        }
        const int digit = c - '0';
        if (digit < 0 || digit > 9 || result > (INT64_MAX - digit) / 10) return -1;
        result = result * 10 + digit;
        --places;
    }
    // A nonzero mantissa reaches the bound after at most 19 multiplications, even for a huge exponent.
    while (places > 0) {
        if (result > max / 10) return -1;
        result *= 10;
        --places;
    }
    return result <= max ? result : -1;
}

void addPercent(AccountQuota& quota, std::string_view name, const Json& usage, int64_t reset) {
    auto value = usage.number(-1);
    if (value >= 0 && value <= 100) quota.windows.emplace_back(name, value, reset);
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

std::unique_lock<std::mutex> providerGate(ProviderKind provider, CancelToken stop) {
    // The stable ProviderKind ordinal selects the credential and tier-cache serialization domain.
    static constinit std::mutex gates[std::size(providerLabels)];
    const auto index = providerIndex(provider);
    while (!stop.stop_requested()) {
        std::unique_lock lock(gates[index], std::try_to_lock);
        if (stop.stop_requested()) break;
        if (lock) return lock;
        if (stop.wait(25)) break;
    }
    return {};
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

std::wstring provider::findProviderCli(ProviderKind kind) {
    if (kind == ProviderKind::Claude) return {};
    const auto name = kind == ProviderKind::Codex ? L"codex" : L"agy";
#ifdef _WIN32
    if (auto found = findExecutableOnPath(environment(L"PATH"), name); !found.empty()) return found;

    static constexpr struct {
        ProviderKind provider;
        RelativeToEnvironment location;
    } installs[] = {{ProviderKind::Antigravity, {L"LOCALAPPDATA", L"agy/bin/agy.exe"}},
                    {ProviderKind::Codex, {L"LOCALAPPDATA", L"OpenAI/Codex/bin/codex.exe"}},
                    {ProviderKind::Codex, {L"APPDATA", L"npm/codex.cmd"}}};

    for (const auto& [installedKind, location] : installs) {
        if (kind != installedKind) continue;
        auto path = under(location.variable, location.path);
        if (fileExists(path)) return path;
    }
    return {};
#else
    const auto home = environment(L"HOME");
    const bool useSystemPaths =
        kind != ProviderKind::Antigravity || (home.starts_with(L"/Users/") && isSafeIsolatedPath(home));
    const auto cli = findExecutableOnPath(useSystemPaths ? cliSearchPath() : environment(L"PATH"), name);
    if (!cli.empty()) return cli;
    if (kind == ProviderKind::Antigravity) {
        auto local = under(L"HOME", L".antigravity/bin/agy");
        if (isExecutable(local)) return local;
        if (!useSystemPaths) return {};
    }
    const std::wstring bundled = kind == ProviderKind::Codex
                                     ? L"/Applications/Codex.app/Contents/Resources/codex"
                                     : L"/Applications/Antigravity.app/Contents/Resources/app/bin/agy";
    return isExecutable(bundled) ? bundled : std::wstring{};
#endif
}

AccountQuota provider::parseUsage(ProviderKind kind, const Json& json) {
    AccountQuota quota;
    if (kind == ProviderKind::Codex)
        parseCodexUsage(quota, json);
    else if (kind == ProviderKind::Antigravity)
        parseAntigravityUsage(quota, json);
    orderQuotaWindows(quota);
    if (quota.windows.empty() && quota.error.empty())
        quota.error =
            kind == ProviderKind::Antigravity ? "No quota windows returned" : "Unexpected response format";
    return quota;
}

std::string localEmail(const AccountSpec& account, const std::wstring& home) {
    if (account.provider == ProviderKind::Antigravity) return {};
    try {
        if (account.provider == ProviderKind::Claude) {
            if (!isDefaultProfile(account)) return {};
            const auto path = joinPath(parentPath(account.profileDir), L".claude.json");
            if (!isSafeIsolatedPath(path) || !fileExists(path)) return {};
            // oauthAccount supplies an email label only. Never retrieve a Claude token or open Keychain.
            return provider::address(provider::readJsonFile(path)["oauthAccount"]["emailAddress"]);
        }
        return provider::localCodexEmail(account, home);
    } catch (const std::exception&) {
        return {};
    }
}

bool login(const AccountSpec& account, const std::wstring& home, CancelToken stop) {
    try {
        auto lock = providerGate(account.provider, stop);
        if (!lock) return false;
        if (account.provider == ProviderKind::Claude) return false;
        const auto cli = provider::findProviderCli(account.provider);
        if (cli.empty()) return false;
        if (account.provider == ProviderKind::Antigravity)
            return account.profileDir.empty() && provider::authenticateAntigravity(cli, home, stop);
        if (!ownedProfilePath(home, account.profileDir)) return false;
        createDirectories(account.profileDir);
        if (!ownedProfilePath(home, account.profileDir) ||
            !isSafeIsolatedPath(joinPath(account.profileDir, L"auth.json")))
            return false;
        return provider::signInCodex(cli, account.profileDir, stop);
    } catch (const std::exception&) {
        return false;
    }
}

bool canImport(const AccountSpec& account, CancelToken stop) {
    try {
        auto lock = providerGate(account.provider, stop);
        if (!lock) return false;
        if (!isDefaultProfile(account)) return false;
        if (account.provider == ProviderKind::Claude) return provider::hasClaudeDesktop();
        if (account.provider == ProviderKind::Codex) return fileExists(joinPath(account.profileDir, L"auth.json"));
        if (provider::hasAntigravityDesktop()) return true;
        const auto cli = provider::findProviderCli(account.provider);
        if (cli.empty()) return false;
        const auto usage = Json::parse(provider::agyCommand(cli, false, stop));
        return usage["status"].stringView() == "SUCCESS" && usage["command"]["name"].stringView() == "usage";
    } catch (const std::exception&) {
        return false;
    }
}

AccountQuota fetchQuota(const AccountSpec& account, const std::wstring& home, bool manual, CancelToken stop) {
    using provider::failed;
    if (stop.stop_requested()) return failed("Refresh cancelled");
    AccountQuota quota;
    try {
        auto lock = providerGate(account.provider, stop);
        if (!lock) return failed("Refresh cancelled");
        if (account.provider == ProviderKind::Claude) {
            if (!isDefaultProfile(account)) return failed("Invalid profile");
            quota = provider::claudeDesktopHistory(stop);
            quota.email = localEmail(account, home);
        } else if (account.provider == ProviderKind::Antigravity) {
            quota = provider::fetchAntigravity(manual, stop);
        } else {
            quota = provider::fetchOAuth(account, home, stop, httpsRequest, provider::fetchCodexCli);
        }
        if (stop.stop_requested()) return failed("Refresh cancelled");
        if (!quota.fetchedEpoch && quota.error.empty()) quota.fetchedEpoch = nowEpochSeconds();
    } catch (const std::exception&) {
        if (stop.stop_requested()) return failed("Refresh cancelled");
        quota = failed(account.provider == ProviderKind::Claude        ? "Claude data unreadable"
                       : account.provider == ProviderKind::Antigravity ? "Unexpected response format"
                                                                       : "Invalid profile");
    }
    if (account.provider == ProviderKind::Codex && !quota.error.empty() && quota.email.empty() &&
        !stop.stop_requested())
        quota.email = localEmail(account, home);
    return quota;
}

} // namespace qg
