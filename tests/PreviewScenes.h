#pragma once

#include "ui/OverlayLayout.h"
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

template<class Save, class Menu, class Tip>
void renderStressPreviews(Save save, Menu menu, Tip tip) {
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
    unavailable.quota.error = "Quota unavailable";
    unavailable.account.profileDir = L"QA_SYNTHETIC_PROFILE";
    const auto offlineTip = formatAccountTooltip(unavailable, view.now);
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
            const auto scene = [&](std::string name, const Layout& layout, const Layout* overlay = nullptr,
                                   float x = 0, float y = 0) {
                save(prefix + name + ".png", layout, overlay, x, y, dpi);
            };
            for (bool compact : {false, true}) {
                config.compact = compact;
                const std::string face = compact ? "compact-" : "normal-";
                rows = extreme;
                view.hoveredRow = 0;
                const auto layout = makeLayout(config, view);
                scene(face + "100-hover", layout);
                rows.clear();
                view.hoveredRow = -1;
                scene(face + "empty", makeLayout(config, view));
                rows = {unavailable};
                view.hoveredRow = 0;
                const auto offline = makeLayout(config, view);
                scene(face + "offline", offline);
                auto tooltip = tip(offlineTip, light);
                scene(face + "tooltip", offline, &tooltip, compact ? 0 : offline.width + 8,
                      compact ? offline.height + 8 : 0);
                rows = six;
                view.maxWidth = 180;
                view.maxHeight = 170;
                const auto scrollMax = makeLayout(config, view).maxScroll;
                view.hoveredRow = -1;
                view.scroll = scrollMax / 2;
                scene(face + "mid-scroll", makeLayout(config, view));
                view.scroll = scrollMax;
                scene(face + "end-scroll", makeLayout(config, view));
                view.scroll = 0;
                view.maxWidth = initial.maxWidth;
                view.maxHeight = initial.maxHeight;
            }
            rows = extreme;
            config.compact = false;
            const auto card = makeLayout(config, view);
            for (bool below : {false, true}) {
                for (const auto action : {Action::Surface, Action::Refresh, Action::ToggleCompact, Action::Settings}) {
                    auto bar = makeHoverBarLayout(light, below, false, 0, action);
                    const auto name = std::string(below ? "bar-below-" : "bar-above-") +
                        (action == Action::Surface ? "idle" : action == Action::Refresh ? "refresh" :
                         action == Action::ToggleCompact ? "compact" : "settings");
                    scene(name, card, &bar, card.width - bar.width, below ? card.height : -bar.height);
                    if (action != Action::Surface) {
                        bar = makeHoverBarLayout(light, below, false, 0, action, action);
                        scene(name + "-press", card, &bar, card.width - bar.width, below ? card.height : -bar.height);
                    }
                }
            }
            for (bool visible : {false, true}) {
                auto popup = menu(buildTrayContextMenu(visible, true), light, dpi);
                scene(visible ? "menu-hide" : "menu-show", popup);
            }
            rows = settingsRows;
            view.face = Face::Settings;
            const auto settings = [&](const char* state) { scene(std::string("settings-") + state, makeLayout(config, view)); };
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
