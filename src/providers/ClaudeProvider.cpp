// providers — Read the newest usable sample written by Claude Desktop on this machine.
// Worker thread. History timestamps are milliseconds, while returned fetch times are Unix seconds.

#include "ProviderCommon.h"
#include <exception>

namespace qg::provider {

namespace {
constexpr auto unreadable = "Claude data unreadable";
constexpr auto unavailable = "Claude quota unavailable";
constexpr auto openDesktop = "Open Claude Desktop to refresh";
} // namespace

AccountQuota historySample(const Json& history, int64_t now) {
    const auto version = integer(history["version"], 2);
    if ((version != 1 && version != 2) || history["samples"].kind != Json::Array) return failed(unreadable);
    if (history["samples"].items().empty()) return failed(unavailable);
    const Json* sample = nullptr;
    double newest = -1;
    for (auto& candidate : history["samples"].items()) {
        auto timestamp = candidate["t"].number(-1);
        if (timestamp >= 0 && timestamp > newest) {
            newest = timestamp;
            sample = &candidate;
        }
    }
    // Desktop timestamps are milliseconds. Allow 60 seconds of positive clock skew and require an organization.
    const double seconds = newest / 1000;
    if (!sample || seconds >= 0x1p63 || seconds > static_cast<double>(afterSeconds(now, 60)) ||
        (*sample)["org"].kind != Json::String)
        return failed(unreadable);
    if ((*sample)["org"].stringView().empty()) return failed("Check Claude Desktop login");
    AccountQuota quota;
    addPercent(quota, "5h", (*sample)["u"]["fh"], 0);
    addPercent(quota, "Week", (*sample)["u"]["sd"], 0);
    if (quota.windows.empty()) return failed(unavailable);
    quota.fetchedEpoch = static_cast<int64_t>(seconds);
    // After two hours Desktop must supply a new observation. This cutoff is separate from the UI stale badge.
    if (elapsedSeconds(now, quota.fetchedEpoch) > 7200) {
        quota.windows.clear();
        quota.error = openDesktop;
    }
    return quota;
}

namespace {
std::vector<std::wstring> claudeDesktopDirs() {
    std::vector<std::wstring> dirs;
#ifdef __APPLE__
    auto standard = under(L"HOME", L"Library/Application Support/Claude");
#else
    auto standard = under(L"APPDATA", L"Claude");
#endif
    if (!standard.empty()) dirs.push_back(std::move(standard));
#ifdef _WIN32
    const auto collect = [&](const wchar_t* folder, bool packages) {
        const auto dir = under(L"LOCALAPPDATA", folder);
        if (!isSafeIsolatedPath(dir)) return;
        visitDirectory(dir, [&](const DirectoryEntry& entry) {
            if (!entry.directory || entry.reparsePoint) return;
            constexpr std::wstring_view prefix = L"claude_";
            if (!equalAsciiFolded(entry.name.substr(0, prefix.size()), prefix) &&
                (packages || !equalAsciiFolded(entry.name, L"claude")))
                return;
            auto path = joinPath(dir, entry.name);
            dirs.push_back(packages ? joinPath(path, L"LocalCache/Roaming/Claude") : std::move(path));
        });
    };
    collect(L"Packages", true);
    collect(L"Claude-Data", false);
#endif
    return dirs;
}
} // namespace

bool hasClaudeDesktop() {
    for (const auto& dir : claudeDesktopDirs()) {
        for (const auto marker : {L"plan-usage-history.json", L"config.json", L"claude_desktop_config.json"}) {
            const auto path = joinPath(dir, marker);
            if (isSafeIsolatedPath(path) && fileExists(path)) return true;
        }
    }
    return false;
}

AccountQuota claudeDesktopHistory(CancelToken stop) {
    auto best = failed(openDesktop);
    bool found = false;
    for (const auto& dir : claudeDesktopDirs()) {
        if (stop.stop_requested()) return failed("Refresh cancelled");
        // This local history is the only quota source. No network, OAuth or Keychain fallback is permitted.
        const auto path = joinPath(dir, L"plan-usage-history.json");
        try {
            if (!isSafeIsolatedPath(path) || !fileExists(path)) continue;
            auto sample = fileSize(path) > 4 * 1024 * 1024 ? failed(unreadable)
                                                           : historySample(readJsonFile(path), nowEpochSeconds());
            if (!found || sample.fetchedEpoch > best.fetchedEpoch) best = std::move(sample);
            found = true;
        } catch (const std::exception&) {
            if (!found) best = failed(unreadable);
        }
    }
    return best;
}

} // namespace qg::provider
