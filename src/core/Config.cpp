#include "Config.h"
#include "core/Core.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <exception>
#include <utility>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {

namespace {
#ifdef __APPLE__
constexpr auto startupKey = "launchAtLogin";
#else
constexpr auto startupKey = "startWithWindows";
#endif

[[noreturn]] void bad() {
    fail("Invalid gadget data");
}
std::string_view key(ProviderKind p) {
    switch (p) {
    case ProviderKind::Codex:
        return "codex";
    case ProviderKind::Claude:
        return "claude";
    case ProviderKind::Antigravity:
        return "antigravity";
    }
    bad();
}
const Json& member(const Json& obj, const char* a, const char* b) {
    return obj[a].kind != Json::Null ? obj[a] : obj[b];
}
AccountSpec accountFrom(const Json& j) {
    const Json& k = member(j, "provider", "Provider");
    const Json& dir = member(j, "profileDir", "ProfileDir");
    if (dir.kind != Json::String || dir.value.find('\0') != std::string::npos) bad();
    for (ProviderKind p : {ProviderKind::Codex, ProviderKind::Claude, ProviderKind::Antigravity}) {
        if (k.stringView() == key(p) || k.stringView() == providerName(p) || k.number(-1) == static_cast<int>(p))
            return {p, utf8ToWide(dir.value)};
    }
    bad();
}
Json timestamp(int64_t epoch) {
    return epoch ? Json::str(formatIsoTimestamp(epoch)) : Json{};
}
Json nullableText(const std::string& value) {
    return value.empty() ? Json{} : Json::str(value);
}
std::optional<double> coordinate(const Json& value) {
    if (value.kind == Json::Number) return value.number();
    return {};
}
} // namespace

AppConfig::AppConfig() = default;
AppConfig::AppConfig(AppConfig&&) noexcept = default;
AppConfig& AppConfig::operator=(AppConfig&&) noexcept = default;
AppConfig::~AppConfig() = default;

bool AppConfig::hasProvider(ProviderKind provider) const {
    return std::ranges::any_of(rows, [provider](const AccountRow& row) {
        return row.account.provider == provider;
    });
}

std::vector<AccountRow>::iterator AppConfig::findAccount(const AccountSpec& account) {
    return std::ranges::find(rows, account, &AccountRow::account);
}

AppConfig parseConfigJson(std::string_view text) {
    AppConfig c;
    c.original = Json::parseFileBytes(text);
    const auto& root = c.original;
    if (root.kind != Json::Object || (root["accounts"].kind != Json::Null && root["accounts"].kind != Json::Array))
        bad();
    for (const auto& item : root["accounts"].items()) {
        auto account = accountFrom(item);
        if (account.provider != ProviderKind::Claude && c.findAccount(account) != c.rows.end()) bad();
        c.rows.push_back({std::move(account), {}});
    }
    c.left = coordinate(root["left"]);
    c.top = coordinate(root["top"]);
    c.taskbarOffset = coordinate(root["taskbarOffset"]);
    c.alwaysOnTop = root["alwaysOnTop"].flag(true);
    c.launchAtStartup = root[startupKey].flag();
    c.compact = root["collapsed"].flag(root["compact"].flag());
    c.taskbar = root["taskbar"].flag();
    if (c.taskbar) c.compact = false;
    const double opacity = root["opacity"].number(c.opacity);
    c.opacity = static_cast<int>(std::lround(std::clamp(opacity, 0.0, 100.0)));
    c.hidden = root["hidden"].flag();
    c.autoUpdateApp = root["autoUpdateApp"].flag(root["autoUpdate"].flag(true));
    c.lastAppUpdateUtc = parseIsoTimestamp(root["lastAppUpdateUtc"].stringView());
    c.appUpdateRetryUtc = parseIsoTimestamp(root["appUpdateRetryUtc"].stringView());
    auto theme = root["theme"].stringView();
    if (theme == "dark" || theme == "light") c.theme = theme;
    return c;
}
Json serializeConfigJson(const AppConfig& c) {
    Json root = c.original, accounts = Json::array();
    for (const AccountRow& row : c.rows) {
        Json item = Json::object();
        for (const Json& existing : c.original["accounts"].items()) {
            const auto previous = accountFrom(existing);
            if (previous == row.account ||
                (row.account.provider == ProviderKind::Claude && previous.provider == ProviderKind::Claude)) {
                item = existing;
                break;
            }
        }
        item.setString("provider", key(row.account.provider));
        item.setString("profileDir", wideToUtf8(row.account.profileDir));
        accounts.push(std::move(item));
    }
    root.set("accounts", std::move(accounts));
    root.set("left", c.left ? Json::num(*c.left) : Json{});
    root.set("top", c.top ? Json::num(*c.top) : Json{});
    if (c.taskbarOffset || root["taskbarOffset"].kind != Json::Null)
        root.set("taskbarOffset", c.taskbarOffset ? Json::num(*c.taskbarOffset) : Json{});
    root.setFlag("alwaysOnTop", c.alwaysOnTop);
    root.setFlag(startupKey, c.launchAtStartup);
    root.setFlag("collapsed", c.compact);
    root.setNumber("opacity", c.opacity);
    if (root["compact"].kind != Json::Null) root.setFlag("compact", c.compact);
    if (c.taskbar || root["taskbar"].kind != Json::Null) root.setFlag("taskbar", c.taskbar);
    root.setFlag("hidden", c.hidden);
    root.setString("theme", c.theme);
    root.setFlag("autoUpdate", c.autoUpdateApp);
    root.setFlag("autoUpdateApp", c.autoUpdateApp);
    root.set("lastAppUpdateUtc", timestamp(c.lastAppUpdateUtc));
    root.set("appUpdateRetryUtc", timestamp(c.appUpdateRetryUtc));
    return root;
}
void applyCacheJson(std::string_view text, AppConfig& c) {
    const auto cache = Json::parseFileBytes(text);
    for (const Json& entry : cache.items()) {
        try {
            auto account = accountFrom(entry["Account"]);
            AccountQuota q;
            q.fetchedEpoch = parseIsoTimestamp(entry["FetchedAt"].stringView());
            q.tier = entry["Tier"].text();
            q.email = entry["Email"].text();
            for (auto& w : entry["Windows"].items()) {
                QuotaWindow window{w["Name"].stringView(), w["UsedPercent"].number(-1),
                                   parseIsoTimestamp(w["ResetsAt"].stringView())};
                if (window.name.empty() || window.usedPercent < 0 || window.usedPercent > 100) bad();
                q.windows.push_back(std::move(window));
            }
            const auto& resets = entry["Resets"];
            double count = resets["Count"].number(-1);
            if (count >= 0 && count <= INT_MAX && std::floor(count) == count) {
                q.savedResets = static_cast<int>(count);
                for (auto& date : resets["Expiries"].items())
                    if (auto t = parseIsoTimestamp(date.stringView())) q.resetExpiries.push_back(t);
            }
            if (q.fetchedEpoch && !q.windows.empty()) {
                auto it = c.findAccount(account);
                if (it != c.rows.end()) it->quota = std::move(q);
            }
        } catch (const std::exception&) {
            continue;
        }
    }
}
std::string serializeCacheJson(const AppConfig& c) {
    Json entries = Json::array();
    for (const auto& row : c.rows) {
        const auto& q = row.quota;
        if (!q.fetchedEpoch || q.windows.empty()) continue;
        Json entry = Json::object(), a = Json::object(), windows = Json::array();
        // The legacy cache writer uses the default enum and property naming policies.
        a.setNumber("Provider", static_cast<int>(row.account.provider));
        a.setString("ProfileDir", wideToUtf8(row.account.profileDir));
        entry.set("Account", std::move(a));
        for (auto& w : q.windows) {
            Json win = Json::object();
            win.setString("Name", w.name);
            win.setNumber("UsedPercent", w.usedPercent);
            win.set("ResetsAt", timestamp(w.resetEpoch));
            windows.push(std::move(win));
        }
        entry.set("Windows", std::move(windows));
        entry.set("Tier", nullableText(q.tier));
        entry.set("Email", nullableText(q.email));
        entry.setString("FetchedAt", formatIsoTimestamp(q.fetchedEpoch));
        Json resets;
        if (q.savedResets >= 0) {
            resets = Json::object();
            Json dates = Json::array();
            for (auto t : q.resetExpiries) dates.push(Json::str(formatIsoTimestamp(t)));
            resets.setNumber("Count", q.savedResets);
            resets.set("Expiries", std::move(dates));
        }
        entry.set("Resets", std::move(resets));
        entries.push(std::move(entry));
    }
    return entries.dump();
}
bool isQuotaStale(const AccountQuota& q, int64_t now) {
    return !q.fetchedEpoch || now - q.fetchedEpoch > 900;
}

} // namespace qg
