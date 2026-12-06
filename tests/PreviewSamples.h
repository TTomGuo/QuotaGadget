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

} // namespace qg
