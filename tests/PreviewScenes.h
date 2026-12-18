#pragma once

#include "ui/Layout.h"
#include <ctime>

namespace qg {

inline void populatePreviewSample(AppConfig& config, View& view) {
    std::tm local{};
    local.tm_year = 126;
    local.tm_mon = 2;
    local.tm_mday = 18;
    local.tm_hour = 17;
    local.tm_min = 28;
    local.tm_isdst = -1;
    view.now = static_cast<int64_t>(std::mktime(&local));
    const auto now = view.now;
    const auto sample = [now](ProviderKind provider, std::vector<QuotaWindow> windows, std::string tier,
                              std::string email) {
        AccountRow row;
        row.account.provider = provider;
        row.quota.windows = std::move(windows);
        row.quota.tier = std::move(tier);
        row.quota.email = std::move(email);
        row.quota.fetchedEpoch = now;
        return row;
    };
    auto codex = sample(ProviderKind::Codex, {{"5h", 14, now + 17280}, {"Week", 34, now + 597600}}, "Pro",
                        "alex@example.com");
    codex.quota.savedResets = 2;
    codex.quota.resetExpiries = {now + 86400 * 7, now + 86400 * 14};
    config.rows.push_back(std::move(codex));
    config.rows.push_back(sample(ProviderKind::Claude, {{"5h", 62, now + 7980}, {"Week", 18, now + 363600}},
                                 "Max 5×", "studio@example.com"));
    config.rows.push_back(sample(ProviderKind::Antigravity,
                                 {{"Gemini 5h", 8, now + 10980},
                                  {"Gemini Week", 26, now + 532800},
                                  {"Claude 5h", 83, now + 3120},
                                  {"Claude Week", 94, now + 342000}},
                                 "Ultra", "orbit@example.com"));
}

template <class Save, class Menu> void renderStressPreviews(Save save, Menu menu) {
    AppConfig config;
    View view;
    populatePreviewSample(config, view);
    auto& rows = config.rows;
    rows[0].quota.email = rows[2].quota.email = "first.middle.last@gmail.com";
    rows[0].quota.savedResets = 12;
    rows[1].account.provider = ProviderKind::Codex;
    rows[1].quota.email = "alex@example.com";
    rows[2].quota.windows[2].usedPercent = 100;
    for (auto& row : rows) {
        for (auto& window : row.quota.windows) {
            if (window.name != "Claude 5h") window.usedPercent = 0;
            window.resetEpoch = view.now + 6 * 86400 + 23 * 3600;
        }
    }
    const auto extreme = rows;
    auto unavailable = rows.front();
    unavailable.quota = {};
    unavailable.quota.error = "Login expired — re-login";
    unavailable.account.profileDir = L"QA_SYNTHETIC_PROFILE";
    rows.push_back(rows[1]);
    rows.back().quota.email = "alex@work.dev";
    const auto settingsRows = rows;
    rows.push_back(rows[2]);
    rows.push_back(unavailable);
    const auto six = rows;
    const View initial = view;
    for (const int dpi : {96, 120, 144, 192}) {
        for (bool light : {false, true}) {
            view = initial;
            view.light = light;
            config.theme = light ? "light" : "dark";
            const auto prefix = std::string("stress-") + config.theme + "-" + std::to_string(dpi) + "-";
            const auto scene = [&](std::string name, const Layout& layout) {
                save(prefix + name + ".png", layout, dpi);
            };
            if (dpi == 96 || dpi == 192) {
                AppConfig sample;
                View sync;
                populatePreviewSample(sample, sync);
                sync.light = light;
                sample.rows.front().quota.fetchedEpoch -= 30;
                sample.rows.front().quota.error = "Service error (HTTP 503)";
                scene("cached-failed", makeLayout(sample, sync));
                sample.rows[1].quota.windows.clear();
                sample.rows[1].quota.fetchedEpoch = 0;
                sample.rows[1].quota.error = "Open Claude Desktop to refresh";
                scene("uncached-failed", makeLayout(sample, sync));
                const Hit header{Action::Freshness, -1, {}};
                sync.setPointer(header);
                scene("sync-hover", makeLayout(sample, sync));
                sync.setPointer(header, header);
                scene("sync-press", makeLayout(sample, sync));
                sync.setPointer({});
                sync.focus = header;
                scene("sync-focus", makeLayout(sample, sync));
                scene("sync-banner", buildStatusLayout(freshnessDetail(sample.rows, sync), light, 320, 600));
                sample.style = DisplayStyle::Taskbar;
                sync.barFlyout = true;
                sync.focus = {};
                sample.rows.back().quota.error = "Open Antigravity Desktop to refresh";
                scene("sync-flyout", makeLayout(sample, sync));
                sample.rows.front().quota.error =
                    "Service error (HTTP 503) — try refreshing this account again later";
                scene("sync-trim", makeLayout(sample, sync));
            }
            for (bool compact : {false, true}) {
                config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
                const std::string face = compact ? "compact-" : "normal-";
                rows = extreme;
                view.setPointer({Action::Detail, 0, {}});
                const auto layout = makeLayout(config, view);
                scene(face + "100-hover", layout);
                rows.clear();
                view.setPointer({});
                scene(face + "empty", makeLayout(config, view));
                rows = {unavailable};
                view.setPointer({Action::Detail, 0, {}});
                scene(face + "offline", makeLayout(config, view));
                rows = six;
                view.maxWidth = 180;
                view.maxHeight = 170;
                const auto scrollMax = makeLayout(config, view).maxScroll;
                view.setPointer({});
                view.scroll = scrollMax / 2;
                scene(face + "mid-scroll", makeLayout(config, view));
                view.scroll = scrollMax;
                scene(face + "end-scroll", makeLayout(config, view));
                view.scroll = 0;
                view.maxWidth = initial.maxWidth;
                view.maxHeight = initial.maxHeight;
            }
            rows = extreme;
            config.style = DisplayStyle::Normal;
            for (const auto action : {Action::Refresh, Action::ModeCompact, Action::Settings}) {
                const auto name = std::string("header-") + (action == Action::Refresh       ? "refresh"
                                                            : action == Action::ModeCompact ? "compact"
                                                                                            : "settings");
                const Hit target{action, -1, {}};
                view.setPointer(target);
                scene(name, makeLayout(config, view));
                view.setPointer(target, target);
                scene(name + "-press", makeLayout(config, view));
            }
            view.setPointer({});
            for (bool visible : {false, true}) {
                auto popup = menu(buildTrayContextMenu(visible, DisplayStyle::Compact), light, dpi);
                scene(visible ? "menu-hide" : "menu-show", popup);
            }
            rows = settingsRows;
            view.face = Face::Settings;
            const auto settings = [&](const char* state) {
                scene(std::string("settings-") + state, makeLayout(config, view));
            };
            settings("idle");
            view.setPointer({Action::ReorderAccount, 0, {}});
            settings("row");
            view.setPointer({Action::Remove, 0, {}});
            settings("remove-hover");
            view.setPointer({Action::Remove, 0, {}}, {Action::Remove, 0, {}});
            settings("remove-press");
            view.setPointer({Action::AlwaysOnTop, -1, {}}, {Action::AlwaysOnTop, -1, {}});
            settings("toggle-press");
            view.setPointer({});
            view.signingIn = true;
            settings("signin");
            view.signingIn = false;
            view.manualUpdateFeedback = true;
            view.updatingApp = true;
            settings("checking");
            view.updatingApp = false;
            view.appUpdateStatus = L"Up to date";
            settings("current");
            view.appUpdateStatus = L"Updated · Restarting…";
            settings("updated");
            view.appUpdateStatus = L"App check failed";
            settings("retry");
        }
    }
}

} // namespace qg
