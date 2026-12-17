#pragma once
#include "Json.h"
#include "Types.h"
#include <optional>

namespace qg {

enum class DisplayStyle { Normal, Compact, Taskbar };

struct AppConfig {
    std::vector<AccountRow> rows;
    std::optional<double> left, top, taskbarOffset;
    bool alwaysOnTop = true, launchAtStartup = false, hidden = false;
    bool compact = false;
    bool taskbar = false;
    static constexpr int defaultOpacity = 88;
    int opacity = defaultOpacity;
    bool autoUpdateApp = true;
    int64_t lastAppUpdateUtc{}, appUpdateRetryUtc{};
    std::string theme = "auto";
    Json original = Json::object();
    AppConfig();
    AppConfig(AppConfig&&) noexcept;
    AppConfig& operator=(AppConfig&&) noexcept;
    ~AppConfig();
    bool hasProvider(ProviderKind) const;
    std::vector<AccountRow>::iterator findAccount(const AccountSpec&);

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

AppConfig parseConfigJson(std::string_view text);
Json serializeConfigJson(const AppConfig&);
void applyCacheJson(std::string_view text, AppConfig&);
std::string serializeCacheJson(const AppConfig&);
bool isQuotaStale(const AccountQuota&, int64_t now);

} // namespace qg
