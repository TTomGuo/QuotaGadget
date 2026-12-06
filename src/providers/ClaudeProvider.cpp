#include "ProviderCommon.h"
#include <exception>

namespace qg::provider {

AccountQuota historySample(const Json& history, int64_t now) {
    const auto v = integer(history["version"], 2);
    const Json* sample = nullptr;
    double newest = -1;
    if (v == 1 || v == 2)
        for (auto& s : history["samples"].items()) {
            auto t = s["t"].number(-1);
            if (t > newest) {
                newest = t;
                sample = &s;
            }
        }
    if (!sample || newest / 1000 > static_cast<double>(now + 60) || (*sample)["org"].stringView().empty())
        return failed("Quota unavailable");
    AccountQuota q;
    addPercent(q, "5h", (*sample)["u"]["fh"], 0);
    addPercent(q, "Week", (*sample)["u"]["sd"], 0);
    if (q.windows.empty()) return failed("Quota unavailable");
    q.fetchedEpoch = static_cast<int64_t>(newest / 1000);
    if (now - q.fetchedEpoch > 7200) {
        q.windows.clear();
        q.error = "Open Claude Desktop to refresh";
    }
    return q;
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
    const auto hasAsciiPrefix = [](std::wstring_view value, std::wstring_view prefix) {
        return value.size() >= prefix.size() && equalAsciiFolded(value.substr(0, prefix.size()), prefix);
    };
    const auto packages = under(L"LOCALAPPDATA", L"Packages");
    if (isSafeIsolatedPath(packages)) {
        visitDirectory(packages, [&](const DirectoryEntry& entry) {
            if (entry.directory && !entry.reparsePoint && hasAsciiPrefix(entry.name, L"Claude_"))
                dirs.push_back(joinPath(joinPath(packages, entry.name), L"LocalCache/Roaming/Claude"));
        });
    }
    const auto claudeData = under(L"LOCALAPPDATA", L"Claude-Data");
    if (isSafeIsolatedPath(claudeData)) {
        visitDirectory(claudeData, [&](const DirectoryEntry& entry) {
            if (entry.directory && !entry.reparsePoint &&
                (equalAsciiFolded(entry.name, L"claude") || hasAsciiPrefix(entry.name, L"claude_")))
                dirs.push_back(joinPath(claudeData, entry.name));
        });
    }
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
    auto best = failed("Open Claude Desktop to refresh");
    for (const auto& dir : claudeDesktopDirs()) {
        if (stop.stop_requested()) break;
        const auto path = joinPath(dir, L"plan-usage-history.json");
        try {
            if (!isSafeIsolatedPath(path) || !fileExists(path) || fileSize(path) > 4 * 1024 * 1024) continue;
            auto sample = historySample(readJsonFile(path), nowEpochSeconds());
            if (sample.fetchedEpoch > best.fetchedEpoch) best = std::move(sample);
        } catch (const std::exception&) {
        }
    }
    return best;
}

} // namespace qg::provider
