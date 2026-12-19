#include "Test.h"
#include "ui/Layout.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <random>

namespace qg::test {

namespace {
bool hasAction(const Layout& layout, Action action) {
    return std::ranges::any_of(layout.regions, [&](const Region& region) { return region.hit.action == action; });
}

void checkBounds(const Layout& layout) {
    const auto inside = [&](Rect r) {
        return r.x >= 0 && r.y >= 0 && r.w >= 0 && r.h >= 0 && r.x + r.w <= layout.width &&
               r.y + r.h <= layout.height;
    };
    require(std::isfinite(layout.width) && std::isfinite(layout.height), "nonfinite layout size");
    for (const auto& item : layout.items)
        require(inside(item.rect), "invalid paint rectangle");
    for (size_t i = 0; i < layout.regions.size(); ++i) {
        const auto& region = layout.regions[i];
        const auto a = region.rect;
        require(inside(a), "invalid hit rectangle");
        if (!a.w || !a.h) continue;
        require(layout.hit(a.x + a.w / 2, a.y + a.h / 2) == region.hit, "hit center maps to wrong action");
        for (size_t j = 0; j < i; ++j) {
            const auto b = layout.regions[j].rect;
            require(!b.w || !b.h || a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y,
                    "overlapping hit targets");
        }
    }
}

void syncDiagnostics() {
    AppConfig config;
    View view;
    view.now = 1700000000;
    config.rows = {{{ProviderKind::Codex, L"private-profile"}, {}}, {{ProviderKind::Claude, {}}, {}}};
    auto& cached = config.rows.front().quota;
    cached.email = "demo@example.test";
    cached.windows = {{"5h", 25, view.now + 3600}};
    cached.savedResets = 1;
    cached.fetchedEpoch = view.now - 30;
    cached.error = "Request timed out";
    config.rows.back().quota.error = "Open Claude Desktop to refresh";
    const auto detail = freshnessDetail(config.rows, view);
    require(
        detail.starts_with(L"Sync failed\nCodex · demo@example.test\nRequest timed out\nLast success ") &&
            detail.ends_with(
                L"\nClaude\nOpen Claude Desktop to refresh\nNo successful sync yet\nSelect Refresh to retry") &&
            detail.find(L"private-profile") == detail.npos,
        "account-specific diagnostics use local labels");
    const auto tray = formatTraySummary(config.rows, 127, view.now);
    require(tray == L"Sync failed · Codex · Request timed out · 5h 75%\nClaude · Open Claude Desktop to refresh",
            "tray retains the reasons and cached values");
    require(!canUseSavedReset(config.rows.front(), activeSavedResets(config.rows.front(), view.now)),
            "failed cached samples cannot redeem a credit");
    for (bool docked : {false, true}) {
        config.setDisplayStyle(docked ? DisplayStyle::Taskbar : DisplayStyle::Normal);
        view.barFlyout = docked;
        const auto idle = makeLayout(config, view);
        checkBounds(idle);
        const auto sync = idle.hit(22, 14);
        require(sync.action == Action::Freshness && view.tooltip(sync) == L"Show sync details" && !sync.movable(),
                "the dot and label share the sync details target");
        const auto hasPill = [&](const Layout& frame, bool down) {
            return std::ranges::any_of(frame.items, [&](const Item& item) {
                return item.mark == Mark::Box && item.rect == idle.regions.front().rect &&
                       item.opacity == colors::controlAlpha(down);
            });
        };
        require(!hasPill(idle, false), "no resting tint");
        view.setPointer(sync);
        require(hasPill(makeLayout(config, view), false), "hover tint");
        view.setPointer(sync, sync);
        require(hasPill(makeLayout(config, view), true), "pressed tint");
        view.setPointer({});
        view.focus = sync;
        require(hasPill(makeLayout(config, view), false), "keyboard tint");
        view.focus = {};
        for (size_t i = 0; i < config.rows.size(); ++i) {
            const auto item = std::ranges::find(idle.items, utf8ToWide(config.rows[i].quota.error), &Item::text);
            require(item != idle.items.end() && item->rect.x == 55 && item->clipped &&
                        idle.hit(56, item->rect.y + item->rect.h / 2).index == static_cast<int>(i),
                    "cached and uncached captions are inside their own account");
        }
    }
    // Production diagnostics fit in full. Only extended, synthetic copy needs end trimming.
    TextMeasurer measure;
    for (const auto* reason : {"Sign in to load quota",
                               "Invalid profile",
                               "Login expired — re-login",
                               "Token refresh timed out",
                               "Token refresh failed (HTTP 503)",
                               "Network error — check connection",
                               "Rate limited — try again later",
                               "Service error (HTTP 503)",
                               "Request failed (HTTP 404)",
                               "Request timed out",
                               "Unexpected response format",
                               "codex CLI not found",
                               "codex CLI timed out",
                               "Check codex CLI login",
                               "codex CLI failed",
                               "codex CLI returned invalid data",
                               "agy CLI not found",
                               "agy CLI timed out",
                               "agy CLI failed",
                               "agy CLI returned invalid data",
                               "Open Claude Desktop to refresh",
                               "Claude data unreadable",
                               "Check Claude Desktop login",
                               "Claude quota unavailable",
                               "Open Antigravity Desktop to refresh",
                               "Antigravity server unreachable",
                               "Antigravity request timed out",
                               "Antigravity error (HTTP 503)",
                               "Antigravity RPC failed",
                               "Check agy login",
                               "No quota windows returned",
                               "Refresh cancelled"}) {
        cached.error = reason;
        const auto frame = makeLayout(config, view);
        const auto item = std::ranges::find(frame.items, utf8ToWide(reason), &Item::text);
        require(item != frame.items.end(), "missing provider caption");
        const auto extent = measure(*item, item->wrap ? item->rect.w : unboundedTextWidth);
        if (extent.width > item->rect.w || extent.height > item->rect.h)
            throw std::runtime_error(std::string("provider caption overflow: ") + reason);
    }
}

void quotaOrderSweep() {
    constexpr std::pair<std::string_view, unsigned> ranks[]{
        {"5h", 0},     {"Gemini 5h", 0}, {"Week", 1},          {"Gemini 7d", 1}, {"Day", 2},
        {"Gemini", 2}, {"Claude 5h", 3}, {"Claude/GPT 5h", 3}, {"Claude Wk", 4}, {"Claude/GPT Weekly", 4},
        {"Claude", 5}, {"Other 5h", 6},  {"Other Weekly", 7},  {"Other Day", 8}};
    std::mt19937 random(0x160);
    for (size_t count = 0; count < 128; ++count) {
        AccountQuota quota;
        std::vector<std::pair<unsigned, int64_t>> reference;
        for (size_t i = 0; i < count; ++i) {
            const auto [name, rank] = ranks[random() % std::size(ranks)];
            quota.windows.emplace_back(name, 0, static_cast<int64_t>(i));
            reference.emplace_back(rank, static_cast<int64_t>(i));
        }
        std::ranges::stable_sort(reference, {}, &std::pair<unsigned, int64_t>::first);
        orderQuotaWindows(quota);
        require(quotaWindowsInOrder(quota) &&
                    std::ranges::equal(quota.windows, reference, {}, &QuotaWindow::resetEpoch,
                                       &std::pair<unsigned, int64_t>::second),
                "provider order matches an independent stable sort for aliases and all nine display ranks");
    }
}

void layoutSweep() {
    std::mt19937 random(0x160);
    constexpr double used[]{-1, 0, 0.5, 79.499, 79.5, 80, 99.9, 100, 101, INFINITY, NAN};
    constexpr std::string_view names[]{"5h", "Week", "Gemini 5h", "Gemini Week", "Claude 5h", "Claude/GPT Week"};
    constexpr int counts[]{-1, 0, 1, 2, 5, INT_MAX};
    constexpr float scales[]{1, 1.25f, 1.5f, 1.75f, 2, 3, 4};
    const auto measure = [](const Item& item, float) -> TextExtent {
        return {static_cast<float>(item.text.size()) * 6.25f, item.size};
    };
    for (int i = 0; i < 1024; ++i) {
        AppConfig config;
        config.style = DisplayStyle::Compact;
        auto& row = config.rows.emplace_back();
        row.account.provider = static_cast<ProviderKind>(random() % 3);
        auto& quota = row.quota;
        View view;
        view.now = i % 5 ? 1893456000 : 0;
        view.light = i % 2 != 0;
        quota.fetchedEpoch = view.now;
        quota.savedResets = counts[random() % std::size(counts)];
        const int64_t dates[]{-1,
                              0,
                              view.now - 1,
                              view.now,
                              view.now + 1,
                              view.now + 86399,
                              view.now + 86400,
                              view.now + 86401,
                              INT64_MAX};
        for (auto n = random() % 12; n; --n)
            quota.resetExpiries.push_back(dates[random() % std::size(dates)]);
        auto sorted = quota.resetExpiries;
        std::erase_if(sorted, [](int64_t date) { return date <= 0; });
        std::ranges::sort(sorted);
        const auto future = std::ranges::upper_bound(sorted, view.now);
        const int expired = static_cast<int>(future - sorted.begin());
        const int count =
            row.account.provider == ProviderKind::Codex ? std::max(0, quota.savedResets - expired) : 0;
        const int64_t earliest = count && future != sorted.end() ? *future : 0;
        const auto active = activeSavedResets(row, view.now);
        require(active.count == count &&
                    active.earliestExpiry == (earliest ? std::optional{earliest} : std::nullopt) &&
                    active.expiringSoon == (view.now && earliest && earliest < view.now + 86400),
                "reset projection disagrees with sorted expiries");

        // Observe the private limiting-window choice through the unrounded strip arc.
        std::optional<double> minimum;
        for (auto n = random() % 10; n; --n) {
            const auto name = names[random() % std::size(names)];
            const double percent = used[random() % std::size(used)];
            quota.windows.emplace_back(name, percent, 0);
            if (row.account.provider == ProviderKind::Antigravity && !name.starts_with("Gemini ")) continue;
            const auto left = std::isfinite(percent) ? 100 - std::clamp(percent, 0., 100.) : 0.;
            minimum = std::min(minimum.value_or(100), left);
        }
        const auto strip = makeLayout(config, view);
        checkBounds(strip);
        const auto arc = std::ranges::find(strip.items, Mark::Arc, &Item::mark);
        require(minimum ? arc != strip.items.end() && arc->fraction == static_cast<float>(*minimum / 100)
                        : arc == strip.items.end(),
                "wrong limiting pool or fraction");

        MenuItems rows;
        for (auto n = random() % 12; n; --n) {
            if (random() % 5 == 0) {
                rows.push_back({Action::Surface, {}});
                continue;
            }
            const bool header = random() % 3 == 0;
            rows.push_back({header ? Action::Surface : Action::UseReset, std::wstring(1 + random() % 320, L'L'),
                            header ? Mark::Box : Mark::Reset, false, std::wstring(random() % 321, L'D')});
        }
        const auto selected = static_cast<int>(random() % (rows.size() + 2)) - 1;
        const auto menu =
            buildPopupMenuLayout(rows, view.light, scales[random() % std::size(scales)], selected, measure);
        checkBounds(menu);
        require(menu.regions.size() == rows.size() && menu.width >= 148 && menu.width <= 440,
                "menu lost a row or exceeded width budget");
        for (size_t j = 1; j < menu.items.size(); ++j) {
            const auto& item = menu.items[j];
            if (item.mark != Mark::Text) continue;
            require(item.rect.w > 0, "empty text column");
            if (item.align == Align::Right) {
                const auto& label = menu.items[j - 1];
                require(label.mark == Mark::Text && label.rect.y == item.rect.y &&
                            label.rect.x + label.rect.w + 14 <= item.rect.x &&
                            item.rect.x + item.rect.w == menu.width - 14,
                        "menu columns overlap or escape the row");
            }
        }
    }
}

void contextMenuTests() {
    quotaOrderSweep();
    layoutSweep();
    AccountRow row{{ProviderKind::Codex, {}}, {}};
    row.quota.windows = {{"Week", 25, 0}};
    row.quota.savedResets = 2;
    row.quota.email = "long-confirmation-header@example.test";
    for (const auto style : {DisplayStyle::Normal, DisplayStyle::Compact, DisplayStyle::Taskbar}) {
        const bool compact = style == DisplayStyle::Compact;
        const bool taskbar = style == DisplayStyle::Taskbar;
        const auto tray = buildTrayContextMenu(true, style);
        MenuItems expected{{Action::Refresh, L"Refresh", Mark::Refresh}};
        if (taskbar) {
            expected.push_back({Action::ModeNormal, L"Float", Mark::Expand});
            expected.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
        } else if (compact) {
            expected.push_back({Action::ModeNormal, L"Expand", Mark::Expand});
            expected.push_back({Action::ModeTaskbar, systemBarLabel(), Mark::Taskbar});
        } else {
            expected.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
            expected.push_back({Action::ModeTaskbar, systemBarLabel(), Mark::Taskbar});
        }
        expected.push_back({Action::Settings, L"Settings", Mark::Gear});
        expected.push_back({Action::Surface, {}});
        expected.push_back({Action::Hide, L"Hide", Mark::Hide});
        expected.push_back({Action::Quit, L"Quit", Mark::Close, true});
        const size_t visibilityIndex = 5;
        const size_t dividerIndex = 4;

        require(tray == expected, "visible tray offers the other display styles and Hide in base order");
        auto hidden = buildTrayContextMenu(false, style);
        require(hidden.at(visibilityIndex).action == Action::Show && hidden[visibilityIndex].label == L"Show" &&
                    hidden[visibilityIndex].icon == Mark::Show,
                "hidden tray offers Show with an open eye");
        hidden[visibilityIndex] = tray[visibilityIndex];
        require(tray == hidden, "visibility changes only the Show/Hide entry");
        for (auto provider : {ProviderKind::Codex, ProviderKind::Claude, ProviderKind::Antigravity}) {
            auto account = row;
            account.account.provider = provider;
            const auto widget = buildWidgetContextMenu(style, &account);
            const bool reset = provider == ProviderKind::Codex;
            require(widget.size() == tray.size() + (reset ? 2 : 0) &&
                        std::equal(tray.begin(), tray.end(), widget.begin() + (reset ? 2 : 0)),
                    "all account menus keep the tray labels, actions, icons and order");
            if (reset)
                require(widget[0].label == L"Use Reset (2)" && widget[0].icon == Mark::Reset &&
                            widget[0].action == Action::UseReset && widget[1] == expected[dividerIndex],
                        "an available Codex reset precedes a divider and the base menu");
        }
    }

    // Fixed advances make the header margin and its measured width observable on either backend.
    const auto measure = [](const Item& item, float) -> TextExtent {
        return {static_cast<float>(item.text.size()) * 6.5f, item.size};
    };
    for (size_t labelSize : {1u, 20u, 64u, 320u}) {
        for (size_t detailSize : {1u, 12u, 64u, 320u}) {
            const MenuItems items{{Action::UseReset, std::wstring(labelSize, L'L'), Mark::Reset, false,
                                   std::wstring(detailSize, L'D')}};
            const auto menu = buildPopupMenuLayout(items, false, 1, -1, measure);
            const auto& label = menu.items.at(2).rect;
            const auto& detail = menu.items.at(3).rect;
            require(menu.width <= 440 && label.w > 0 && detail.w > 0 && label.x + label.w + 14 <= detail.x &&
                        detail.x + detail.w == menu.width - 14 &&
                        menu.hit(detail.x, 20).action == Action::UseReset,
                    "capped menu keeps both text columns inside the action with a clear gap");
        }
    }
    const auto model = buildResetConfirmation(row, 0);
    require(model.size() == 5 && model[0].icon == Mark::Box && model[1].icon == Mark::Box &&
                model[2].label.empty() && model[2].icon == Mark::Box && model[3].action == Action::ConfirmReset &&
                model[3].icon == Mark::Check && model[3].label == L"Confirm Reset" &&
                model[4].action == Action::CancelReset && model[4].icon == Mark::Close &&
                model[4].label == L"Cancel",
            "confirmation uses two plain headers, a divider, a check and a close icon");
    for (bool light : {false, true}) {
        const auto layout = buildPopupMenuLayout(model, light, 1, -1, measure);
        const auto& title = layout.items.at(1);
        const auto& summary = layout.items.at(2);
        const auto& divider = layout.items.at(3);
        require(layout.items.size() == 8 && layout.height == 117 && title.mark == Mark::Text &&
                    summary.mark == Mark::Text && title.bold && !summary.bold && title.ink == Ink::Primary &&
                    summary.ink == Ink::SecondaryText && title.size == 12 && summary.size == 12 &&
                    title.rect.x == 13 && summary.rect.x == 13 && title.rect.h == 21 && summary.rect.h == 21 &&
                    title.rect.w == layout.width - 26 && layout.width == std::ceil(measure(title, 0).width) + 26 &&
                    divider.ink == Ink::Divider && layout.hit(20, 19).action == Action::Surface &&
                    layout.hit(20, 37).action == Action::Surface,
                "confirmation headers use the full width and absorb clicks over the original reset row");
        const auto glass = paletteColor(layout.glassInk, light);
        const ColorF expectedGlass(light ? 0xfbfcfe : 0x181a20, light ? .97f : .96f);
        require(layout.glass && glass.r == expectedGlass.r && glass.g == expectedGlass.g &&
                    glass.b == expectedGlass.b && glass.a == expectedGlass.a,
                "menus use a near-opaque themed glass background");
        const auto& check = layout.items.at(4);
        const auto& confirm = layout.items.at(5);
        const auto& close = layout.items.at(6);
        const auto& cancel = layout.items.at(7);
        require(check.mark == Mark::Check && check.ink == Ink::Accent && confirm.ink == Ink::Accent &&
                    check.rgb == confirm.rgb &&
                    check.rgb == (light ? std::optional<uint32_t>{0x1d4ed8} : std::nullopt) &&
                    close.mark == Mark::Close && close.ink == Ink::Secondary && cancel.ink == Ink::Primary &&
                    !close.rgb && !cancel.rgb && layout.hit(20, 70).action == Action::ConfirmReset,
                "confirmation actions have a blue check and a neutral cancel glyph below the divider");
        for (bool busy : {false, true}) {
            const auto reset = buildPopupMenuLayout(buildWidgetContextMenu(DisplayStyle::Normal, &row, busy),
                                                    light, 1, -1, measure);
            const auto& glyph = reset.items.at(1);
            const auto& label = reset.items.at(2);
            require(glyph.mark == Mark::Reset && glyph.ink == (busy ? Ink::Secondary : Ink::Accent) &&
                        label.ink == (busy ? Ink::SecondaryText : Ink::Accent) && glyph.rgb == label.rgb &&
                        glyph.rgb == (busy ? std::nullopt : check.rgb) && label.size == 13.5f &&
                        label.rect.h == 28,
                    "reset icon and text show availability in both themes");
        }
    }
}

void savedResetBoundaryTests() {
    AccountRow row;
    auto& quota = row.quota;
    constexpr int64_t now = 100000;
    quota.savedResets = 3;
    quota.resetExpiries = {now + 86400, now, 0, now + 86399, -1, now};
    for (int i = 0; i < 6; ++i) {
        const auto active = activeSavedResets(row, now);
        require(active.count == 1 && active.earliestExpiry == now + 86399 && active.expiringSoon,
                "each duplicate expires independently, regardless of order");
        std::rotate(quota.resetExpiries.begin(), quota.resetExpiries.begin() + 1, quota.resetExpiries.end());
    }
    for (int64_t unknown : {-1, 0}) {
        const auto active = activeSavedResets(row, unknown);
        require(active.count == 3 && active.earliestExpiry == now && !active.expiringSoon,
                "unknown clock ignores invalid timestamps and suppresses urgency");
    }
    quota.savedResets = 1;
    const auto exhausted = activeSavedResets(row, now);
    require(!exhausted.count && !exhausted.earliestExpiry && !exhausted.expiringSoon,
            "surplus expired credits clear both count and date");
    quota.resetExpiries = {parseIsoTimestamp("9999-12-31T23:59:59Z")};
    const auto detail = activeSavedResets(row, now).expiryText(now);
    require(detail.starts_with(L"exp. ") && detail.size() > 5,
            "the last provider timestamp retains a date outside the Windows local calendar");
}

void savedResetBadgeTests() {
    AppConfig config;
    View view;
    view.now = 1000;
    for (auto provider : {ProviderKind::Codex, ProviderKind::Claude, ProviderKind::Antigravity}) {
        auto& row = config.rows.emplace_back();
        row.account.provider = provider;
        row.quota.windows = {{provider == ProviderKind::Antigravity ? "Gemini Week" : "Week", 0, 86400}};
    }
    for (bool compact : {false, true}) {
        config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        for (bool light : {false, true}) {
            view.light = light;
            for (auto& row : config.rows)
                row.quota.savedResets = -1;
            const auto unknown = makeLayout(config, view);
            for (auto& row : config.rows)
                row.quota.savedResets = 0;
            const auto empty = makeLayout(config, view);
            require(empty == unknown && std::ranges::none_of(empty.items,
                                                             [](const Item& item) {
                                                                 return item.ink == Ink::Glass ||
                                                                        item.ink == Ink::Accent ||
                                                                        item.text == L"0";
                                                             }),
                    "zero and unknown reset counts leave the rings bare");
            for (int count : {2, 12}) {
                for (auto& row : config.rows)
                    row.quota.savedResets = count;
                const auto layout = makeLayout(config, view);
                require(layout.width == empty.width && layout.height == empty.height + (compact ? 0 : 20) &&
                            (compact ? layout.viewport == empty.viewport : layout.width == normalCardWidth) &&
                            layout.items.size() == empty.items.size() + (compact ? 3 : 5),
                        "only the Codex popover gains a 20 DIP reset row when dates are unknown");
                for (size_t i = 0; i < layout.items.size(); ++i) {
                    const auto& fill = layout.items[i];
                    if (fill.ink != Ink::Accent) continue;
                    const auto& icon = layout.items.at(i - 2);
                    const auto& halo = layout.items.at(i - 1);
                    const auto& label = layout.items.at(i + 1);
                    const float h = compact ? 9.0f : 13.0f;
                    const float w = count > 9 ? h + (compact ? 3 : 5) : h;
                    const float right = icon.rect.x + (compact ? 17.5f : 24.0f);
                    const float bottom = icon.rect.y + (compact ? 18.0f : 25.0f);
                    require(fill.mark == Mark::Box && fill.radius == h / 2 &&
                                fill.rect == Rect{right - w, bottom - h, w, h} &&
                                fill.rgb == (light ? std::optional<uint32_t>{0x2563eb} : std::nullopt) &&
                                halo.mark == Mark::Box && halo.ink == Ink::Glass && halo.radius == h / 2 + 1 &&
                                halo.rect == Rect{right - w - 1, bottom - h - 1, w + 2, h + 2},
                            "badge pill and glass halo fit the bottom-right corner of each ring");
                    require(label.mark == Mark::Text && label.text == (count > 9 ? L"9+" : L"2") &&
                                label.size == (compact ? 8.5f : 9) && label.bold && label.mono &&
                                label.align == Align::Center && label.ink == (light ? Ink::White : Ink::DarkInk) &&
                                label.rect == fill.rect,
                            "saved reset count is centered in contrasting tabular text and caps at 9+");
                    const auto& next = layout.items.at(i + 2);
                    const auto& clip = layout.viewport;
                    require(halo.rect.x >= clip.x && halo.rect.y >= clip.y && right + 1.5f <= clip.x + clip.w &&
                                bottom + 1.5f <= clip.y + clip.h && right + 1.5f <= next.rect.x &&
                                bottom + 1.5f < icon.rect.y + (compact ? 26.5f : 32.0f),
                            "badges clear the text column, viewport edges and the normal row divider");
                }
                require(std::ranges::count_if(layout.items,
                                              [](const Item& item) {
                                                  return item.mark == Mark::Box && item.ink == Ink::Accent;
                                              }) == 1,
                        "Only Codex has a badge in both modes");
            }
        }
    }
    view.maxWidth = 95;
    view.scroll = 52;
    const auto partial = makeLayout(config, view);
    require(std::ranges::none_of(partial.items, [](const Item& item) { return item.ink == Ink::Accent; }),
            "offscreen badges are hidden");
    view.scroll = 9999;
    const auto end = makeLayout(config, view);
    require(std::ranges::count_if(end.items, [](const Item& item) { return item.ink == Ink::Accent; }) == 0 &&
                end.hit(25, 21).index == 2,
            "the last compact account has no Codex badge at the scroll limit");
}

void pinnedHeaderTests() {
    for (bool flyout : {false, true}) {
        View view;
        view.barFlyout = flyout;
        view.maxHeight = 150;
        AppConfig config;
        config.rows.resize(6);
        const auto idle = makeLayout(config, view);
        view.scroll = idle.maxScroll;
        view.setPointer({Action::Refresh, -1, {}}, {Action::Refresh, -1, {}});
        const auto end = makeLayout(config, view);
        require(end.width == normalCardWidth && end.viewport.y == 29 && end.maxScroll > 0 &&
                    end.hit(22, 16).action == Action::Freshness &&
                    end.hit(normalCardWidth - 58, 15).action == Action::Refresh &&
                    end.hit(normalCardWidth - 33, 15).action ==
                        (flyout ? Action::ModeNormal : Action::ModeCompact) &&
                    end.hit(normalCardWidth - 20, 15).action == Action::Settings,
                "header controls remain pinned through overflow");
        require(std::ranges::equal(idle.regions.begin(), idle.regions.begin() + 4, end.regions.begin(),
                                   end.regions.begin() + 4) &&
                    std::ranges::any_of(end.items, [](const Item& i) { return i.rect.w == 3 && !i.clipped; }),
                "scroll thumb accompanies a fixed header");
    }
}

void retryColorTests() {
    AppConfig config;
    View view;
    view.manualUpdateFeedback = true;
    view.appUpdateStatus = L"App check failed";
    for (bool light : {false, true}) {
        view.light = light;
        const auto layout = makeSettingsLayout(config, view);
        const auto label = std::ranges::find_if(layout.items, [](const Item& i) { return i.text == L"Retry"; });
        const auto glyph =
            std::ranges::find_if(layout.items, [](const Item& i) { return i.mark == Mark::Refresh; });
        require(label != layout.items.end() && glyph != layout.items.end() &&
                    label->rgb == (light ? 0x92400eu : 0xfbbf24u) && glyph->rgb == label->rgb,
                "the Retry glyph and its label use the same amber foreground in both themes");
    }
}
} // namespace

void layoutTests() {
    syncDiagnostics();
    for (uint32_t channel = 0; channel <= 255; ++channel) {
        const uint32_t green = 255 - channel;
        const uint32_t blue = (channel + 127) % 256;
        const auto expected = [](uint32_t value) { return (7 * value + 7) / 8; };
        const auto rgb = (channel << 16) | (green << 8) | blue;
        const auto scaled = (expected(channel) << 16) | (expected(green) << 8) | expected(blue);
        require(colors::scaleRgbSevenEighths(rgb) == scaled,
                "Light ink rounds each sRGB channel up independently");
    }

    AppConfig config;
    AccountQuota quota;
    quota.email = "studio@example.com";
    quota.tier = "Pro";
    quota.windows = {{"5h", 78, 36000}, {"Week", 12, 86400}};
    quota.savedResets = 2;
    quota.resetExpiries = {86700};
    quota.fetchedEpoch = 35000;
    config.rows.push_back({{ProviderKind::Codex, {}}, quota});
    AccountQuota antigravity;
    antigravity.windows = {{"Gemini 5h", 10, 37000}, {"Claude/GPT Week", 88, 86400}};
    antigravity.fetchedEpoch = 35000;
    config.rows.push_back({{ProviderKind::Antigravity, {}}, antigravity});
    View view;
    view.now = 35000;
    view.face = Face::Settings;
    auto layout = makeLayout(config, view);
    require(layout.width == 286, "Settings retains its 286 DIP width");
    require(layout.cards.size() == 2 && layout.cards[0].y == 50, "account list starts below the header");
    const float first = layout.cards[0].y + 16, second = layout.cards[1].y + 16;
    require(layout.hit(250, first).action == Action::Remove &&
                layout.hit(27, first).action == Action::ReorderAccount,
            "remove precedes row hit");
    require(layout.hit(27, first).index == 0 && layout.hit(27, second).index == 1 &&
                second - first == ReorderState::pitch,
            "Settings exposes consecutive resting slots in config order");
    require(layout.hit(253, 300).action != Action::Remove && hasAction(layout, Action::AlwaysOnTop) &&
                hasAction(layout, Action::ToggleStartup) && hasAction(layout, Action::ThemeAuto) &&
                hasAction(layout, Action::ThemeDark) && hasAction(layout, Action::ThemeLight),
            "Settings prefers distinct control hit regions");
    require(std::ranges::none_of(
                layout.items,
                [](const Item& i) { return i.text == L"Skin" || i.text == L"Card" || i.text == L"Radial"; }) &&
                !hasAction(layout, Action::ModeCompact),
            "Settings shows only current preferences");
    require(!layout.togglesOnDoubleClick(40, 21, view.face), "Settings ignores gadget double-click");
    require(!hasAction(layout, Action::AddAntigravity) && hasAction(layout, Action::AddClaude),
            "singleton add availability");
    require(providerForAddAction(Action::AddCodex) == ProviderKind::Codex &&
                providerForAddAction(Action::AddClaude) == ProviderKind::Claude &&
                providerForAddAction(Action::AddAntigravity) == ProviderKind::Antigravity &&
                !providerForAddAction(Action::Disabled) && !providerForAddAction(Action::Cancel),
            "Both hosts dispatch only active add buttons to their own provider");
    config.rows.push_back({{ProviderKind::Claude, {}}, {}});
    const auto withClaude = makeLayout(config, view);
    for (std::wstring_view label : {L"✓ Claude", L"✓ Antigravity", L"+ Codex"}) {
        const bool enabled = label == L"+ Codex";
        const auto item = std::ranges::find(withClaude.items, label, &Item::text);
        require(item != withClaude.items.end() && item->bold == enabled &&
                    item->ink == (enabled ? Ink::Primary : Ink::SecondaryText) &&
                    std::ranges::any_of(withClaude.items,
                                        [&](const Item& bg) {
                                            return bg.mark == Mark::Box && bg.rect == item->rect &&
                                                   bg.ink == Ink::Tonal && bg.opacity == (enabled ? 1.f : .45f);
                                        }) &&
                    withClaude.hit(item->rect.x + 5, item->rect.y + 10).action ==
                        (enabled ? Action::AddCodex : Action::Disabled),
                "only the enabled add pill has strong ink and an action");
    }
    const auto idleAdd = std::ranges::find(withClaude.items, L"+ Codex", &Item::text);
    const auto idleTheme = std::ranges::find(withClaude.items, L"Theme", &Item::text);
    require(!hasAction(withClaude, Action::UndoRemove) && !hasAction(withClaude, Action::Status) &&
                idleTheme != withClaude.items.end() && idleTheme->rect.y == idleAdd->rect.y + idleAdd->rect.h + 6,
            "idle Settings goes directly from Add to preferences");
    view.undoCount = 1;
    view.status = L"Removed example.";
    const auto undoLayout = makeLayout(config, view);
    const auto undo = std::ranges::find(undoLayout.items, L"Undo", &Item::text);
    const auto status = std::ranges::find(undoLayout.items, view.status, &Item::text);
    require(undo != undoLayout.items.end() && status != undoLayout.items.end() &&
                undo->rect == Rect{210, status->rect.y + 2, 58, 24} && status->rect.w == 184 &&
                status->rect.h == 28 && undoLayout.hit(239, undo->rect.y + 12).action == Action::UndoRemove,
            "Undo has its own hit target beside the removal message");
    const auto add = std::ranges::find(undoLayout.items, L"+ Codex", &Item::text);
    const auto theme = std::ranges::find(undoLayout.items, L"Theme", &Item::text);
    require(add != undoLayout.items.end() && theme != undoLayout.items.end() &&
                status->rect.y == add->rect.y + add->rect.h + 6 &&
                theme->rect.y == status->rect.y + status->rect.h + 6 &&
                undoLayout.height == withClaude.height + 34,
            "an active status adds only its row and one six DIP gap");
    view.undoCount = 0;
    view.status = L"Sign-in failed.";
    require(makeLayout(config, view).height == undoLayout.height, "error uses the same compact status row");
    view.status.clear();
    view.signingIn = true;
    require(makeLayout(config, view).height == undoLayout.height, "sign-in uses the same compact status row");
    view.signingIn = false;
    config.rows.pop_back();
    {
        auto removed = config.rows.back();
        config.rows.pop_back();
        view.undoCount = 1;
        view.focus = {Action::UndoRemove, -1, {}};
        const auto after = makeLayout(config, view);
        View idleView;
        idleView.face = Face::Settings;
        const auto idle = makeLayout(config, idleView);
        const auto& last = after.cards.back();
        for (const auto& region : idle.regions) {
            if (region.hit.action == Action::Quit || region.hit.action == Action::UpdateApp ||
                region.hit.action == Action::ThemeAuto || region.hit.action == Action::AddCodex) {
                auto expected = region;
                if (region.hit.action != Action::AddCodex) expected.rect.y += 34;
                require(std::ranges::find(after.regions, expected) != after.regions.end(),
                        "Undo shifts only controls below Add");
            }
            if (region.hit.action == Action::AddCodex)
                require(region.rect.y == last.y + last.h + 6, "Add follows the last remaining account");
        }
        require(after.height == layout.height - ReorderState::pitch + 34 && after.height == idle.height + 34 &&
                    std::ranges::any_of(after.items,
                                        [](const Item& i) {
                                            return i.mark == Mark::Outline && i.ink == Ink::Accent &&
                                                   i.size >= 1.5f && i.size <= 2 && i.clipped;
                                        }),
                "keyboard focus is visible in the resized Settings viewport");
        view.focus = {};
        view.undoCount = 0;
        config.rows.push_back(std::move(removed));
    }
    const Hit back = layout.hit(28, 24);
    require(back.action == Action::Done && back.tip == L"Back" && !hasAction(layout, Action::Hide),
            "Back header and quiet footer");
    const auto hasItem = [&](auto predicate) { return std::ranges::any_of(layout.items, predicate); };
    require(hasItem([](const Item& i) {
                return i.radius == 10 && i.ink == Ink::Tonal && i.rect.x == 14 && i.rect.w == 258 &&
                       i.rect.h == 108;
            }),
            "three compact preference rows");
    require(!hasAction(layout, Action::ModeNormal) && !hasAction(layout, Action::ModeCompact) &&
                !hasAction(layout, Action::ModeTaskbar),
            "Settings omits display style toggles in favor of panel buttons and context menus");
    const auto slider = std::ranges::find_if(
        layout.regions, [](const Region& region) { return region.hit.action == Action::SetOpacity; });
    require(slider != layout.regions.end(), "Settings exposes the opacity slider");
    const float sliderY = slider->rect.y + 17;
    require(slider->rect == Rect{94, sliderY - 17, 140, 34} &&
                layout.hit(150, sliderY - 34).action == Action::ThemeAuto &&
                layout.hit(94, sliderY).action == Action::SetOpacity &&
                layout.hit(233, sliderY).action == Action::SetOpacity &&
                layout.hit(234, sliderY).action == Action::Surface,
            "the slider has thumb-sized hit margins immediately below Theme");
    require(hasItem([](const Item& i) { return i.text == L"88%" && i.mono && i.align == Align::Right; }),
            "Settings shows the current opacity as a tabular percentage");
    const auto savedAlwaysOnTop = config.alwaysOnTop;
    for (bool enabled : {false, true}) {
        config.alwaysOnTop = enabled;
        layout = makeLayout(config, view);
        require(hasItem([&](const Item& i) {
                    return i.text == (enabled ? L"✓ Always on top" : L"Always on top") &&
                           layout.hit(i.rect.x + 1, i.rect.y + i.rect.h / 2).action == Action::AlwaysOnTop;
                }),
                "full Always on top label toggles the setting in either state");
    }
    config.alwaysOnTop = savedAlwaysOnTop;
    const Hit remove = layout.hit(250, first);
    view.setPointer(remove);
    layout = makeLayout(config, view);
    require(hasItem([](const Item& i) { return i.rgb == 0xef4444u && i.opacity == .14f; }), "remove hover");
    view.setPointer(remove, remove);
    require(view.hover.tip.empty() && view.press.tip.empty() &&
                !view.setPointer({Action::Remove, remove.index, L"new tip"}, remove),
            "Pointer identity neither retains borrowed tips nor repaints on tip-only changes");
    layout = makeLayout(config, view);
    require(hasItem([](const Item& i) { return i.rgb == 0xef4444u && i.opacity == .24f; }), "remove press");
    view.setPointer(layout.hit(250, second), remove);
    require(view.press.action == Action::Surface && view.hover.index == 1,
            "same action on another row is not pressed");
    view.setPointer({});
    view.reorder.begin(config.rows.size(), 0);
    view.reorder.move(53, 17, 1000);
    layout = makeLayout(config, view);
    const auto lifted = std::ranges::find_if(layout.items, [](const Item& i) { return i.mark == Mark::Shadow; });
    const auto sibling =
        std::ranges::find_if(layout.items, [](const Item& i) { return i.mark == Mark::Antigravity; });
    require(lifted != layout.items.end() && sibling < lifted && lifted->rect.y == layout.cards[0].y + 36 &&
                layout.hit(27, layout.cards[1].y + 8).index == 0,
            "lifted row follows pointer and paints and hits above its sibling");
    view.reorder.finish(false, 1000);
    view.reorder.advance(1140);
    view.signingIn = true;
    view.maxHeight = 190;
    view.scroll = 9999;
    layout = makeLayout(config, view);
    require(layout.height == 190 && layout.scroll == layout.maxScroll && layout.maxScroll > 0, "scroll bound");
    require(hasAction(layout, Action::Cancel) && !hasAction(layout, Action::AddCodex),
            "sign-in cancellation target");
    require(layout.hit(28, 23).action == Action::Done &&
                layout.hit(246, layout.height - 24).action == Action::Quit,
            "scrolled viewport keeps header and footer accessible");
    view.face = Face::Gadget;
    view.now += 901;
    config.rows[0].quota.email = "あおい・ソフトウェア開発チーム・国際アカウント@example.com";
    view.scroll = 0;
    view.maxHeight = 960;
    layout = makeLayout(config, view);
    const auto account = layout.hit(25, 46);
    require(account.index == 0 && account.action == Action::Detail, "hover targets the first account");
    require(std::ranges::count(layout.items, utf8ToWide(config.rows[0].quota.email), &Item::text) == 1 &&
                std::ranges::count(layout.items, L"Pro", &Item::text) == 1,
            "account row retains full Unicode identity and tier");
    savedResetBoundaryTests();
    savedResetBadgeTests();
    contextMenuTests();
    pinnedHeaderTests();
    retryColorTests();
}

} // namespace qg::test
