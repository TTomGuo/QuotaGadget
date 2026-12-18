// core — Translate current and legacy settings and cache schemas.
// Any thread with exclusive access to the target. Parsing accepts paths as data without opening them.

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

// Legacy caches use PascalCase. Prefer the modern non-null spelling when both keys exist.
const Json& member(const Json& obj, const char* key, const char* legacyKey) {
    const auto& first = obj[key];
    return first.kind != Json::Null ? first : obj[legacyKey];
}

AccountSpec accountFrom(const Json& record) {
    const Json& kind = member(record, "provider", "Provider");
    const Json& dir = member(record, "profileDir", "ProfileDir");
    if (dir.kind != Json::String || dir.value.find('\0') != std::string::npos) bad();
    const auto name = kind.stringView();
    const auto id = kind.number(-1);
    for (const auto& [provider, label, key] : providerLabels) {
        if (name == key || name == label || id == static_cast<int>(provider))
            return {provider, utf8ToWide(dir.value)};
    }
    bad();
}

Json timestamp(int64_t epoch) {
    return epoch ? Json::str(formatIsoTimestamp(epoch)) : Json{};
}

Json nullableText(std::string_view value) {
    return value.empty() ? Json{} : Json::str(std::string(value));
}

std::optional<double> coordinate(const Json& value) {
    if (value.kind == Json::Number) return value.number();
    return {};
}
} // namespace

AppConfig::AppConfig() : AppConfig(Json::object()) {}

AppConfig::AppConfig(Json source) : original(std::make_shared<const Json>(std::move(source))) {}

AppConfig::AppConfig(AppConfig&&) noexcept = default;
AppConfig& AppConfig::operator=(AppConfig&&) noexcept = default;
AppConfig::~AppConfig() = default;

bool AppConfig::hasProvider(ProviderKind provider) const {
    return std::ranges::any_of(rows,
                               [provider](const AccountRow& row) { return row.account.provider == provider; });
}

std::vector<AccountRow>::iterator AppConfig::findAccount(const AccountSpec& account) {
    return std::ranges::find(rows, account, &AccountRow::account);
}

AppConfig parseConfigJson(std::string_view text) {
    AppConfig config(Json::parseFileBytes(text));
    const auto& root = *config.original;
    const auto& accounts = root["accounts"];
    if (root.kind != Json::Object || (accounts.kind != Json::Null && accounts.kind != Json::Array)) bad();
    config.rows.reserve(accounts.items().size());
    const Json* firstClaude = nullptr;
    for (const auto& item : accounts.items()) {
        auto account = accountFrom(item);
        // The filesystem layer validates all legacy Claude paths before keeping the first account.
        const bool claude = account.provider == ProviderKind::Claude;
        if (claude && !firstClaude) firstClaude = &item;
        if (!claude && config.findAccount(account) != config.rows.end()) bad();
        config.rows.push_back({std::move(account), {}, {config.original, claude ? firstClaude : &item}});
    }
    config.left = coordinate(root["left"]);
    config.top = coordinate(root["top"]);
    config.taskbarOffset = coordinate(root["taskbarOffset"]);
    config.alwaysOnTop = root["alwaysOnTop"].flag(true);
    config.launchAtStartup = root[startupKey].flag();
    // Older writers could leave both flags set. Docking takes precedence over floating Compact.
    if (root["taskbar"].flag())
        config.style = DisplayStyle::Taskbar;
    else if (root["collapsed"].flag(root["compact"].flag()))
        config.style = DisplayStyle::Compact;
    const double opacity = root["opacity"].number(config.opacity);
    config.opacity = static_cast<int>(std::lround(std::clamp(opacity, 0.0, 100.0)));
    config.hidden = root["hidden"].flag();
    config.autoUpdateApp = root["autoUpdateApp"].flag(root["autoUpdate"].flag(true));
    config.lastAppUpdateUtc = parseIsoTimestamp(root["lastAppUpdateUtc"].stringView());
    config.appUpdateRetryUtc = parseIsoTimestamp(root["appUpdateRetryUtc"].stringView());
    auto theme = root["theme"].stringView();
    if (theme == "dark" || theme == "light") config.theme = theme;
    return config;
}

Json serializeConfigJson(const AppConfig& config) {
    Json accounts = Json::array(config.rows.size());
    for (const AccountRow& row : config.rows) {
        Json item = row.settings ? *row.settings : Json::object(2);
        item.setString("provider", providerLabel(row.account.provider).key);
        item.set("profileDir", Json::str(wideToUtf8(row.account.profileDir)));
        accounts.push(std::move(item));
    }
    auto root = config.original->replacing("accounts", std::move(accounts));
    root.set("left", config.left ? Json::num(*config.left) : Json{});
    root.set("top", config.top ? Json::num(*config.top) : Json{});
    if (config.taskbarOffset || root["taskbarOffset"].kind != Json::Null)
        root.set("taskbarOffset", config.taskbarOffset ? Json::num(*config.taskbarOffset) : Json{});
    root.setFlag("alwaysOnTop", config.alwaysOnTop);
    root.setFlag(startupKey, config.launchAtStartup);
    root.setFlag("collapsed", config.isCompact());
    root.setNumber("opacity", config.opacity);
    if (root["compact"].kind != Json::Null) root.setFlag("compact", config.isCompact());
    if (config.isDocked() || root["taskbar"].kind != Json::Null) root.setFlag("taskbar", config.isDocked());
    root.setFlag("hidden", config.hidden);
    root.setString("theme", config.theme);
    root.setFlag("autoUpdate", config.autoUpdateApp);
    root.setFlag("autoUpdateApp", config.autoUpdateApp);
    root.set("lastAppUpdateUtc", timestamp(config.lastAppUpdateUtc));
    root.set("appUpdateRetryUtc", timestamp(config.appUpdateRetryUtc));
    return root;
}

void applyCacheJson(std::string_view text, AppConfig& config) {
    const auto cache = Json::parseFileBytes(text);
    for (const Json& entry : cache.items()) {
        try {
            auto account = accountFrom(entry["Account"]);
            // Build a detached snapshot. A bad window must not leave half of this entry installed.
            AccountQuota quota;
            quota.fetchedEpoch = parseIsoTimestamp(entry["FetchedAt"].stringView());
            quota.tier = quotaLabel(entry["Tier"].stringView());
            quota.email = quotaEmail(entry["Email"].stringView());
            const auto windows = entry["Windows"].items();
            quota.windows.reserve(windows.size());
            for (const auto& record : windows) {
                QuotaWindow window{record["Name"].stringView(), record["UsedPercent"].number(-1),
                                   parseIsoTimestamp(record["ResetsAt"].stringView())};
                if (window.name.empty() || window.usedPercent < 0 || window.usedPercent > 100) bad();
                if (quotaLabel(window.name).empty()) continue;
                quota.windows.push_back(std::move(window));
            }
            const auto& resets = entry["Resets"];
            double count = resets["Count"].number(-1);
            if (count >= 0 && count <= INT_MAX && std::floor(count) == count) {
                quota.savedResets = static_cast<int>(count);
                for (auto& date : resets["Expiries"].items())
                    if (auto expiry = parseIsoTimestamp(date.stringView())) quota.resetExpiries.push_back(expiry);
            }
            if (quota.fetchedEpoch && !quota.windows.empty()) {
                auto it = config.findAccount(account);
                if (it != config.rows.end()) it->quota = std::move(quota);
            }
        } catch (const std::exception&) {
            continue;
        }
    }
}

std::string serializeCacheJson(const AppConfig& config) {
    Json entries = Json::array(config.rows.size());
    for (const auto& row : config.rows) {
        const auto& quota = row.quota;
        if (!quota.fetchedEpoch || quota.windows.empty()) continue;
        Json entry = Json::object(6), account = Json::object(2), windows = Json::array(quota.windows.size());
        // Existing readers require numeric provider IDs and PascalCase cache keys.
        account.setNumber("Provider", static_cast<int>(row.account.provider));
        account.set("ProfileDir", Json::str(wideToUtf8(row.account.profileDir)));
        entry.set("Account", std::move(account));
        for (auto& window : quota.windows) {
            if (quotaLabel(window.name).empty()) continue;
            Json record = Json::object(3);
            record.setString("Name", window.name);
            record.setNumber("UsedPercent", window.usedPercent);
            record.set("ResetsAt", timestamp(window.resetEpoch));
            windows.push(std::move(record));
        }
        if (windows.items().empty()) continue;
        entry.set("Windows", std::move(windows));
        entry.set("Tier", nullableText(quotaLabel(quota.tier)));
        entry.set("Email", nullableText(quotaEmail(quota.email)));
        entry.set("FetchedAt", timestamp(quota.fetchedEpoch));
        Json resets;
        if (quota.savedResets >= 0) {
            resets = Json::object(2);
            Json dates = Json::array(quota.resetExpiries.size());
            for (auto expiry : quota.resetExpiries)
                dates.push(Json::str(formatIsoTimestamp(expiry)));
            resets.setNumber("Count", quota.savedResets);
            resets.set("Expiries", std::move(dates));
        }
        entry.set("Resets", std::move(resets));
        entries.push(std::move(entry));
    }
    return entries.dump();
}

bool isQuotaStale(const AccountQuota& quota, int64_t now) {
    // The boundary is exclusive. A known sample at exactly 15 minutes stays fresh. now == 0 disables
    // aging of dated samples without masking a missing fetch time.
    return !quota.fetchedEpoch || elapsedSeconds(now, quota.fetchedEpoch) > 900;
}

} // namespace qg
