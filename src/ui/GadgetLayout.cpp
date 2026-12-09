#include "Layout.h"
#include "core/Types.h"
#include "providers/ProviderCommon.h"
#include <algorithm>
#include <cmath>
#include <ctime>

namespace qg {

std::wstring_view View::tooltip(Hit target) const {
    if (target.action != Action::UpdateApp || !manualUpdateFeedback) return target.tip;
    if (appUpdateStatus == L"Up to date") return {};
    return appUpdateStatus;
}

bool View::setPointer(Hit target, Hit down) {
    if (down.action != Action::SetOpacity && (target.action != down.action || target.index != down.index)) down = {};
    const int row = face == Face::Gadget && target.action == Action::Detail ? target.index : -1;
    if (hoveredAction == target.action && hoveredIndex == target.index && hoveredRow == row &&
        pressedAction == down.action && pressedIndex == down.index) return false;
    hoveredAction = target.action;
    hoveredIndex = target.index;
    hoveredRow = row;
    pressedAction = down.action;
    pressedIndex = down.index;
    return true;
}
void View::setFace(Face next) {
    if (face != next) manualUpdateFeedback = false;
    face = next;
    scroll = 0;
    setPointer({});
}

Mark providerMark(ProviderKind p) {
    if (p == ProviderKind::Codex) return Mark::Codex;
    return p == ProviderKind::Claude ? Mark::Claude : Mark::Antigravity;
}
Builder::Builder(bool light) {
    out.light = light;
}
Item& Builder::add(Mark mark, Rect r, Ink ink, float radius) {
    auto& e = out.items.emplace_back();
    e.mark = mark;
    e.rect = r;
    e.ink = ink;
    e.radius = radius;
    e.clipped = clipped;
    return e;
}
void Builder::box(Rect r, Ink ink, float radius) {
    add(Mark::Box, r, ink, radius);
}
Item& Builder::text(Rect r, std::wstring_view value, float size, Ink ink, bool bold, Align align) {
    auto& e = add(Mark::Text, r, ink);
    e.text = value;
    e.size = size;
    e.bold = bold;
    e.align = align;
    return e;
}
void Builder::region(Rect r, Action action, std::wstring_view tip, int i) {
    out.regions.push_back({r, {action, i, tip}, clipped});
}
void Builder::control(Rect r, Mark m, Action a, const wchar_t* tip, float angle) {
    add(m, r, Ink::Secondary).angle = angle;
    region(r, a, tip);
}
void Builder::vertical(float clipTop, float contentHeight, const View& v) {
    out.height = std::min(contentHeight, std::max(94.0f, v.maxHeight));
    out.viewport = {0, clipTop, out.width, out.height - clipTop - 4};
    out.maxScroll = contentHeight - out.height;
    out.scroll = std::clamp(v.scroll, 0.0f, out.maxScroll);
    for (auto& e : out.items)
        if (e.clipped) e.rect.y -= out.scroll;
    for (auto& r : out.regions)
        if (r.clipped) r.rect.y -= out.scroll;
    for (auto& c : out.cards) c.y -= out.scroll;
}

bool Rect::contains(float px, float py) const {
    return px >= x && py >= y && px < x + w && py < y + h;
}

Hit Layout::hit(float x, float y) const {
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        if ((!it->clipped || viewport.contains(x, y)) && it->rect.contains(x, y))
            return it->hit;
    }
    return {};
}

bool Layout::togglesOnDoubleClick(float x, float y, Face face) const {
    if (face != Face::Gadget || !Rect{0, 0, width, height}.contains(x, y)) return false;
    const auto action = hit(x, y).action;
    return action == Action::Surface || action == Action::Detail;
}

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
std::wstring timeText(const std::tm& time, const wchar_t* format) {
    wchar_t buffer[32]{};
    if (time.tm_mday) std::wcsftime(buffer, std::size(buffer), format, &time);
    return buffer;
}
std::wstring dateText(const std::tm& time) {
    auto date = timeText(time, L"%b");
    if (!date.empty()) {
        date += L' ';
        appendNumber(date, time.tm_mday);
    }
    return date;
}
std::wstring percent(const QuotaWindow& window) {
    auto label = std::to_wstring(remainingPercent(window));
    label += L'%';
    return label;
}

std::wstring formatFreshnessAge(int64_t age) {
    if (age < 60) return L"just now";
    if (age < 3600) return std::to_wstring(age / 60) + L"m ago";
    if (age < 86400) return std::to_wstring(age / 3600) + L"h ago";
    return std::to_wstring(age / 86400) + L"d ago";
}

struct PoolWindows {
    const QuotaWindow* five{};
    const QuotaWindow* week{};
    const QuotaWindow* other{};
    const QuotaWindow* primary() const {
        if (five && week && remainingPercent(*week) <= remainingPercent(*five)) return week;
        return single();
    }
    const QuotaWindow* single() const { return five ? five : week ? week : other; }
};

PoolWindows poolWindows(const AccountQuota& quota, std::string_view pool) {
    PoolWindows result;
    for (const auto& window : quota.windows) {
        if (!pool.empty() && quotaPool(window.name) != pool) continue;
        if (quotaPeriod(window.name) == QuotaPeriod::FiveHour)
            result.five = &window;
        else if (quotaPeriod(window.name) == QuotaPeriod::Weekly)
            result.week = &window;
        else if (!result.other)
            result.other = &window;
    }
    return result;
}

struct GadgetBuilder : Builder {
    const AppConfig& cfg;
    const View& v;
    GadgetBuilder(const AppConfig& config, const View& view) : Builder(view.light), cfg(config), v(view) {
        out.glassOpacity = static_cast<float>(std::clamp(cfg.opacity, 0, 100)) / 100.0f;
    }
    void quotaPercent(Rect r, const QuotaWindow& w, Align align, float size = 12) {
        auto& pct = text(r, percent(w), size, Ink::Primary, true, align);
        pct.mono = true;
        pct.rgb = quotaGradient(v.light, static_cast<float>(remainingPercent(w)) / 100);
    }
    void radialValue(const QuotaWindow& w, std::wstring_view label, float y) {
        if (!label.empty()) text({56, y, 18, 19}, label, 11, Ink::SecondaryText).mono = true;
        quotaPercent({76, y, 42, 19}, w, Align::Right);
        text({120, y, 53, 19}, formatCountdown(w.resetEpoch, v.now), 11, Ink::SecondaryText, false, Align::Right)
            .mono = true;
    }
    void gaugeArcs(const PoolWindows& windows, Rect gauge, float stroke) {
        auto arc = [&](const QuotaWindow& w, float start, float sweep) {
            auto& item = add(Mark::Arc, gauge);
            item.radius = (gauge.w - stroke) / 2;
            item.size = stroke;
            item.angle = start;
            item.sweep = sweep;
            item.fraction = std::isfinite(w.usedPercent)
                                ? static_cast<float>(std::clamp(100.0 - w.usedPercent, 0.0, 100.0) / 100)
                                : 0;
        };
        if (windows.five && windows.week) {
            arc(*windows.five, -140, 100);
            arc(*windows.week, 190, -200);
        } else if (const auto* single = windows.single()) {
            arc(*single, -90, 360);
        }
    }
    static Rect gaugeCenter(Rect gauge, float icon) {
        const float inset = (gauge.w - icon) / 2;
        return {gauge.x + inset, gauge.y + inset, icon, icon};
    }
    void gaugeIcon(const AccountRow& row, const PoolWindows& windows, Rect gauge, float stroke, float icon) {
        gaugeArcs(windows, gauge, stroke);
        const auto center = gaugeCenter(gauge, icon);
        if (v.resetting == row.account) add(Mark::Refresh, center, Ink::Accent).angle = v.spin;
        else add(providerMark(row.account.provider), center);
        if (row.quota.savedResets > 0) resetBadge(gauge, row.quota.savedResets);
    }
    bool haloFits(Rect halo) const {
        return halo.x >= out.viewport.x && halo.x + halo.w <= out.viewport.x + out.viewport.w;
    }
    void gaugeHalo(Rect halo, float radius) {
        add(Mark::Box, halo, Ink::Glass, radius).opacity = *out.glassOpacity;
    }
    void claudeWarning(Rect gauge, const AccountQuota& quota, bool menuBar = false) {
        int remaining = 100;
        for (const auto& w : quota.windows)
            if (quotaPool(w.name) == "Claude") remaining = std::min(remaining, remainingPercent(w));
        if (remaining > 20) return;
        if (menuBar) {
            add(Mark::Box, {gauge.x + 14, gauge.y, 4.4f, 4.4f}, Ink::Primary, 2.2f).rgb =
                quotaGradient(v.light, remaining / 100.f);
            return;
        }
        const Rect dot{gauge.x + 20.5f, gauge.y - 0.5f, 6, 6};
        const Rect halo{dot.x - 1.5f, dot.y - 1.5f, 9, 9};
        if (!haloFits(halo)) return;
        if (!cfg.taskbar) gaugeHalo(halo, 4.5f);
        add(Mark::Box, dot, Ink::Primary, 3).rgb = quotaGradient(v.light, remaining / 100.f);
    }
    void resetBadge(Rect gauge, int count) {
        struct Style {
            float right, bottom, height, overflowWidth, fontSize;
        };
        // The halo ends at the adjacent text column in each mode.
        static constexpr Style styles[]{{39.5f, 39.5f, 14, 6, 9}, {27.5f, 28, 12, 5, 8}};
        const bool compact = gauge.w == 26;
        const auto& style = styles[compact];
        const bool capped = count > 9;
        const float radius = style.height / 2;
        const float width = style.height + (capped ? style.overflowWidth : 0);
        const float right = gauge.x + style.right;
        const Rect pill{right - width, gauge.y + style.bottom - style.height, width, style.height};
        const Rect halo{pill.x - 1.5f, pill.y - 1.5f, pill.w + 3, pill.h + 3};
        if (compact && !haloFits(halo)) return;
        if (!compact || !cfg.taskbar) gaugeHalo(halo, radius + 1.5f);
        auto& fill = add(Mark::Box, pill, Ink::Accent, radius);
        if (v.light) fill.rgb = 0x2563eb;
        static constexpr wchar_t digits[] = L"0123456789+";
        const std::wstring_view label{digits + (capped ? 9 : count), capped ? 2u : 1u};
        text(pill, label, style.fontSize, v.light ? Ink::White : Ink::DarkInk, true, Align::Center).mono = true;
    }
    void accountBlock(const AccountRow& row, float& y) {
        const auto provider = row.account.provider;
        const auto& quota = row.quota;
        const float right = out.width - 11;
        float nameRight = right;
        if (!quota.tier.empty()) {
            struct Tint { uint32_t dark, lightFill, lightText; };
            const Tint tint = provider == ProviderKind::Codex ? Tint{0x86efac, 0x16a34a, 0x15803d} :
                              provider == ProviderKind::Claude ? Tint{0xfcd34d, 0xd97706, 0xb45309} :
                                                                 Tint{0x93c5fd, 0x2563eb, 0x1d4ed8};
            const auto label = utf8ToWide(quota.tier);
            const float width = std::clamp(12.f + static_cast<float>(label.size()) * 5.4f, 30.f, 76.f);
            const Rect pill{right - width, y, width, 15};
            auto& fill = add(Mark::Box, pill, Ink::Primary, 7.5f);
            fill.rgb = v.light ? tint.lightFill : tint.dark;
            fill.opacity = v.light ? .12f : provider == ProviderKind::Antigravity ? .16f : .15f;
            text(pill, label, 9, Ink::Primary, true, Align::Center).rgb = v.light ? tint.lightText : tint.dark;
            nameRight = pill.x - 6;
        }
        text({11, y, nameRight - 11, 15}, utf8ToWide(providerName(provider)), 11.5f, Ink::Primary, true);
        if (!quota.email.empty()) {
            text({11, y + 16, right - 11, 14}, utf8ToWide(quota.email), 10, Ink::SecondaryText);
            y += 32;
        } else {
            y += 19;
        }

        const bool ag = provider == ProviderKind::Antigravity;
        const auto windows = poolWindows(quota, ag ? "Gemini" : "");
        gaugeIcon(row, windows, {11, y, 38, 38}, 4, 16);
        if (windows.five && windows.week) {
            radialValue(*windows.five, L"5h", y);
            radialValue(*windows.week, L"Wk", y + 19);
        } else if (const auto* single = windows.single()) {
            if (windows.other == single) {
                text({56, y, 117, 19}, quotaWindowLabel(single->name), 11, Ink::SecondaryText);
                radialValue(*single, {}, y + 19);
            } else {
                radialValue(*single, windows.five ? L"5h" : L"Wk", y + 9.5f);
            }
        } else {
            std::wstring_view status;
            if (ag && !row.quota.windows.empty())
                status = L"Gemini unavailable";
            else if (row.quota.fetchedEpoch || !row.quota.error.empty())
                status = L"Quota unavailable";
            else
                status = L"Loading…";
            text({56, y, 117, 38}, status, 11, Ink::SecondaryText);
        }
        y += 38;
        if (ag) {
            const auto claude = poolWindows(row.quota, "Claude");
            if (const auto* single = claude.single()) {
                const float subTop = y + 4;
                const bool dual = claude.five && claude.week;
                const Rect gauge{14, subTop + (dual ? 3 : 0), 32, 32};
                gaugeArcs(claude, gauge, 3.5f);
                add(Mark::Claude, gaugeCenter(gauge, 14.0f));
                if (dual) {
                    radialValue(*claude.five, L"5h", subTop);
                    radialValue(*claude.week, L"Wk", subTop + 19);
                } else {
                    radialValue(*single, claude.five ? L"5h" : claude.week ? L"Wk" : L"", subTop + 6.5f);
                }
                y = subTop + (dual ? 38 : 32);
            }
        }
        if (!quota.windows.empty() && isQuotaStale(quota, v.now)) {
            std::wstring status = L"Cached";
            if (quota.fetchedEpoch > 0) status += L" · " + formatFreshnessAge(v.now - quota.fetchedEpoch);
            text({11, y + 3, right - 11, 14}, status, 9.5f, Ink::SecondaryText);
            y += 17;
        }
    }
    void normal() {
        out.width = normalCardWidth;
        clipped = true;
        constexpr float firstRow = 12.0f;
        float y = firstRow;
        for (size_t i = 0; i < cfg.rows.size(); ++i) {
            if (i > 0) {
                add(Mark::Box, {11, y + 5, out.width - 22, 1}, Ink::Divider).opacity = std::min(1.0f, *out.glassOpacity * 2);
                y += 11;
            }
            const float top = y;
            accountBlock(cfg.rows[i], y);
            const float hitTop = i == 0 ? top : top - 5.5f;
            const float hitBottom = i + 1 == cfg.rows.size() ? y : y + 5.5f;
            region({0, hitTop, out.width, hitBottom - hitTop}, Action::Detail, {}, static_cast<int>(i));
        }
        if (cfg.rows.empty()) {
            text({6, y, out.width - 12, 28}, L"Add an account in Settings", 11, Ink::SecondaryText, false, Align::Center);
            y += 28;
        }
        vertical(firstRow - 4, y + 12, v);
    }
    void menuBar() {
        out.height = 22;
        out.width = cfg.rows.empty() ? 0 : 10 + 56 * static_cast<float>(cfg.rows.size());
        out.glass = false;
        out.cornerRadius = 0;
        float x = 6;
        for (const auto& row : cfg.rows) {
            const bool ag = row.account.provider == ProviderKind::Antigravity;
            const auto windows = poolWindows(row.quota, ag ? "Gemini" : "");
            const Rect gauge{x, 2, 18, 18};
            gaugeArcs(windows, gauge, 2.2f);
            add(providerMark(row.account.provider), gaugeCenter(gauge, 9));
            if (ag) claudeWarning(gauge, row.quota, true);
            const Rect value{x + 21, 0, 35, 22};
            if (const auto* primary = windows.primary()) quotaPercent(value, *primary, Align::Left, 11);
            else text(value, L"—", 11, Ink::SecondaryText);
            x += 56;
        }
    }
    void compact() {
        constexpr float pitch = 71, left = 9, clipLeft = 6;
        out.cornerRadius = 20;
        const bool showControls = !cfg.taskbar || v.hovered;
        const float controlsWidth = showControls ? compactControlsWidth : taskbarRestPadding;
        if (cfg.taskbar) {
            out.cornerRadius = 8;
            out.glassOpacity = !showControls ? 0.0f : v.light ? 0.48f : 0.08f;
        }

        // Fit accounts against the expanded width so hover never clips or scrolls them.
        constexpr float expandedChrome = left + compactControlsWidth;
        const float content = cfg.rows.empty() ? 80.0f : pitch * static_cast<float>(cfg.rows.size());
        const float expandedWidth = std::min(content + expandedChrome, std::max(pitch + expandedChrome, v.maxWidth));
        const float controlsX = expandedWidth - compactControlsWidth;
        out.width = controlsX + controlsWidth;
        out.height = 40;
        out.viewport = {clipLeft, 0, controlsX - clipLeft, out.height};
        out.maxScroll = content - (controlsX - left);
        out.scroll = std::clamp(v.scroll, 0.0f, out.maxScroll);
        clipped = true;
        float x = left - out.scroll;
        for (size_t i = 0; i < cfg.rows.size() && x < controlsX; ++i, x += pitch) {
            if (x + pitch <= out.viewport.x) continue;
            const auto& row = cfg.rows[i];
            const bool ag = row.account.provider == ProviderKind::Antigravity;
            const auto windows = poolWindows(row.quota, ag ? "Gemini" : "");
            if (static_cast<int>(i) == v.hoveredRow) box({x - 3, 4, pitch - 2, 32}, Ink::Tonal, 14);
            const Rect gauge{x, 7, 26, 26};
            gaugeIcon(row, windows, gauge, 2.8f, 13);
            if (ag) claudeWarning(gauge, row.quota);
            const Rect value{x + 29, 5, 36, out.height - 10};
            if (const auto* primary = windows.primary())
                quotaPercent(value, *primary, Align::Left);
            else
                text(value, L"—", 12, Ink::SecondaryText);
            region({x, 0, pitch, out.height}, Action::Detail, {}, static_cast<int>(i));
        }
        if (cfg.rows.empty()) text({x, 0, 80, out.height}, L"No accounts", 11, Ink::SecondaryText);
        clipped = false;
        if (!showControls) return;
        const auto inlineControl = [&](float buttonX, Mark mark, Action action, const wchar_t* tip, float angle = 0) {
            if (v.hoveredAction == action)
                add(Mark::Box, {buttonX + 1, 9, 20, 22}, v.light ? Ink::Tonal : Ink::Elevated, 7).opacity =
                    v.pressedAction == action ? .65f : 1.f;
            control({buttonX, 0, compactControlWidth, out.height}, mark, action, tip, angle);
        };
        inlineControl(controlsX, Mark::Refresh, Action::Refresh, L"Refresh", v.spin);
        if (cfg.taskbar)
            inlineControl(controlsX + compactControlWidth, Mark::Expand, Action::ModeNormal, L"Float");
        else
            inlineControl(controlsX + compactControlWidth, Mark::Taskbar, Action::ModeTaskbar, systemBarLabel());
    }
};
} // namespace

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

std::wstring formatAccountTooltip(const AccountRow& row, int64_t now) {
    auto tip = utf8ToWide(providerName(row.account.provider));
    const auto& quota = row.quota;
    if (!quota.tier.empty()) {
        tip += L" · ";
        tip += utf8ToWide(quota.tier);
    }
    if (!quota.email.empty()) {
        tip += L'\n';
        tip += utf8ToWide(quota.email);
    }
    const auto today = localTime(now);
    forEachQuotaWindow(quota, [&](const QuotaWindow& window) {
        tip += L'\n';
        tip += quotaWindowLabel(window.name);
        tip += L" · ";
        tip += percent(window);
        const auto countdown = formatCountdown(window.resetEpoch, now);
        if (countdown.empty()) return;
        tip += L" · ";
        if (countdown != L"due") tip += L"in ";
        tip += countdown;
        const auto reset = localTime(window.resetEpoch);
        const bool sameDay = reset.tm_year == today.tm_year && reset.tm_yday == today.tm_yday;
        const auto stamp = timeText(reset, L"%H:%M");
        if (!stamp.empty()) {
            tip += L" (";
            if (!sameDay) {
                const auto date = dateText(reset);
                if (!date.empty()) {
                    tip += date;
                    tip += L' ';
                }
            }
            tip += stamp;
            tip += L')';
        }
    });
    if (quota.savedResets > 0 || (quota.savedResets == 0 && row.account.provider == ProviderKind::Codex)) {
        tip += L'\n';
        appendNumber(tip, quota.savedResets);
        tip += quota.savedResets == 1 ? L" saved reset" : L" saved resets";
        const wchar_t* separator = L" · exp. ";
        for (const auto expiry : quota.resetExpiries) {
            const auto date = dateText(localTime(expiry));
            if (date.empty()) continue;
            tip += separator;
            tip += date;
            separator = L", ";
        }
    }
    if (!quota.windows.empty()) {
        const bool stale = isQuotaStale(quota, now);
        if (stale) tip += L"\nCached quota";
        if (quota.fetchedEpoch > 0 && now >= quota.fetchedEpoch) {
            tip += stale ? L" · " : L"\nUpdated ";
            tip += formatFreshnessAge(now - quota.fetchedEpoch);
        }
    }
    if (!quota.error.empty()) {
        tip += L'\n';
        tip += utf8ToWide(quota.error);
    }
    return tip;
}

std::string_view shortAccountLabel(const std::vector<AccountRow>& rows, size_t index) {
    const auto& row = rows.at(index);
    const std::string_view email = row.quota.email;
    if (email.empty()) return providerName(row.account.provider);
    const auto prefix = email.substr(0, email.find('@'));
    const auto wide = utf8ToWide(prefix);
    for (const auto& other : rows) {
        const std::string_view otherEmail = other.quota.email;
        if (&other != &row && equalAsciiFolded(wide, utf8ToWide(otherEmail.substr(0, otherEmail.find('@')))) &&
            !sameAccountEmail(row.quota.email, other.quota.email))
            return email;
    }
    return prefix;
}

std::wstring formatTraySummary(const std::vector<AccountRow>& rows, size_t maxChars) {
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
            token += L'—';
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
    if (taskbar) {
        items.push_back({Action::ModeNormal, L"Float", Mark::Expand});
        items.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
    } else if (compact) {
        items.push_back({Action::ModeNormal, L"Expand", Mark::Expand});
        items.push_back({Action::ModeTaskbar, systemBarLabel(), Mark::Taskbar});
    } else {
        items.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
        items.push_back({Action::ModeTaskbar, systemBarLabel(), Mark::Taskbar});
    }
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

Layout makeAccountHoverLayout(const AccountRow& row, const View& view) {
    const AppConfig config;
    GadgetBuilder builder(config, view);
    builder.out.width = normalCardWidth;
    builder.out.glassOpacity = 1.f;
    builder.out.cornerRadius = 14;
    float y = 10;
    builder.accountBlock(row, y);
    builder.out.height = y + 10;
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
