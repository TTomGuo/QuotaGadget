// core — Persistent preferences and account snapshots, independent of filesystem policy.
// The caller owns each configuration. Positions use logical units and times use Unix seconds.

#pragma once
#include "Json.h"
#include "Types.h"
#include <optional>

namespace qg {

// Taskbar also names the macOS Menu Bar preference. A transient flyout leaves this value unchanged.
enum class DisplayStyle { Normal, Compact, Taskbar };

// Movable owner of rows in display order. Mutating the vector invalidates borrowed row pointers and indices.
struct AppConfig {
    std::vector<AccountRow> rows;
    // Floating origin is relative to the primary screen in DIPs or points, with positive y downward.
    // A missing coordinate requests default placement. taskbarOffset is horizontal from the placement bounds.
    std::optional<double> left, top, taskbarOffset;
    bool alwaysOnTop = true, launchAtStartup = false, hidden = false;
    bool compact = false;
    bool taskbar = false;
    // Percent in [0, 100]. The default is also where AppKit reaches full material opacity.
    static constexpr int defaultOpacity = 88;
    int opacity = defaultOpacity;
    bool autoUpdateApp = true;
    // UTC seconds. Zero means no completed check or no pending retry, respectively.
    int64_t lastAppUpdateUtc{}, appUpdateRetryUtc{};
    std::string theme = "auto";
    // Preserve unknown settings, including per-account fields, across load, reorder and save.
    Json original = Json::object();
    AppConfig();
    AppConfig(AppConfig&&) noexcept;
    AppConfig& operator=(AppConfig&&) noexcept;
    ~AppConfig();
    bool hasProvider(ProviderKind) const;
    // Returns rows.end() for a missing provider/profile pair. Never cache this iterator across edits.
    std::vector<AccountRow>::iterator findAccount(const AccountSpec&);

    // Docking wins if a legacy file sets both flags. setDisplayStyle keeps them mutually exclusive.
    DisplayStyle displayStyle() const {
        return taskbar ? DisplayStyle::Taskbar : compact ? DisplayStyle::Compact : DisplayStyle::Normal;
    }

    void setDisplayStyle(DisplayStyle style) {
        taskbar = style == DisplayStyle::Taskbar;
        compact = style == DisplayStyle::Compact;
    }

    bool lightTheme(bool appsUseLightTheme) const {
        return theme == "light" || (theme == "auto" && appsUseLightTheme);
    }
};

// Invalid settings throw. Profile ownership and legacy Claude migration require the filesystem layer.
AppConfig parseConfigJson(std::string_view text);
Json serializeConfigJson(const AppConfig&);
// Only matching accounts are populated. Malformed rows are skipped independently of their neighbors.
void applyCacheJson(std::string_view text, AppConfig&);
// Persist dated windows only. Neither transient errors nor a live Codex account ID is serialized.
std::string serializeCacheJson(const AppConfig&);
// A missing sample time is stale. With a dated observation, only ages strictly over 900 seconds qualify.
// An unknown clock (now == 0) suppresses age-based staleness for positive timestamps.
bool isQuotaStale(const AccountQuota&, int64_t now);

} // namespace qg
