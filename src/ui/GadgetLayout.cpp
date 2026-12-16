#include "Layout.h"
#include "core/Types.h"
#include "providers/ProviderCommon.h"
#include <algorithm>
#include <cmath>
#include <ctime>

namespace qg {

namespace {
std::tm localTime(int64_t epoch) {
    std::tm local{};
#ifdef _WIN32
    if (epoch > 0) localtime_s(&local, &epoch);
#else
    const time_t seconds = epoch;
    if (epoch > 0) localtime_r(&seconds, &local);
#endif
    return local;
}
std::wstring dateText(const std::tm& time) {
    wchar_t month[32]{};
    if (!time.tm_mday || !std::wcsftime(month, std::size(month), L"%b", &time)) return {};
    std::wstring date(month);
    date += L' ';
    appendNumber(date, time.tm_mday);
    return date;
}
std::wstring percent(const QuotaWindow& window) {
    auto label = std::to_wstring(remainingPercent(window));
    label += L'%';
    return label;
}

std::wstring ageLabel(int64_t age) {
    if (age < 3600) return std::to_wstring(age / 60) + L"m";
    if (age < 86400) return std::to_wstring(age / 3600) + L"h";
    return std::to_wstring(age / 86400) + L"d";
}

std::wstring quotaWindowLabel(std::string_view name, std::wstring_view separator = L" ") {
    const auto pool = quotaPool(name);
    const auto period = quotaPeriod(name);
    if (period == QuotaPeriod::Other) {
        if (name.starts_with("Claude/GPT")) {
            std::wstring legacy = L"Claude";
            legacy += utf8ToWide(name.substr(10));
            return legacy;
        }
        return utf8ToWide(name);
    }
    const auto label = period == QuotaPeriod::FiveHour ? L"5h" : L"Wk";
    const auto split = name.rfind(' ');
    if (split == name.npos) return label;
    auto result = utf8ToWide(pool.empty() ? name.substr(0, split) : pool);
    result += separator;
    result += label;
    return result;
}

struct Freshness {
    bool failed{}, stale{}, loading{};
    std::optional<int64_t> oldest;
    explicit Freshness(std::span<const AccountRow> rows, int64_t now) {
        for (const auto& row : rows) {
            const auto& q = row.quota;
            failed |= !q.error.empty() || (q.windows.empty() && q.fetchedEpoch > 0);
            loading |= q.windows.empty();
            if (q.windows.empty()) continue;
            if (!oldest || q.fetchedEpoch < *oldest) oldest = q.fetchedEpoch;
            stale |= isQuotaStale(q, now);
        }
    }
    uint32_t color(bool light) const {
        if (failed) return light ? 0xc81e40 : 0xf38ba8;
        if (stale) return light ? 0xb45309 : 0xfbbf24;
        return light ? 0x047857 : 0x94e3ae;
    }
    std::wstring label(const View& view) const {
        if (failed) return L"Sync failed";
        if (view.refreshing) return L"Refreshing…";
        if (loading) return L"Loading…";
        if (!oldest) return L"No accounts";
        const auto age = view.now - *oldest;
        if (stale) return *oldest ? L"Stale · " + ageLabel(age) : L"Stale";
        return age < 60 ? L"Live · now" : L"Updated " + ageLabel(age);
    }
};

// Compare before rounding. Prefer 5h at equal remaining quota, then keep provider order.
const QuotaWindow* limiting(const AccountQuota& quota, std::string_view pool) {
    const QuotaWindow* best = nullptr;
    for (const auto& w : quota.windows) {
        if (!pool.empty() && quotaPool(w.name) != pool) continue;
        if (!best || remaining(w) < remaining(*best) ||
            (remaining(w) == remaining(*best) && quotaPeriod(w.name) == QuotaPeriod::FiveHour &&
             quotaPeriod(best->name) != QuotaPeriod::FiveHour)) best = &w;
    }
    return best;
}

// The Antigravity star always represents Gemini, even when only Claude has data.
struct PoolLimits {
    std::string_view primaryPool;
    const QuotaWindow* primary;
    const QuotaWindow* claude;

    explicit PoolLimits(const AccountRow& row)
        : primaryPool(row.account.provider == ProviderKind::Antigravity ? "Gemini" : ""),
          primary(limiting(row.quota, primaryPool)),
          claude(primaryPool.empty() ? nullptr : limiting(row.quota, "Claude")) {}

    bool claudeLow() const { return claude && remaining(*claude) <= 20; }
};

struct GadgetBuilder : Builder {
    const AppConfig& cfg;
    const View& v;
    GadgetBuilder(const AppConfig& config, const View& view) : Builder(view.light), cfg(config), v(view) {
        out.glassOpacity = static_cast<float>(std::clamp(cfg.opacity, 0, 100)) / 100.0f;
    }
    Item& quotaPercent(Rect r, const QuotaWindow& w, float size, Align align, bool dim = false) {
        auto& pct = text(r, percent(w), size, Ink::Primary, true, align);
        pct.mono = true;
        pct.rgb = quotaGradient(v.light, static_cast<float>(remainingPercent(w)) / 100);
        if (dim) {
            // Muted colored ink washes out on light glass. Keep the arc in color.
            if (v.light) pct.rgb.reset();
            pct.opacity = .72f;
        }
        return pct;
    }
    void ring(const AccountRow& row, const QuotaWindow* window, Rect gauge, float stroke, float icon,
              bool secondary = false, bool menu = false) {
        if (window) {
            auto& arc = add(Mark::Arc, gauge);
            arc.radius = (gauge.w - stroke) / 2;
            arc.size = stroke;
            arc.angle = -90;
            arc.sweep = 360;
            arc.fraction = static_cast<float>(remaining(*window) / 100);
        }
        const float inset = (gauge.w - icon) / 2;
        const bool badge = !menu && row.account.provider == ProviderKind::Codex && row.quota.savedResets > 0;
        const float lift = badge && gauge.w == 20 ? 1.f : 0.f;
        const Rect center{gauge.x + inset, gauge.y + inset - lift, icon, icon};
        if (!secondary && v.resetting == row.account) add(Mark::Refresh, center, Ink::Accent).angle = v.spin;
        else add(secondary ? Mark::Claude : providerMark(row.account.provider), center);
        if (badge) resetBadge(gauge, row.quota.savedResets);
    }
    void resetBadge(Rect gauge, int count) {
        const bool compactBadge = gauge.w == 20;
        const float h = compactBadge ? 9.f : 13.f;
        const float w = h + (count > 9 ? (compactBadge ? 3 : 5) : 0);
        const Rect pill{gauge.x + gauge.w + (compactBadge ? 2.5f : 1.f) - w, gauge.y + gauge.h + 2 - h, w, h};
        const Rect halo{pill.x - 1, pill.y - 1, w + 2, h + 2};
        if (compactBadge && (halo.x < out.viewport.x || halo.x + halo.w > out.viewport.x + out.viewport.w)) return;
        add(Mark::Box, halo, Ink::Glass, h / 2 + 1).opacity = *out.glassOpacity;
        auto& fill = add(Mark::Box, pill, Ink::Accent, h / 2);
        if (v.light) fill.rgb = 0x2563eb;
        text(pill, count > 9 ? L"9+" : std::to_wstring(count), compactBadge ? 7.5f : 9.f,
             v.light ? Ink::White : Ink::DarkInk, true, Align::Center).mono = true;
    }
    void poolBody(const AccountRow& row, float y, std::string_view pool, const QuotaWindow* limit) {
        ring(row, limit, {16, y, 34, 34}, 3, 16, pool == "Claude");
        if (!limit) {
            const auto& q = row.quota;
            const auto label = !q.windows.empty() ? L"Gemini unavailable" :
                q.fetchedEpoch || !q.error.empty() ? L"Quota unavailable" : L"Loading…";
            text({60, y, 140, 34}, label, 11, Ink::SecondaryText);
            return;
        }
        const QuotaWindow* five = nullptr;
        const QuotaWindow* week = nullptr;
        for (const auto& w : row.quota.windows) {
            if (!pool.empty() && quotaPool(w.name) != pool) continue;
            if (quotaPeriod(w.name) == QuotaPeriod::FiveHour) five = &w;
            if (quotaPeriod(w.name) == QuotaPeriod::Weekly) week = &w;
        }
        const auto metric = [&](const QuotaWindow& w, std::wstring_view label, float top) {
            text({60, top, 18, 17}, label, 11, Ink::SecondaryText).mono = true;
            quotaPercent({84, top, 34, 17}, w, 12, Align::Right);
            text({out.width - 16 - 64, top, 64, 17}, formatCountdown(w.resetEpoch, v.now), 11, Ink::SecondaryText, false,
                 Align::Right).mono = true;
        };
        if (five && week) {
            metric(*five, L"5h", y);
            metric(*week, L"Wk", y + 17);
        } else if (five || week) metric(*limit, five ? L"5h" : L"Wk", y + 8.5f);
        else {
            text({60, y, 140, 17}, quotaWindowLabel(limit->name), 11, Ink::SecondaryText);
            metric(*limit, {}, y + 17);
        }
    }
    Rect accountBlock(const AccountRow& row, const PoolLimits& limits, float top) {
        const auto provider = row.account.provider;
        const auto& quota = row.quota;
        const bool ag = provider == ProviderKind::Antigravity;
        const auto* claude = limits.claude;
        const Rect card{8, top, out.width - 16, 69.f + (ag ? 17 : 0) + (claude ? 66 : 0)};
        add(Mark::Box, card, Ink::White, 11).opacity = v.light ? .80f : .045f;
        auto& border = add(Mark::Outline, card, Ink::White, 11);
        border.size = 1;
        if (v.light) border.rgb = 0x0f172a;
        border.opacity = .08f;
        const float right = out.width - 16;
        float nameRight = right;
        float y = top + 7;
        if (!quota.tier.empty()) {
            struct Tint { uint32_t dark, lightFill, lightText; };
            const Tint tint = provider == ProviderKind::Codex ? Tint{0x86efac, 0x16a34a, 0x166534} :
                              provider == ProviderKind::Claude ? Tint{0xfcd34d, 0xd97706, 0x92400e} :
                                                                 Tint{0x93c5fd, 0x2563eb, 0x1d4ed8};
            const auto label = utf8ToWide(quota.tier);
            const float width = std::clamp(10.f + static_cast<float>(label.size()) * (ag ? 4.f : 5.f), 30.f, 76.f);
            const Rect pill{right - width, y, width, 15};
            auto& fill = add(Mark::Box, pill, Ink::Primary, 7.5f);
            fill.rgb = v.light ? tint.lightFill : tint.dark;
            fill.opacity = v.light ? .12f : provider == ProviderKind::Antigravity ? .16f : .15f;
            text(pill, label, 9, Ink::Primary, true, Align::Center).rgb = v.light ? tint.lightText : tint.dark;
            nameRight = pill.x - 4;
        }
        const float nameWidth = ag ? 60.f : 38.f;
        text({16, y, nameWidth, 15}, utf8ToWide(providerName(provider)), 11.5f, Ink::Primary, true);
        const float emailX = 16 + nameWidth + 4;
        text({emailX, y, nameRight - emailX, 15}, utf8ToWide(quota.email), 9.5f, Ink::SecondaryText);
        y += 6 + 15;
        if (ag) {
            text({16, y, 100, 13}, L"Gemini", 9, Ink::SecondaryText, true);
            y += 17;
        }
        poolBody(row, y, limits.primaryPool, limits.primary);
        if (claude) {
            box({16, y + 41, out.width - 32, 1}, Ink::Divider);
            y += 49;
            text({16, y, 100, 13}, L"Claude", 9, Ink::SecondaryText, true);
            if (limits.claudeLow()) {
                const auto color = quotaGradient(v.light, remainingPercent(*claude) / 100.f);
                const Rect badge{right - 56, y - 1, 56, 14};
                auto& bg = add(Mark::Box, badge, Ink::Primary, 7);
                bg.rgb = color;
                bg.opacity = .13f;
                text(badge, L"Low · " + percent(*claude), 9, Ink::Primary, true, Align::Center).rgb = v.light ? 0x9f1239 : color;
            }
            poolBody(row, y + 17, "Claude", claude);
        }
        return card;
    }
    void button(float x, float y, float size, Mark mark, Action action, const wchar_t* tip) {
        const Rect r{x, y, size, size};
        if (v.hoveredAction == action || v.focus.action == action)
            add(Mark::Box, r, v.light ? Ink::Tonal : Ink::Elevated, 6).opacity = v.pressedAction == action ? .65f : 1;
        control(r, mark, action, tip, action == Action::Refresh ? v.spin : 0);
    }
    void normal() {
        out.items.reserve(8 + 20 * cfg.rows.size());
        out.regions.reserve(4 + cfg.rows.size());
        out.width = normalCardWidth;
        const Freshness status(cfg.rows, v.now);
        const float refreshX = out.width - 81;
        Item label;
        label.text = status.label(v);
        label.size = 10;
        const float labelWidth = std::ceil(measureGadgetText(label).width);
        // Left inset, dot, gap, label and right inset. Keep 8 DIP clear of Refresh.
        const Rect pill{9, 5, std::min(refreshX - 8 - 9, 8 + 5 + 6 + labelWidth + 9), 20};
        box(pill, v.hoveredAction == Action::Freshness ? Ink::Elevated : Ink::Tonal, 10);
        if (v.refreshing && !status.failed) add(Mark::Refresh, {12, 5, 14, 20}, Ink::Accent).angle = v.spin;
        else if (cfg.rows.empty() || (status.loading && !status.failed)) box({17, 12.5f, 5, 5}, Ink::Secondary, 2.5f);
        else add(Mark::Box, {17, 12.5f, 5, 5}, Ink::Primary, 2.5f).rgb = status.color(v.light);
        text({28, 5, pill.w - 28, 20}, label.text, label.size, Ink::SecondaryText);
        region(pill, Action::Freshness);
        button(refreshX, 4, 22, Mark::Refresh, Action::Refresh, L"Refresh");
        if (v.barFlyout) button(refreshX + 25, 4, 22, Mark::Expand, Action::ModeNormal, L"Float");
        else button(refreshX + 25, 4, 22, Mark::Collapse, Action::ModeCompact, L"Compact");
        button(refreshX + 50, 4, 22, Mark::Gear, Action::Settings, L"Settings");
        clipped = true;
        float y = 30;
        for (size_t i = 0; i < cfg.rows.size(); ++i) {
            const auto card = accountBlock(cfg.rows[i], PoolLimits(cfg.rows[i]), y);
            region(card, Action::Detail, {}, static_cast<int>(i));
            y += card.h + 5;
        }
        if (cfg.rows.empty()) {
            text({6, y, out.width - 12, 28}, L"Add an account in Settings", 11, Ink::SecondaryText, false, Align::Center);
            y += 34;
        }
        vertical(30, y + 3, v);
    }
    static float valueWidth(const QuotaWindow* limit) {
        const int left = limit ? remainingPercent(*limit) : 0;
        return left == 100 ? 27.f : left >= 10 ? 20.f : 14.f;
    }
    void stripDot(float x, float y, uint32_t color) {
        box({x - 1, y - 1, 7, 7}, v.light ? Ink::LightTaskbar : Ink::DarkTaskbar, 3.5f);
        add(Mark::Box, {x, y, 5, 5}, Ink::Primary, 2.5f).rgb = color;
    }
    void stripAccount(const AccountRow& row, const PoolLimits& limits, Rect gauge, bool menu, bool hot = false) {
        const auto& q = row.quota;
        const auto* limit = limits.primary;
        const Rect value{gauge.x + gauge.w + 4, 0, valueWidth(limit), out.height};
        ring(row, limit, gauge, menu ? 2.f : 2.2f, menu ? 8.f : 10.f, false, menu);
        if (limits.claudeLow())
            stripDot(gauge.x + gauge.w - 5, gauge.y, quotaGradient(v.light, remainingPercent(*limits.claude) / 100.f));
        if (!limit) {
            const bool unavailable = !q.windows.empty() || q.fetchedEpoch || !q.error.empty();
            text(value, unavailable ? L"!" : L"…", 11, Ink::SecondaryText, true, Align::Left);
            return;
        }
        const bool dim = !q.error.empty() || isQuotaStale(q, v.now);
        auto& ink = quotaPercent(value, *limit, 11, Align::Left, dim).rgb;
        if (v.light && ink && (hot || menu || cfg.taskbar || cfg.opacity < 88)) {
            // Darken the gradient on translucent system bars and under the hover tint.
            *ink -= (*ink >> 3) & 0x1f1f1f;
        }
    }
    void statusDot(float controlsX = 0) {
        const Freshness status(cfg.rows, v.now);
        if (!status.failed && !status.stale) return;
        // Grow into the reserved control space without moving the slots or their hit targets.
        if (controlsX) stripDot(controlsX + 13, 4, status.color(v.light));
        else {
            // End before Refresh's hit region, even when the pointer enters at the last pixel.
            stripDot(out.width - 3, (out.height - 5) / 2, status.color(v.light));
            out.width += 6;
        }
    }
    void menuBar() {
        out.height = 22;
        out.glass = false;
        out.cornerRadius = 0;
        float x = 6;
        for (const auto& row : cfg.rows) {
            const PoolLimits limits(row);
            stripAccount(row, limits, {x, 3, 16, 16}, true);
            x += 16 + 4 + valueWidth(limits.primary) + 2 * stripInset;
        }
        out.width = cfg.rows.empty() ? 0 : x - 2 * stripInset + 6;
        statusDot();
    }
    void compact() {
        const float left = (cfg.taskbar ? 4.f : 6.f) - stripInset;
        out.regions.reserve(cfg.rows.size() + 2);
        out.items.reserve(24); // Only visible slots are painted.
        out.cornerRadius = 15;
        out.height = 30;
        const bool controls = !cfg.taskbar || v.hovered || v.focus.action != Action::Surface;
        if (cfg.taskbar) out.glassOpacity = !controls ? 0.f : v.light ? .48f : .10f;
        // Reserve the expanded controls even at rest. Scroll only to whole account boundaries.
        const float available = v.maxWidth - left - compactControlsWidth;
        clipped = true;
        float content = 0;
        for (size_t i = 0; i < cfg.rows.size(); ++i) {
            const float w = 2 * stripInset + 20 + 4 + valueWidth(PoolLimits(cfg.rows[i]).primary);
            region({left + content, 0, w, out.height}, Action::Detail, {}, static_cast<int>(i));
            content += w;
            if (content - w / 2 <= v.scroll) out.scroll = content;
        }
        // Fit as many whole accounts as possible up to the last or keyboard-focused slot.
        const auto firstVisible = [&](size_t last) {
            float start = out.regions[last].rect.x;
            const float end = start + out.regions[last].rect.w;
            while (last && end - out.regions[last - 1].rect.x <= available)
                start = out.regions[--last].rect.x;
            return start - left;
        };
        if (!cfg.rows.empty()) out.maxScroll = firstVisible(cfg.rows.size() - 1);
        out.scroll = std::min(out.scroll, out.maxScroll);
        const auto focused = static_cast<size_t>(v.focus.index);
        if (v.focus.action == Action::Detail && focused < cfg.rows.size())
            out.scroll = std::clamp(out.scroll, firstVisible(focused), out.regions[focused].rect.x - left);
        out.viewport = {left, 0, 0, out.height};
        for (size_t i = 0; i < cfg.rows.size(); ++i) {
            auto& slot = out.regions[i].rect;
            slot.x -= out.scroll;
            if (slot.x < left || (slot.x > left && slot.x + slot.w > left + available)) continue;
            out.viewport.w += slot.w;
            const bool hot = static_cast<int>(i) == v.hoveredRow;
            if (hot) box({slot.x, 2, slot.w, 26}, Ink::Tonal, 12);
            const auto& row = cfg.rows[i];
            stripAccount(row, PoolLimits(row), {slot.x + stripInset, 5, 20, 20}, false, hot);
        }
        if (cfg.rows.empty()) {
            out.viewport.w = 70 + 2 * stripInset;
            text({left + stripInset, 0, 70, out.height}, L"No accounts", 11, Ink::SecondaryText);
        }
        clipped = false;
        const float end = left + out.viewport.w;
        out.width = end + (controls ? compactControlsWidth : taskbarRestPadding);
        const float controlsX = end + taskbarRestPadding + 1 + 5;
        if (controls) {
            box({end + taskbarRestPadding, 8, 1, 14}, Ink::Divider);
            button(controlsX, 6, 18, Mark::Refresh, Action::Refresh, L"Refresh");
            if (cfg.taskbar) button(controlsX + 20, 6, 18, Mark::Expand, Action::ModeNormal, L"Float");
            else button(controlsX + 20, 6, 18, Mark::Taskbar, Action::ModeTaskbar, systemBarLabel());
        }
        statusDot(controls ? controlsX : 0);
        focusRing(v);
    }
};
} // namespace

std::wstring freshnessDetail(std::span<const AccountRow> rows, const View& view) {
    if (rows.empty()) return L"Add an account in Settings";
    const Freshness status(rows, view.now);
    std::wstring result = status.label(view);
    for (const auto& row : rows) {
        const auto& q = row.quota;
        result += L"\n";
        if (rows.size() > 1) result += utf8ToWide(q.email.empty() ? providerName(row.account.provider) : q.email) + L" · ";
        wchar_t stamp[40]{};
        const auto local = localTime(q.fetchedEpoch);
        if (!q.windows.empty() && local.tm_mday && std::wcsftime(stamp, std::size(stamp), L"%Y-%m-%d %H:%M:%S", &local))
            result += std::wstring(L"Last success ") + stamp;
        else result += L"No successful sync yet";
        if (!q.error.empty()) result += L"\n" + utf8ToWide(q.error);
    }
    if (status.failed || status.stale) result += L"\nSelect Refresh to retry";
    return result;
}

std::string_view shortAccountLabel(const std::vector<AccountRow>& rows, size_t index) {
    const auto& row = rows.at(index);
    const std::string_view email = row.quota.email;
    if (email.empty()) return providerName(row.account.provider);
    const auto prefix = email.substr(0, email.find('@'));
    for (const auto& other : rows) {
        const std::string_view otherEmail = other.quota.email;
        const auto otherPrefix = otherEmail.substr(0, otherEmail.find('@'));
        if (&other != &row && std::ranges::equal(prefix, otherPrefix, {}, provider::lowerAscii, provider::lowerAscii) &&
            !sameAccountEmail(row.quota.email, other.quota.email))
            return email;
    }
    return prefix;
}

std::wstring formatTraySummary(const std::vector<AccountRow>& rows, size_t maxChars, int64_t now) {
    std::wstring result;
    bool truncated = false;
    const auto append = [&](std::wstring_view token, bool last) {
        const auto remaining = maxChars - result.size();
        if (token.size() <= remaining && (last || remaining - token.size() >= 2)) {
            result += token;
        } else {
            if (!result.empty()) result += L' ';
            if (maxChars) result += L'…';
            truncated = true;
        }
    };
    const Freshness status(rows, now);
    if (status.failed) append(L"Sync failed · ", false);
    else if (now && status.stale) append(L"Stale · ", false);
    if (rows.empty()) append(L"QuotaGadget", true);
    for (size_t i = 0; i < rows.size() && !truncated; ++i) {
        const auto& row = rows[i];
        std::wstring token;
        if (i) token += L'\n';
        token += utf8ToWide(providerName(row.account.provider));
        if (!row.quota.email.empty() && std::ranges::any_of(rows, [&](const AccountRow& other) {
                return &other != &row && other.account.provider == row.account.provider;
            })) {
            token += L" (";
            token += utf8ToWide(shortAccountLabel(rows, i));
            token += L')';
        }
        token += L" · ";
        const bool lastRow = i + 1 == rows.size();
        if (row.quota.windows.empty()) {
            token += row.quota.error.empty() ? L"Loading…" : L"Unavailable";
            append(token, lastRow);
            continue;
        }
        size_t windowsLeft = row.quota.windows.size();
        forEachQuotaWindow(row.quota, [&](const QuotaWindow& w) {
            if (truncated) return;
            token += quotaWindowLabel(w.name);
            token += L' ';
            token += percent(w);
            --windowsLeft;
            append(token, lastRow && !windowsLeft);
            token = L" ";
        });
    }
    return result;
}

MenuItems buildTrayContextMenu(bool visible, bool compact, bool taskbar) {
    MenuItems items{{Action::Refresh, L"Refresh", Mark::Refresh}};
    if (compact || taskbar) items.push_back({Action::ModeNormal, taskbar ? L"Float" : L"Expand", Mark::Expand});
    if (taskbar || !compact) items.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
    if (!taskbar) items.push_back({Action::ModeTaskbar, systemBarLabel(), Mark::Taskbar});
    items.push_back({Action::Settings, L"Settings", Mark::Gear});
    items.push_back({Action::Surface, {}});
    items.push_back({visible ? Action::Hide : Action::Show, visible ? L"Hide" : L"Show",
                     visible ? Mark::Hide : Mark::Show});
    items.push_back({Action::Quit, L"Quit", Mark::Close, true});
    return items;
}

bool canUseSavedReset(const AccountRow& row) {
    return row.account.provider == ProviderKind::Codex && row.quota.savedResets > 0 && row.quota.error.empty() &&
           std::ranges::any_of(row.quota.windows, [](const auto& w) { return remainingPercent(w) < 100; });
}

MenuItems buildWidgetContextMenu(bool compact, const AccountRow* row, bool busy, bool taskbar) {
    auto items = buildTrayContextMenu(true, compact, taskbar);
    if (!row || row->account.provider != ProviderKind::Codex || row->quota.savedResets <= 0)
        return items;
    const bool enabled = !busy && canUseSavedReset(*row);
    const auto count = std::to_wstring(row->quota.savedResets);
    const bool available = row->quota.error.empty() && !row->quota.windows.empty();
    const auto* disabledLabel = busy ? L"Refreshing…" : (available ? L"At 100%" : L"Unavailable");
    items.insert(items.begin(), {{enabled ? Action::UseReset : Action::Surface,
                                  enabled ? L"Use Reset (" + count + L")"
                                          : std::wstring(disabledLabel) + L" (" + count + L" saved)", Mark::Reset},
                                 {Action::Surface, {}}});
    return items;
}

MenuItems buildResetConfirmation(const AccountRow& row) {
    const auto& quota = row.quota;
    std::wstring account = L"Codex";
    for (const auto* part : {&quota.tier, &quota.email})
        if (!part->empty()) account += L" · " + utf8ToWide(*part);
    const auto expiry = std::ranges::min_element(quota.resetExpiries);
    auto summary = expiry == quota.resetExpiries.end()
                       ? L"Reset quota to 100%? (" + std::to_wstring(quota.savedResets) + L" saved)"
                       : L"Reset to 100%? · exp. " + dateText(localTime(*expiry));
    return {{Action::Surface, std::move(account)}, {Action::Surface, std::move(summary)},
            {Action::Surface, {}}, {Action::ConfirmReset, L"Confirm Reset", Mark::Check},
            {Action::CancelReset, L"Cancel", Mark::Close}};
}

Layout makeAccountHoverLayout(const AccountRow& row, const View& view, bool taskbar) {
    const AppConfig config;
    GadgetBuilder builder(config, view);
    builder.out.items.reserve(36);
    builder.out.width = normalCardWidth;
    builder.out.glassOpacity = 1.f;
    builder.out.cornerRadius = 14;
    const PoolLimits limits(row);
    const auto card = builder.accountBlock(row, limits, 8);
    const float width = builder.out.width - 24;
    float y = card.y + card.h + 4;
    const auto summary = [](const QuotaWindow& window) {
        return quotaWindowLabel(window.name, L" · ") + L" · " + percent(window);
    };
    if (limits.primary) {
        const auto prefix = limits.primaryPool.empty() ? L"Limiting · " : L"";
        builder.text({12, y, width, 16}, prefix + summary(*limits.primary), 10, Ink::Primary, true);
        y += 16;
    }
    if (limits.claudeLow()) {
        builder.add(Mark::Box, {12, y + 5.5f, 5, 5}, Ink::Primary, 2.5f).rgb =
            quotaGradient(view.light, remainingPercent(*limits.claude) / 100.f);
        builder.text({22, y, width - 10, 16}, summary(*limits.claude), 10, Ink::Primary, true);
        y += 16;
    }
    const auto detail = freshnessDetail({&row, 1}, view);
    if (taskbar)
        builder.text({92, y, width - 80, 16}, view.barFlyout ? L"Click to close flyout" : L"Click to open flyout",
                     10, Ink::SecondaryText, false, Align::Right);
    for (size_t pos = 0; pos < detail.size();) {
        const auto end = detail.find(L'\n', pos);
        const auto line = detail.substr(pos, end - pos);
        if (!row.quota.windows.empty() || line != L"Quota unavailable") {
            auto& message = builder.text({12, y, taskbar && pos == 0 ? 76.f : width, 16}, line, 10, Ink::SecondaryText);
            message.wrap = true;
            message.rect.h = std::max(16.f, std::ceil(measureGadgetText(message, message.rect.w).height) + 2);
            y += message.rect.h;
        }
        if (end == detail.npos) break;
        pos = end + 1;
    }
    builder.out.height = y + 8;
    return std::move(builder.out);
}

Layout makeMenuBarLayout(const AppConfig& config, const View& view) {
    GadgetBuilder builder(config, view);
    builder.menuBar();
    return std::move(builder.out);
}

Layout makeTaskbarLayout(const AppConfig& config, const View& view) {
    GadgetBuilder builder(config, view);
    builder.compact();
    return std::move(builder.out);
}

Layout makeLayout(const AppConfig& config, const View& view) {
    if (view.face == Face::Settings) return makeSettingsLayout(config, view);
#ifdef _WIN32
    if (config.taskbar && !view.barFlyout) return makeTaskbarLayout(config, view);
#endif
    GadgetBuilder builder(config, view);
    if (config.compact && !config.taskbar)
        builder.compact();
    else
        builder.normal();
    return std::move(builder.out);
}

} // namespace qg
