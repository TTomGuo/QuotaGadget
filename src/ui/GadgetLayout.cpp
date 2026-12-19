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

std::wstring percent(int left) {
    auto label = std::to_wstring(left);
    label += L'%';
    return label;
}

std::wstring ageLabel(uint64_t age) {
    if (age < 3600) return std::to_wstring(age / 60) + L"m";
    if (age < 86400) return std::to_wstring(age / 3600) + L"h";
    return std::to_wstring(age / 86400) + L"d";
}

std::wstring quotaWindowLabel(std::string_view name) {
    if (quotaLabel(name).empty()) return L"Quota";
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

bool syncFailed(const AccountQuota& quota) {
    return !quota.error.empty() || (quota.windows.empty() && quota.fetchedEpoch > 0);
}

std::wstring failureReason(const AccountQuota& quota) {
    return quota.error.empty() ? L"No quota windows returned" : utf8ToWide(quota.error);
}

struct Freshness {
    bool failed{}, stale{}, loading{};
    std::optional<int64_t> oldest;

    explicit Freshness(std::span<const AccountRow> rows, int64_t now) {
        for (const auto& row : rows) {
            const auto& quota = row.quota;
            failed |= syncFailed(quota);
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
        if (failed) return syncFailureTitle;
        if (stale) return *oldest ? L"Stale · " + ageLabel(elapsedSeconds(view.now, *oldest)) : L"Stale";
        if (view.refreshing) return L"Refreshing…";
        if (loading) return L"Loading…";
        if (!oldest) return L"No accounts";
        const auto age = elapsedSeconds(view.now, *oldest);
        return age < 60 ? L"Updated now" : L"Updated " + ageLabel(age);
    }
};

struct Pool {
    const QuotaWindow *limit{}, *five{}, *week{};
    double least{};

    void include(const QuotaWindow& window, bool details) {
        // Strips use only the minimum. They never display a period label or countdown.
        const auto period = details ? quotaPeriod(window.name) : QuotaPeriod::Other;
        if (period == QuotaPeriod::FiveHour) five = &window;
        if (period == QuotaPeriod::Weekly) week = &window;
        // Compare before rounding. Prefer 5h on ties, then preserve provider order.
        const double left = remaining(window);
        if (!limit || left < least ||
            (left == least && period == QuotaPeriod::FiveHour &&
             quotaPeriod(limit->name) != QuotaPeriod::FiveHour)) {
            least = left;
            limit = &window;
        }
    }
};

// The Antigravity star always represents Gemini, even when only Claude has data.
struct PoolLimits {
    Pool primary, claude;

    explicit PoolLimits(const AccountRow& row, bool details = false) {
        for (const auto& window : row.quota.windows) {
            if (row.account.provider != ProviderKind::Antigravity)
                primary.include(window, details);
            else if (const auto pool = quotaPool(window.name); pool == "Gemini")
                primary.include(window, details);
            else if (pool == "Claude")
                claude.include(window, details);
        }
    }
};

struct GadgetBuilder : Builder {
    const AppConfig& config;
    const View& view;
    TextMeasurer measure;

    GadgetBuilder(const AppConfig& accounts, const View& state)
        : Builder(state.light), config(accounts), view(state) {
        out.glassOpacity = static_cast<float>(std::clamp(config.opacity, 0, 100)) / 100.0f;
    }

    Item& quotaPercent(Rect rect, const QuotaWindow& window, float size, Align align, bool dim = false) {
        const auto left = remainingPercent(window);
        auto& value = text(rect, percent(left), size, Ink::Primary, true, align);
        value.mono = true;
        if (dim)
            value.opacity = colors::dimmedQuotaAlpha;
        else {
            const auto rgb = quotaGradient(view.light, static_cast<float>(left) / 100);
            value.rgb = view.light ? colors::scaleRgbSevenEighths(rgb) : rgb;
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
            add(secondary ? Mark::Claude : providerControl(row.account.provider).mark, center);
        if (resets) resetBadge(gauge, resets, compact);
    }

    void resetBadge(Rect gauge, int count, bool compact) {
        constexpr float stripHeight = 9, cardHeight = 13, stripExtra = 3, cardExtra = 5;
        constexpr float stripOverhang = 2.5f, cardOverhang = 1, bottomOverhang = 2;
        constexpr float stripFont = 8.5f, cardFont = 9;
        const float h = compact ? stripHeight : cardHeight;
        const float w = h + (count > 9 ? (compact ? stripExtra : cardExtra) : 0);
        const Rect pill{gauge.x + gauge.w + (compact ? stripOverhang : cardOverhang) - w,
                        gauge.y + gauge.h + bottomOverhang - h, w, h};
        const Rect halo{pill.x - kHalo, pill.y - kHalo, w + 2 * kHalo, h + 2 * kHalo};
        // A partial badge would misstate the count. Omit it at either clipping edge.
        if (compact && (halo.x < out.viewport.x || halo.x + halo.w > out.viewport.x + out.viewport.w)) return;
        box(halo, Ink::Glass, h / 2 + kHalo).opacity = *out.glassOpacity;
        auto& fill = box(pill, Ink::Accent, h / 2);
        if (view.light) fill.rgb = colors::lightResetBadge;
        auto& badge = text(pill, count > 9 ? L"9+" : std::to_wstring(count), compact ? stripFont : cardFont,
                           view.light ? Ink::White : Ink::DarkInk, true, Align::Center);
        badge.mono = true;
    }

    float failureCaption(const AccountQuota& quota, float y) {
        constexpr float dotGap = 3;
        auto& caption =
            text({kMetricX, y, kMetricWidth, kRowHeight}, failureReason(quota), kLabelSize, Ink::SecondaryText);
        // Fit a second line only when the entire reason fits. Longer copy gets native end trimming.
        if (measure(caption).width > kMetricWidth) {
            caption.wrap = true;
            caption.wrap = measure(caption, kMetricWidth).height <= kRingSize - 2;
        }
        const auto height = caption.wrap || quota.windows.empty() ? kRingSize : kRowHeight;
        caption.rect.h = height;
        const float firstLine = caption.wrap ? kRowHeight : height;
        const Rect dot{kMetricX - dotGap - kDotSize, y + (firstLine - kDotSize) / 2, kDotSize, kDotSize};
        box(dot, Ink::Primary, kDotSize / 2).rgb =
            view.light ? colors::scaleRgbSevenEighths(colors::syncFailed(true)) : colors::syncFailed(false);
        return height;
    }

    void poolBody(const AccountRow& row, float y, const Pool& pool, int resets = 0, bool secondary = false) {
        const auto* limit = pool.limit;
        constexpr float nestedInset = (kRingSize - kNestedRing) / 2;
        constexpr float labelWidth = 18, labelGap = 1, valueX = kMetricX + labelWidth + labelGap,
                        percentWidth = 34;
        constexpr float timerWidth = 64, emptySize = 11;
        if (secondary) {
            const Rect nested{kCardPad + nestedInset, y + nestedInset, kNestedRing, kNestedRing};
            ring(row, limit, nested, kNestedStroke, kNestedIcon, false, 0, true);
        } else {
            ring(row, limit, {kCardPad, y, kRingSize, kRingSize}, kRingStroke, kIconSize, false, resets);
        }
        if (!limit) {
            const auto& quota = row.quota;
            if (quota.windows.empty() && syncFailed(quota))
                failureCaption(quota, y);
            else
                text({kMetricX, y, kMetricWidth, kRingSize},
                     quota.windows.empty() ? L"Loading…" : L"Gemini unavailable", emptySize, Ink::SecondaryText);
            return;
        }
        const auto metric = [&](const QuotaWindow& window, std::wstring_view label, float top) {
            text({kMetricX, top, labelWidth, kRowHeight}, label, kLabelSize, Ink::SecondaryText).mono = true;
            quotaPercent({valueX, top, percentWidth, kRowHeight}, window, kValueSize, Align::Right);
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
        if (pool.five) metric(*pool.five, L"5h", pool.week ? y : y + kRowHeight / 2);
        if (pool.week) metric(*pool.week, L"Wk", pool.five ? y + kRowHeight : y + kRowHeight / 2);
    }

    void divider(float y, float inset = kCardPad) {
        add(Mark::Hairline, {inset, y, out.width - 2 * inset, kDividerHeight}, Ink::Divider);
    }

    float accountBlock(const AccountRow& row, float top) {
        const PoolLimits limits(row, true);
        const auto provider = row.account.provider;
        const auto& quota = row.quota;
        constexpr float tierLimit = 72, resetRowGap = 6, resetRowHeight = 14;
        constexpr float resetIcon = 10, resetLabelX = kMetricX + resetIcon + kColumnGap;
        constexpr float expiryLimit = 65;
        const float right = out.width - kCardPad;
        float y = top + kAccountPad;
        auto& name = text({kCardPad, y, 0, kAccountHeaderHeight}, utf8ToWide(providerLabel(provider).name),
                          kValueSize, Ink::Primary, true);
        // Round measured bounds outwards. The email yields space to the provider name and capped tier.
        name.rect.w = std::ceil(measure(name).width);
        const float emailX = name.rect.x + name.rect.w + kColumnGap;
        float emailRight = right;
        if (const auto plan = quotaLabel(quota.tier); !plan.empty()) {
            auto& tier = text({0, y, 0, kAccountHeaderHeight}, utf8ToWide(plan), kAccountSize, Ink::Primary, true,
                              Align::Right);
            tier.rgb = providerControl(provider).tier(view.light);
            tier.rect.w = std::min(tierLimit, std::ceil(measure(tier).width));
            tier.rect.x = right - tier.rect.w;
            emailRight = tier.rect.x - kColumnGap;
        }
        text({emailX, y, emailRight - emailX, kAccountHeaderHeight}, utf8ToWide(quotaEmail(quota.email)),
             kAccountSize, Ink::SecondaryText);
        y += kAccountHeaderHeight + kBlockGap;
        const auto active = activeSavedResets(row, view.now);
        poolBody(row, y, limits.primary, active.count);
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
                detail.rect.w = std::min(expiryLimit, std::ceil(measure(detail).width));
                detail.rect.x = right - detail.rect.w;
                out.items[countIndex].rect.w -= detail.rect.w + kColumnGap;
            }
            y += resetRowHeight;
        }
        if (limits.claude.limit) {
            divider(y + kPoolGap);
            y += 2 * kPoolGap + kDividerHeight;
            poolBody(row, y, limits.claude, 0, true);
            y += kRingSize;
        }
        if (!quota.windows.empty() && !quota.error.empty()) {
            y += kColumnGap;
            y += failureCaption(quota, y);
        }
        return y + kAccountPad - top;
    }

    bool highlight(Rect rect, Action action, float radius) {
        if (view.hover.action != action && view.focus.action != action) return false;
        box(rect, view.light ? Ink::Tonal : Ink::Elevated, radius).opacity =
            colors::controlAlpha(view.press.action == action);
        return true;
    }

    void button(float x, float y, float size, Mark mark, Action action, const wchar_t* tip,
                float radius = kButtonRadius) {
        const Rect rect{x, y, size, size};
        highlight(rect, action, radius);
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
        const Rect sync{labelInset, buttonY, refreshX - 2 * labelInset, buttonSize};
        const bool highlighted = warning && highlight(sync, Action::Freshness, buttonRadius);
        const float x = warning ? kCardPad + kDotSize + dotGap : kCardPad;
        auto& label = text({x, buttonY, refreshX - labelInset - x, buttonSize}, status.label(view), kCaptionSize,
                           Ink::SecondaryText);
        if (warning) {
            auto color = view.light ? colors::scaleRgbSevenEighths(status.color(true)) : status.color(false);
            if (highlighted) {
                if (view.light)
                    color = colors::scaleRgbSevenEighths(color);
                else if (status.failed)
                    color = colors::destructive(false);
            }
            label.rgb = color;
            const Rect dot{kCardPad, (headerHeight - kDotSize) / 2, kDotSize, kDotSize};
            box(dot, Ink::Primary, kDotSize / 2).rgb = color;
        }
        region(sync, Action::Freshness, L"Show sync details");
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
            const float height = accountBlock(config.rows[i], y);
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
        constexpr float oneDigit = 14;
#ifdef __APPLE__
        // Core Text's 11-point monospaced glyphs advance about 6.8 points each, including '%'.
        constexpr float twoDigits = 21, threeDigits = 28;
#else
        constexpr float twoDigits = 20, threeDigits = 27;
#endif
        const int left = limit ? remainingPercent(*limit) : 0;
        return left == 100 ? threeDigits : left >= 10 ? twoDigits : oneDigit;
    }

    void stripDot(float x, float y, uint32_t color) {
        constexpr float diameter = kDotSize + 2 * kHalo;
        box({x - kHalo, y - kHalo, diameter, diameter}, view.light ? Ink::LightTaskbar : Ink::DarkTaskbar,
            diameter / 2);
        box({x, y, kDotSize, kDotSize}, Ink::Primary, kDotSize / 2).rgb = color;
    }

    void stripAccount(const AccountRow& row, const PoolLimits& limits, Rect gauge, bool menu) {
        constexpr float menuStroke = 2, stripStroke = 2.2f, menuIcon = 8, stripIcon = 10;
        const auto& quota = row.quota;
        const auto* limit = limits.primary.limit;
        const Rect value{gauge.x + gauge.w + kValueGap, 0, valueWidth(limit), out.height};
        ring(row, limit, gauge, menu ? menuStroke : stripStroke, menu ? menuIcon : stripIcon, true,
             menu ? 0 : activeSavedResets(row, view.now).count);
        if (limits.claude.limit) {
            // The corner dot follows the displayed Claude percentage, inclusive at a rounded 20%.
            const int left = remainingPercent(*limits.claude.limit);
            if (left <= kLowClaudePercent)
                stripDot(gauge.x + gauge.w - kDotSize, gauge.y, quotaGradient(view.light, left / 100.f));
        }
        if (!limit) {
            const bool unavailable = !quota.windows.empty() || quota.fetchedEpoch || !quota.error.empty();
            if (unavailable)
                text(value, L"!", kStripText, Ink::SecondaryText, true);
            else
                text(value, L"…", 12, Ink::Primary, true);
            return;
        }
        const bool dim = !quota.error.empty() || isQuotaStale(quota, view.now);
        quotaPercent(value, *limit, kStripText, Align::Left, dim);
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
            x += kMenuRing + kValueGap + valueWidth(limits.primary.limit) + 2 * stripInset;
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
        const float left = (config.isDocked() ? taskbarPad : stripPadding) - stripInset;
        out.regions.reserve(config.rows.size() + 2);
        out.items.reserve(24); // Only visible slots are painted.
        out.cornerRadius = height / 2;
        out.height = height;
        const bool controls = !config.isDocked() || view.hovered || view.focus.action != Action::Surface;
        if (config.isDocked()) out.glassOpacity = controls ? colors::taskbarHoverAlpha(view.light) : 0.f;
        // Reserve the expanded controls even at rest. Scroll only to whole account boundaries.
        const float available = view.maxWidth - left - compactControlsWidth;
        clipped = true;
        float content = 0;
        for (size_t i = 0; i < config.rows.size(); ++i) {
            const float w =
                2 * stripInset + kStripRing + kValueGap + valueWidth(PoolLimits(config.rows[i]).primary.limit);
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
            if (static_cast<int>(i) == view.hoveredRow()) {
                const Rect pill{slot.x, hoverInset, slot.w, height - 2 * hoverInset};
                auto& tint = box(pill, Ink::Tonal, hoverRadius);
                if (!config.isDocked()) tint.opacity = colors::compactHoverAlpha(view.light);
            }
            const auto& row = config.rows[i];
            stripAccount(row, PoolLimits(row), {slot.x + stripInset, ringY, kStripRing, kStripRing}, false);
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
            if (config.isDocked())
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
    bool first = true;
    for (const auto& row : rows) {
        const auto& quota = row.quota;
        const auto name = providerLabel(row.account.provider).name;
        const auto email = quotaEmail(quota.email);
        if (status.failed) {
            if (!syncFailed(quota)) continue;
            result += first ? L"\n" : L"\n\n";
            first = false;
            result += utf8ToWide(name);
            if (!email.empty()) result += L" · " + utf8ToWide(email);
            result += L"\n" + failureReason(quota) + L"\n";
        } else {
            result += L"\n";
            if (rows.size() > 1) result += utf8ToWide(email.empty() ? name : email) + L" · ";
        }
        wchar_t stamp[40]{};
        const auto local = localTime(quota.fetchedEpoch);
        if (!quota.windows.empty() && local.tm_mday &&
            std::wcsftime(stamp, std::size(stamp), L"%Y-%m-%d %H:%M:%S", &local))
            result += std::wstring(L"Last success ") + stamp;
        else
            result += L"No successful sync yet";
    }
    if (status.failed || status.stale) {
        result += L'\n';
        result += syncRetryHint;
    }
    return result;
}

std::wstring compactSyncDetail(const AppConfig& config, const View& view, Hit hit) {
    const auto index = static_cast<size_t>(hit.index);
    if (!config.isCompact() || hit.action != Action::Detail || index >= config.rows.size()) return {};
    const auto& row = config.rows[index];
    if (!syncFailed(row.quota) && (row.quota.windows.empty() || !isQuotaStale(row.quota, view.now))) return {};
    return freshnessDetail({&row, 1}, view);
}

std::string_view shortAccountLabel(const std::vector<AccountRow>& rows, size_t index) {
    const auto& row = rows.at(index);
    const auto email = quotaEmail(row.quota.email);
    if (email.empty()) return providerLabel(row.account.provider).name;
    const auto prefix = email.substr(0, email.find('@'));
    for (const auto& other : rows) {
        const auto otherEmail = quotaEmail(other.quota.email);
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
    size_t rowsLeft = rows.size();
    const auto appendRow = [&](size_t i) {
        const auto& row = rows[i];
        std::wstring token;
        if (rowsLeft != rows.size()) token += L'\n';
        token += utf8ToWide(providerLabel(row.account.provider).name);
        if (!quotaEmail(row.quota.email).empty() && std::ranges::any_of(rows, [&](const AccountRow& other) {
                return &other != &row && other.account.provider == row.account.provider;
            })) {
            token += L" (";
            token += utf8ToWide(shortAccountLabel(rows, i));
            token += L')';
        }
        token += L" · ";
        const bool lastRow = --rowsLeft == 0;
        if (syncFailed(row.quota)) {
            token += failureReason(row.quota);
            append(token, lastRow && row.quota.windows.empty());
            if (truncated || row.quota.windows.empty()) return;
            token = L" · ";
        }
        if (row.quota.windows.empty()) {
            token += L"Loading…";
            append(token, lastRow);
            return;
        }
        size_t windowsLeft = row.quota.windows.size();
        const auto appendWindow = [&](const QuotaWindow& window) {
            if (truncated) return;
            token += quotaWindowLabel(window.name);
            token += L' ';
            token += percent(remainingPercent(window));
            --windowsLeft;
            append(token, lastRow && !windowsLeft);
            token = L" ";
        };
        if (quotaWindowsInOrder(row.quota))
            std::ranges::for_each(row.quota.windows, appendWindow);
        else
            visitWindowsByRank(row.quota, appendWindow);
    };
    // Keep actionable text ahead of healthy values within the notification area's short budget.
    for (bool failed : {true, false}) {
        if (failed && !status.failed) continue;
        for (size_t i = 0; i < rows.size() && !truncated; ++i)
            if (syncFailed(rows[i].quota) == failed) appendRow(i);
    }
    return result;
}

MenuItems buildTrayContextMenu(bool visible, DisplayStyle style) {
    MenuItems items{{Action::Refresh, L"Refresh", Mark::Refresh}};
    if (style != DisplayStyle::Normal)
        items.push_back({Action::ModeNormal, style == DisplayStyle::Taskbar ? L"Float" : L"Expand", Mark::Expand});
    if (style != DisplayStyle::Compact) items.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
    if (style != DisplayStyle::Taskbar) items.push_back({Action::ModeTaskbar, systemBarLabel(), Mark::Taskbar});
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

MenuItems buildWidgetContextMenu(DisplayStyle style, const AccountRow* row, bool busy, int64_t now) {
    auto items = buildTrayContextMenu(true, style);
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
    for (const auto part : {quotaLabel(quota.tier), quotaEmail(quota.email)})
        if (!part.empty()) account += L" · " + utf8ToWide(part);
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
    if (config.isDocked() && !view.barFlyout) return makeTaskbarLayout(config, view);
#endif
    GadgetBuilder builder(config, view);
    if (config.isCompact())
        builder.compact();
    else
        builder.normal();
    return std::move(builder.out);
}

} // namespace qg
