// ui — Resolve provider limits and arrange the card, strip and account-specific menus.
// Layout uses a single time snapshot and top-left DIPs. Native text measurement runs on the UI thread.

#include "Layout.h"
#include "core/Types.h"
#include "providers/ProviderCommon.h"
#include <algorithm>
#include <cmath>
#include <ctime>

namespace qg {

namespace {
constexpr float kCardPad = 12, kAccountPad = 9, kAccountHeaderHeight = 15;
constexpr float kRingSize = 32, kRingGap = 11, kRingStroke = 3, kIconSize = 14;
constexpr float kNestedRing = 22, kNestedStroke = 2.4f, kNestedIcon = 9;
constexpr float kMetricX = kCardPad + kRingSize + kRingGap;
constexpr float kMetricWidth = normalCardWidth - kCardPad - kMetricX;
constexpr float kRowHeight = kRingSize / 2;
constexpr float kColumnGap = 4, kBlockGap = 6, kDividerHeight = 1, kPoolGap = 7;
constexpr float kAccountSize = 9.5f, kValueSize = 11.5f, kLabelSize = 10.5f, kCaptionSize = 10;
constexpr float kStripText = 11, kStripRing = 20, kMenuRing = 16, kValueGap = 4;
constexpr float kDotSize = 5, kHalo = 1, kButtonRadius = 6;
constexpr int kLowClaudePercent = 20;

// Keep nonpositive epochs out of the CRT. Out-of-range dates return a zero day on either platform,
// which routes expiry labels through the UTC formatter.
std::tm localTime(int64_t epoch) {
    std::tm local{};
#ifdef _WIN32
    if (epoch > 0 && localtime_s(&local, &epoch) != 0) return {};
#else
    const time_t seconds = epoch;
    if (epoch > 0 && !localtime_r(&seconds, &local)) return {};
#endif
    return local;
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

std::wstring quotaWindowLabel(std::string_view name) {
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
    result += L' ';
    result += label;
    return result;
}

struct Freshness {
    bool failed{}, stale{}, loading{};
    std::optional<int64_t> oldest;

    explicit Freshness(std::span<const AccountRow> rows, int64_t now) {
        for (const auto& row : rows) {
            const auto& quota = row.quota;
            failed |= !quota.error.empty() || (quota.windows.empty() && quota.fetchedEpoch > 0);
            loading |= quota.windows.empty();
            if (quota.windows.empty()) continue;
            if (!oldest || quota.fetchedEpoch < *oldest) oldest = quota.fetchedEpoch;
            stale |= isQuotaStale(quota, now);
        }
    }

    uint32_t color(bool light) const {
        if (failed) return colors::syncFailed(light);
        if (stale) return colors::syncStale(light);
        return colors::syncFresh(light);
    }

    std::wstring label(const View& view) const {
        if (failed) return L"Sync failed";
        if (stale) return *oldest ? L"Stale · " + ageLabel(view.now - *oldest) : L"Stale";
        if (view.refreshing) return L"Refreshing…";
        if (loading) return L"Loading…";
        if (!oldest) return L"No accounts";
        const auto age = view.now - *oldest;
        return age < 60 ? L"Updated now" : L"Updated " + ageLabel(age);
    }
};

// Compare before rounding. Prefer 5h at equal remaining quota, then keep provider order.
const QuotaWindow* limiting(const AccountQuota& quota, std::string_view pool) {
    const QuotaWindow* best = nullptr;
    for (const auto& window : quota.windows) {
        if (!pool.empty() && quotaPool(window.name) != pool) continue;
        if (!best || remaining(window) < remaining(*best) ||
            (remaining(window) == remaining(*best) && quotaPeriod(window.name) == QuotaPeriod::FiveHour &&
             quotaPeriod(best->name) != QuotaPeriod::FiveHour))
            best = &window;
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
};

struct GadgetBuilder : Builder {
    const AppConfig& config;
    const View& view;

    GadgetBuilder(const AppConfig& accounts, const View& state)
        : Builder(state.light), config(accounts), view(state) {
        out.glassOpacity = static_cast<float>(std::clamp(config.opacity, 0, 100)) / 100.0f;
    }

    Item& quotaPercent(Rect rect, const QuotaWindow& window, float size, Align align, bool dim = false) {
        auto& value = text(rect, percent(window), size, Ink::Primary, true, align);
        value.mono = true;
        value.rgb = quotaGradient(view.light, static_cast<float>(remainingPercent(window)) / 100);
        if (dim) {
            // Muted colored ink washes out on light glass. Keep the arc in color.
            if (view.light) value.rgb.reset();
            value.opacity = colors::dimmedQuotaAlpha;
        }
        return value;
    }

    void ring(const AccountRow& row, const QuotaWindow* window, Rect gauge, float stroke, float icon, bool compact,
              int resets, bool secondary = false) {
        if (window) {
            auto& arc = add(Mark::Arc, gauge);
            arc.radius = (gauge.w - stroke) / 2;
            arc.size = stroke;
            if (!compact && !view.light) arc.rgb = colors::darkCardTrack;
            arc.angle = -90;
            arc.sweep = 360;
            // Only the number is rounded. Tiny nonzero sweeps remain distinguishable from an empty window.
            arc.fraction = static_cast<float>(remaining(*window) / 100);
        }
        const float inset = (gauge.w - icon) / 2;
        constexpr float badgeLift = 1;
        const float lift = resets && compact ? badgeLift : 0.f;
        const Rect center{gauge.x + inset, gauge.y + inset - lift, icon, icon};
        if (!secondary && view.resetting == row.account)
            add(Mark::Refresh, center, Ink::Accent).angle = view.spin;
        else
            add(secondary ? Mark::Claude : providerMark(row.account.provider), center);
        if (resets) resetBadge(gauge, resets, compact);
    }

    void resetBadge(Rect gauge, int count, bool compact) {
        constexpr float stripHeight = 9, cardHeight = 13, stripExtra = 3, cardExtra = 5;
        constexpr float stripOverhang = 2.5f, cardOverhang = 1, bottomOverhang = 2;
        constexpr float stripFont = 7.5f, cardFont = 9;
        const float h = compact ? stripHeight : cardHeight;
        const float w = h + (count > 9 ? (compact ? stripExtra : cardExtra) : 0);
        const Rect pill{gauge.x + gauge.w + (compact ? stripOverhang : cardOverhang) - w,
                        gauge.y + gauge.h + bottomOverhang - h, w, h};
        const Rect halo{pill.x - kHalo, pill.y - kHalo, w + 2 * kHalo, h + 2 * kHalo};
        // A partial badge would misstate the count. Omit it at either clipping edge.
        if (compact && (halo.x < out.viewport.x || halo.x + halo.w > out.viewport.x + out.viewport.w)) return;
        add(Mark::Box, halo, Ink::Glass, h / 2 + kHalo).opacity = *out.glassOpacity;
        auto& fill = add(Mark::Box, pill, Ink::Accent, h / 2);
        if (view.light) fill.rgb = colors::lightResetBadge;
        auto& badge = text(pill, count > 9 ? L"9+" : std::to_wstring(count), compact ? stripFont : cardFont,
                           view.light ? Ink::White : Ink::DarkInk, true, Align::Center);
        badge.mono = true;
    }

    void poolBody(const AccountRow& row, float y, std::string_view pool, const QuotaWindow* limit,
                  int resets = 0) {
        constexpr float nestedInset = (kRingSize - kNestedRing) / 2;
        constexpr float labelWidth = 18, labelGap = 1, valueX = kMetricX + labelWidth + labelGap,
                        percentWidth = 34;
        constexpr float timerWidth = 64, emptySize = 11;
        if (pool == "Claude") {
            const Rect nested{kCardPad + nestedInset, y + nestedInset, kNestedRing, kNestedRing};
            ring(row, limit, nested, kNestedStroke, kNestedIcon, false, 0, true);
        } else {
            ring(row, limit, {kCardPad, y, kRingSize, kRingSize}, kRingStroke, kIconSize, false, resets);
        }
        if (!limit) {
            const auto& quota = row.quota;
            const auto label = !quota.windows.empty()                       ? L"Gemini unavailable"
                               : quota.fetchedEpoch || !quota.error.empty() ? L"Quota unavailable"
                                                                            : L"Loading…";
            text({kMetricX, y, kMetricWidth, kRingSize}, label, emptySize, Ink::SecondaryText);
            return;
        }
        const QuotaWindow* five = nullptr;
        const QuotaWindow* week = nullptr;
        for (const auto& window : row.quota.windows) {
            if (!pool.empty() && quotaPool(window.name) != pool) continue;
            const auto period = quotaPeriod(window.name);
            if (period == QuotaPeriod::FiveHour) five = &window;
            if (period == QuotaPeriod::Weekly) week = &window;
        }
        const auto metric = [&](const QuotaWindow& window, std::wstring_view label, float top) {
            text({kMetricX, top, labelWidth, kRowHeight}, label, kLabelSize, Ink::SecondaryText).mono = true;
            auto& value = quotaPercent({valueX, top, percentWidth, kRowHeight}, window, kValueSize, Align::Right);
            if (view.light) value.rgb = colors::scaleRgbSevenEighths(*value.rgb);
            auto& timer = text({out.width - kCardPad - timerWidth, top, timerWidth, kRowHeight},
                               formatCountdown(window.resetEpoch, view.now), kCaptionSize, Ink::SecondaryText,
                               false, Align::Right);
            timer.mono = true;
        };
        if (quotaPeriod(limit->name) == QuotaPeriod::Other) {
            text({kMetricX, y, kMetricWidth, kRowHeight}, quotaWindowLabel(limit->name), kLabelSize,
                 Ink::SecondaryText);
            metric(*limit, {}, y + kRowHeight);
            return;
        }
        if (five) metric(*five, L"5h", week ? y : y + kRowHeight / 2);
        if (week) metric(*week, L"Wk", five ? y + kRowHeight : y + kRowHeight / 2);
    }

    void divider(float y, float inset = kCardPad) {
        add(Mark::Hairline, {inset, y, out.width - 2 * inset, kDividerHeight}, Ink::Divider);
    }

    float accountBlock(const AccountRow& row, const PoolLimits& limits, float top) {
        const auto provider = row.account.provider;
        const auto& quota = row.quota;
        constexpr float tierLimit = 72, resetRowGap = 6, resetRowHeight = 14;
        constexpr float resetIcon = 10, resetLabelX = kMetricX + resetIcon + kColumnGap;
        constexpr float expiryLimit = 65;
        const float right = out.width - kCardPad;
        float y = top + kAccountPad;
        auto& name = text({kCardPad, y, 0, kAccountHeaderHeight}, utf8ToWide(providerName(provider)), kValueSize,
                          Ink::Primary, true);
        // Round measured bounds outwards. The email yields space to the provider name and capped tier.
        name.rect.w = std::ceil(measureGadgetText(name).width);
        const float emailX = name.rect.x + name.rect.w + kColumnGap;
        float emailRight = right;
        if (!quota.tier.empty()) {
            auto& tier = text({0, y, 0, kAccountHeaderHeight}, utf8ToWide(quota.tier), kAccountSize, Ink::Primary,
                              true, Align::Right);
            tier.rgb = provider == ProviderKind::Codex    ? colors::codexTier(view.light)
                       : provider == ProviderKind::Claude ? colors::claudeTier(view.light)
                                                          : colors::antigravityTier(view.light);
            tier.rect.w = std::min(tierLimit, std::ceil(measureGadgetText(tier).width));
            tier.rect.x = right - tier.rect.w;
            emailRight = tier.rect.x - kColumnGap;
        }
        text({emailX, y, emailRight - emailX, kAccountHeaderHeight}, utf8ToWide(quota.email), kAccountSize,
             Ink::SecondaryText);
        y += kAccountHeaderHeight + kBlockGap;
        const auto active = activeSavedResets(row, view.now);
        poolBody(row, y, limits.primaryPool, limits.primary, active.count);
        y += kRingSize;
        if (active.count) {
            y += resetRowGap;
            add(Mark::Reset, {kMetricX, y + (resetRowHeight - resetIcon) / 2, resetIcon, resetIcon},
                Ink::SecondaryText);
            const auto count = std::to_wstring(active.count) + (active.count == 1 ? L" reset" : L" resets");
            const auto countIndex = out.items.size();
            text({resetLabelX, y, right - resetLabelX, resetRowHeight}, count, kAccountSize, Ink::SecondaryText);
            if (const auto expiry = active.expiryText(view.now); !expiry.empty()) {
                auto& detail = detailText({0, y, 0, resetRowHeight}, expiry, kAccountSize, active.expiringSoon);
                detail.rect.w = std::min(expiryLimit, std::ceil(measureGadgetText(detail).width));
                detail.rect.x = right - detail.rect.w;
                out.items[countIndex].rect.w -= detail.rect.w + kColumnGap;
            }
            y += resetRowHeight;
        }
        if (limits.claude) {
            divider(y + kPoolGap);
            y += 2 * kPoolGap + kDividerHeight;
            poolBody(row, y, "Claude", limits.claude);
            y += kRingSize;
        }
        return y + kAccountPad - top;
    }

    void button(float x, float y, float size, Mark mark, Action action, const wchar_t* tip,
                float radius = kButtonRadius) {
        const Rect rect{x, y, size, size};
        if (view.hoveredAction == action || view.focus.action == action)
            add(Mark::Box, rect, view.light ? Ink::Tonal : Ink::Elevated, radius).opacity =
                colors::controlAlpha(view.pressedAction == action);
        control(rect, mark, action, tip, action == Action::Refresh ? view.spin : 0);
    }

    void normal() {
        constexpr float cornerRadius = 14, headerHeight = 28, contentTop = headerHeight + kDividerHeight;
        constexpr float buttonSize = 20, buttonGap = 2, buttonPitch = buttonSize + buttonGap;
        constexpr float buttonY = (headerHeight - buttonSize) / 2, buttonRadius = 5, endPad = 10;
        constexpr float labelInset = 8, dotGap = 5, detailInset = 4, emptyHeight = 42, emptySize = 11;

        out.items.reserve(8 + 20 * config.rows.size());
        out.regions.reserve(5 + config.rows.size());
        out.width = normalCardWidth;
        out.cornerRadius = cornerRadius;
        const Freshness status(config.rows, view.now);
        const float refreshX = out.width - endPad - 3 * buttonSize - 2 * buttonGap;
        const bool warning = status.failed || status.stale;
        const float x = warning ? kCardPad + kDotSize + dotGap : kCardPad;
        auto& label = text({x, buttonY, refreshX - labelInset - x, buttonSize}, status.label(view), kCaptionSize,
                           Ink::SecondaryText);
        if (warning) {
            const auto color = view.light ? colors::scaleRgbSevenEighths(status.color(true)) : status.color(false);
            label.rgb = color;
            const Rect dot{kCardPad, (headerHeight - kDotSize) / 2, kDotSize, kDotSize};
            add(Mark::Box, dot, Ink::Primary, kDotSize / 2).rgb = color;
        }
        region({labelInset, buttonY, refreshX - 2 * labelInset, buttonSize}, Action::Freshness);
        button(refreshX, buttonY, buttonSize, Mark::Refresh, Action::Refresh, L"Refresh", buttonRadius);
        if (view.barFlyout)
            button(refreshX + buttonPitch, buttonY, buttonSize, Mark::Expand, Action::ModeNormal, L"Float",
                   buttonRadius);
        else
            button(refreshX + buttonPitch, buttonY, buttonSize, Mark::Collapse, Action::ModeCompact, L"Compact",
                   buttonRadius);
        button(refreshX + 2 * buttonPitch, buttonY, buttonSize, Mark::Gear, Action::Settings, L"Settings",
               buttonRadius);
        // A near miss at the outer edge of Settings must not initiate a window drag.
        region({out.width - endPad, buttonY, endPad, buttonSize}, Action::Disabled);
        divider(headerHeight, 0);
        clipped = true;
        float y = contentTop;
        for (size_t i = 0; i < config.rows.size(); ++i) {
            if (i) {
                divider(y, 0);
                y += kDividerHeight;
            }
            const float height = accountBlock(config.rows[i], PoolLimits(config.rows[i]), y);
            // Keep the keyboard outline inside the scroll clip and clear of both dividers.
            region({detailInset, y + detailInset, out.width - 2 * detailInset, height - 2 * detailInset},
                   Action::Detail, {}, static_cast<int>(i));
            y += height;
        }
        if (config.rows.empty()) {
            text({kCardPad, y, out.width - 2 * kCardPad, emptyHeight}, L"Add an account in Settings", emptySize,
                 Ink::SecondaryText, false, Align::Center);
            y += emptyHeight;
        }
        vertical(contentTop, y, view);
    }

    static float valueWidth(const QuotaWindow* limit) {
        constexpr float oneDigit = 14, twoDigits = 20, threeDigits = 27;
        const int left = limit ? remainingPercent(*limit) : 0;
        return left == 100 ? threeDigits : left >= 10 ? twoDigits : oneDigit;
    }

    void stripDot(float x, float y, uint32_t color) {
        constexpr float diameter = kDotSize + 2 * kHalo;
        box({x - kHalo, y - kHalo, diameter, diameter}, view.light ? Ink::LightTaskbar : Ink::DarkTaskbar,
            diameter / 2);
        add(Mark::Box, {x, y, kDotSize, kDotSize}, Ink::Primary, kDotSize / 2).rgb = color;
    }

    void stripAccount(const AccountRow& row, const PoolLimits& limits, Rect gauge, bool menu, bool hot = false) {
        constexpr float menuStroke = 2, stripStroke = 2.2f, menuIcon = 8, stripIcon = 10;
        const auto& quota = row.quota;
        const auto* limit = limits.primary;
        const Rect value{gauge.x + gauge.w + kValueGap, 0, valueWidth(limit), out.height};
        ring(row, limit, gauge, menu ? menuStroke : stripStroke, menu ? menuIcon : stripIcon, true,
             menu ? 0 : activeSavedResets(row, view.now).count);
        if (limits.claude) {
            // The corner dot follows the displayed Claude percentage, inclusive at a rounded 20%.
            const int left = remainingPercent(*limits.claude);
            if (left <= kLowClaudePercent)
                stripDot(gauge.x + gauge.w - kDotSize, gauge.y, quotaGradient(view.light, left / 100.f));
        }
        if (!limit) {
            const bool unavailable = !quota.windows.empty() || quota.fetchedEpoch || !quota.error.empty();
            text(value, unavailable ? L"!" : L"…", kStripText, Ink::SecondaryText, true, Align::Left);
            return;
        }
        const bool dim = !quota.error.empty() || isQuotaStale(quota, view.now);
        auto& ink = quotaPercent(value, *limit, kStripText, Align::Left, dim).rgb;
        if (view.light && ink && (hot || menu || config.taskbar || config.opacity < AppConfig::defaultOpacity)) {
            // Darken the gradient on translucent system bars and under the hover tint.
            *ink = colors::scaleRgbSevenEighths(*ink);
        }
    }

    void statusDot(bool hasControls, float controlsX = 0) {
        constexpr float dotX = 13, dotY = 4, restOverlap = 3, restExtension = 6;
        const Freshness status(config.rows, view.now);
        if (!status.failed && !status.stale) return;
        // Grow into the reserved control space without moving the slots or their hit targets.
        if (hasControls)
            stripDot(controlsX + dotX, dotY, status.color(view.light));
        else {
            // End before Refresh's hit region, even when the pointer enters at the last pixel.
            stripDot(out.width - restOverlap, (out.height - kDotSize) / 2, status.color(view.light));
            out.width += restExtension;
        }
    }

    void menuBar() {
        constexpr float menuHeight = 22;
        out.height = menuHeight;
        out.glass = false;
        out.cornerRadius = 0;
        float x = stripPadding;
        for (const auto& row : config.rows) {
            const PoolLimits limits(row);
            stripAccount(row, limits, {x, (menuHeight - kMenuRing) / 2, kMenuRing, kMenuRing}, true);
            x += kMenuRing + kValueGap + valueWidth(limits.primary) + 2 * stripInset;
        }
        out.width = config.rows.empty() ? 0 : x - 2 * stripInset + stripPadding;
        statusDot(false);
    }

    void compact() {
        constexpr float height = 30, taskbarPad = 4, hoverInset = 2, hoverRadius = 12;
        constexpr float ringY = (height - kStripRing) / 2, emptyWidth = 70;
        constexpr float dividerHeight = 14, dividerY = (height - dividerHeight) / 2;
        constexpr float buttonY = (height - stripControlSize) / 2,
                        buttonPitch = stripControlSize + stripControlGap;
        const float left = (config.taskbar ? taskbarPad : stripPadding) - stripInset;
        out.regions.reserve(config.rows.size() + 2);
        out.items.reserve(24); // Only visible slots are painted.
        out.cornerRadius = height / 2;
        out.height = height;
        const bool controls = !config.taskbar || view.hovered || view.focus.action != Action::Surface;
        if (config.taskbar) out.glassOpacity = controls ? colors::taskbarHoverAlpha(view.light) : 0.f;
        // Reserve the expanded controls even at rest. Scroll only to whole account boundaries.
        const float available = view.maxWidth - left - compactControlsWidth;
        clipped = true;
        float content = 0;
        for (size_t i = 0; i < config.rows.size(); ++i) {
            const float w =
                2 * stripInset + kStripRing + kValueGap + valueWidth(PoolLimits(config.rows[i]).primary);
            region({left + content, 0, w, out.height}, Action::Detail, {}, static_cast<int>(i));
            content += w;
            if (content - w / 2 <= view.scroll) out.scroll = content;
        }
        // Fit as many whole accounts as possible up to the last or keyboard-focused slot.
        const auto firstVisible = [&](size_t last) {
            float start = out.regions[last].rect.x;
            const float end = start + out.regions[last].rect.w;
            while (last && end - out.regions[last - 1].rect.x <= available)
                start = out.regions[--last].rect.x;
            return start - left;
        };
        if (!config.rows.empty()) out.maxScroll = firstVisible(config.rows.size() - 1);
        out.scroll = std::min(out.scroll, out.maxScroll);
        const auto focused = static_cast<size_t>(view.focus.index);
        if (view.focus.action == Action::Detail && focused < config.rows.size())
            out.scroll = std::clamp(out.scroll, firstVisible(focused), out.regions[focused].rect.x - left);
        out.viewport = {left, 0, 0, out.height};
        for (size_t i = 0; i < config.rows.size(); ++i) {
            auto& slot = out.regions[i].rect;
            slot.x -= out.scroll;
            if (slot.x < left || (slot.x > left && slot.x + slot.w > left + available)) continue;
            out.viewport.w += slot.w;
            const bool hot = static_cast<int>(i) == view.hoveredRow();
            if (hot) box({slot.x, hoverInset, slot.w, height - 2 * hoverInset}, Ink::Tonal, hoverRadius);
            const auto& row = config.rows[i];
            stripAccount(row, PoolLimits(row), {slot.x + stripInset, ringY, kStripRing, kStripRing}, false, hot);
        }
        if (config.rows.empty()) {
            out.viewport.w = emptyWidth + 2 * stripInset;
            text({left + stripInset, 0, emptyWidth, out.height}, L"No accounts", kStripText, Ink::SecondaryText);
        }
        clipped = false;
        const float end = left + out.viewport.w;
        out.width = end + (controls ? compactControlsWidth : taskbarRestPadding);
        const float controlsX = end + taskbarRestPadding + stripDividerWidth + stripControlInset;
        if (controls) {
            box({end + taskbarRestPadding, dividerY, stripDividerWidth, dividerHeight}, Ink::Divider);
            button(controlsX, buttonY, stripControlSize, Mark::Refresh, Action::Refresh, L"Refresh");
            if (config.taskbar)
                button(controlsX + buttonPitch, buttonY, stripControlSize, Mark::Expand, Action::ModeNormal,
                       L"Float");
            else
                button(controlsX + buttonPitch, buttonY, stripControlSize, Mark::Taskbar, Action::ModeTaskbar,
                       systemBarLabel());
        }
        statusDot(controls, controlsX);
        focusRing(view);
    }
};
} // namespace

std::wstring freshnessDetail(std::span<const AccountRow> rows, const View& view) {
    if (rows.empty()) return L"Add an account in Settings";
    const Freshness status(rows, view.now);
    std::wstring result = status.label(view);
    for (const auto& row : rows) {
        const auto& quota = row.quota;
        result += L"\n";
        if (rows.size() > 1)
            result += utf8ToWide(quota.email.empty() ? providerName(row.account.provider) : quota.email) + L" · ";
        wchar_t stamp[40]{};
        const auto local = localTime(quota.fetchedEpoch);
        if (!quota.windows.empty() && local.tm_mday &&
            std::wcsftime(stamp, std::size(stamp), L"%Y-%m-%d %H:%M:%S", &local))
            result += std::wstring(L"Last success ") + stamp;
        else
            result += L"No successful sync yet";
        if (!quota.error.empty()) result += L"\n" + utf8ToWide(quota.error);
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
        if (&other != &row &&
            std::ranges::equal(prefix, otherPrefix, {}, provider::lowerAscii, provider::lowerAscii) &&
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
    if (status.failed)
        append(L"Sync failed · ", false);
    else if (now && status.stale)
        append(L"Stale · ", false);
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
        forEachQuotaWindow(row.quota, [&](const QuotaWindow& window) {
            if (truncated) return;
            token += quotaWindowLabel(window.name);
            token += L' ';
            token += percent(window);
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
    items.push_back(
        {visible ? Action::Hide : Action::Show, visible ? L"Hide" : L"Show", visible ? Mark::Hide : Mark::Show});
    items.push_back({Action::Quit, L"Quit", Mark::Close, true});
    return items;
}

ActiveSavedResets activeSavedResets(const AccountRow& row, int64_t now) {
    ActiveSavedResets active;
    if (row.account.provider != ProviderKind::Codex || row.quota.savedResets <= 0) return active;
    active.count = row.quota.savedResets;
    // Each elapsed positive timestamp consumes one cached reset, including equality. An exhausted count
    // invalidates any future date seen earlier, even when the cache is unsorted.
    for (const auto expiry : row.quota.resetExpiries) {
        if (expiry <= 0) continue;
        if (expiry <= now) {
            if (--active.count == 0) return {};
        } else if (!active.earliestExpiry || expiry < *active.earliestExpiry) {
            active.earliestExpiry = expiry;
        }
    }
    // Exactly 24 hours still shows a date. Only a known clock can enable the bold amber countdown.
    active.expiringSoon = now > 0 && active.earliestExpiry && *active.earliestExpiry - now < 86400;
    return active;
}

std::wstring ActiveSavedResets::expiryText(int64_t now) const {
    if (!earliestExpiry) return {};
    if (expiringSoon) return L"exp. " + formatCountdown(*earliestExpiry, now);
    const auto local = localTime(*earliestExpiry);
    wchar_t date[32]{};
    if (local.tm_mday && std::wcsftime(date, std::size(date), L"exp. %b ", &local)) {
        std::wstring text(date);
        appendNumber(text, local.tm_mday);
        return text;
    }
    // The Windows CRT's local calendar ends before the provider's ISO date range.
    const auto utc = formatIsoTimestamp(*earliestExpiry);
    return utc.empty() ? std::wstring{} : L"exp. " + utf8ToWide(utc.substr(5, 5));
}

bool canUseSavedReset(const AccountRow& row, const ActiveSavedResets& active) {
    return active.count > 0 && row.quota.error.empty() &&
           std::ranges::any_of(row.quota.windows,
                               [](const auto& window) { return remainingPercent(window) < 100; });
}

MenuItems buildWidgetContextMenu(bool compact, const AccountRow* row, bool busy, bool taskbar, int64_t now) {
    auto items = buildTrayContextMenu(true, compact, taskbar);
    if (!row) return items;
    const auto active = activeSavedResets(*row, now);
    if (!active.count) return items;
    const bool enabled = !busy && canUseSavedReset(*row, active);
    const bool available = row->quota.error.empty() && !row->quota.windows.empty();
    const auto* disabledLabel = busy ? L"Refreshing…" : (available ? L"At 100%" : L"Unavailable");
    const std::wstring label = enabled ? L"Use Reset" : disabledLabel;
    items.insert(items.begin(), {{enabled ? Action::UseReset : Action::Surface,
                                  label + L" (" + std::to_wstring(active.count) + L")", Mark::Reset, false,
                                  active.expiryText(now), active.expiringSoon},
                                 {Action::Surface, {}}});
    return items;
}

MenuItems buildResetConfirmation(const AccountRow& row, int64_t now) {
    const auto& quota = row.quota;
    std::wstring account = L"Codex";
    for (const auto* part : {&quota.tier, &quota.email})
        if (!part->empty()) account += L" · " + utf8ToWide(*part);
    const auto active = activeSavedResets(row, now);
    const auto expiry = active.expiryText(now);
    auto summary = expiry.empty() ? L"Reset quota to 100%? (" + std::to_wstring(active.count) + L" saved)"
                                  : L"Reset to 100%? · " + expiry;
    return {{Action::Surface, std::move(account)},
            {Action::Surface, std::move(summary)},
            {Action::Surface, {}},
            {Action::ConfirmReset, L"Confirm Reset", Mark::Check},
            {Action::CancelReset, L"Cancel", Mark::Close}};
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
