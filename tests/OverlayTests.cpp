#include "Test.h"
#include "ui/OverlayLayout.h"
#ifdef _WIN32
#include "ui/Overlays.h"
#else
#include "mac/RendererMac.h"
#endif
#include <algorithm>
#include <ctime>
#include <iterator>

namespace qg::test {
namespace {

void tooltipPlacement() {
    constexpr ScreenEdges<int> work{-1000, -50, 0, 750};
    constexpr auto side = TooltipPlacement::SideWing;
    constexpr auto bar = TooltipPlacement::HorizontalBar;
    const auto check = [&](ScreenEdges<int> owner, TooltipPlacement mode, ScreenPoint<int> expected,
                           int width = 220, int height = 80) {
        for (const auto anchor : {ScreenPoint<int>{-950, 0}, ScreenPoint<int>{-50, 700}}) {
            const auto origin = placeTooltipOrigin(owner, work, anchor, width, height, 8, mode);
            require(origin.x == expected.x && origin.y == expected.y &&
                        origin.x >= work.left && origin.x + width <= work.right &&
                        origin.y >= work.top && origin.y + height <= work.bottom,
                    "fixed tooltip origin ignores the anchor and stays inside the work area");
        }
    };
    check({-210, 90, -54, 280}, side, {-438, 90});
    check({-944, 90, -788, 280}, side, {-780, 90});
    check({-760, 690, -230, 730}, side, {-998, 670}, 230);
    check({-900, 90, -110, 280}, side, {-900, 288});
    check({-890, 660, -90, 730}, side, {-310, 572});
    check({-900, 90, -720, 130}, bar, {-920, 138});
    check({-238, 90, -58, 130}, bar, {-258, 138});
    check({-238, 700, -58, 740}, bar, {-258, 612});
    check({-1040, -55, -860, -15}, bar, {-1000, -7});
    check({-218, 0, 32, 740}, bar, {-220, -50});
    for (int x = work.left; x < work.right; ++x) {
        const auto pos = placeTooltipOrigin({x - 20, 90, x + 20, 130}, work, {}, 220, 80, 8, bar);
        require(pos.x == std::clamp(x - 110, -1000, -220), "bar stays centered as its slot crosses the screen");
    }
    const auto tooWide = placeTooltipOrigin({-800, 90, -760, 130}, work, {}, 1200, 80, 8, bar);
    require(tooWide.x == work.left, "bar wider than work area pins to the left edge");
    const auto origin = placeTooltipOrigin({860.5, 90.0, 1000.0, 180.0}, {0, 0, 1000, 800}, {980, 115.5},
                                           220.0, 80.0, 6.0, TooltipPlacement::Pointer);
    require(origin.x == 634.5 && origin.y == 115.5, "pointer tooltip fits left of its owner at fractional coordinates");
}

void detailSlots() {
    AppConfig config;
    config.taskbar = true;
    config.rows.resize(3);
    for (const bool narrow : {false, true}) {
        View view;
        view.maxWidth = narrow ? 210.f : 400.f;
        view.scroll = narrow ? 25.f : 0.f;
        const auto idle = makeTaskbarLayout(config, view);
        require(!detailRegionRect(idle, -1) && !detailRegionRect(idle, 3), "missing account slots have no anchor");
        const Rect full[]{{9, 0, 71, 40}, {80, 0, 71, 40}, {151, 0, 71, 40}};
        const Rect clipped[]{{6, 0, 49, 40}, {55, 0, 71, 40}, {126, 0, 37, 40}};
        view.hovered = true;
        for (int row = 0; row < 3; ++row) {
            const auto slot = detailRegionRect(idle, row);
            require(slot == (narrow ? clipped[row] : full[row]), "slot anchor uses visible horizontal bounds");
            view.setPointer({Action::Detail, row, {}});
            const auto hovered = makeTaskbarLayout(config, view);
            require(hovered.width - idle.width == compactControlsWidth - taskbarRestPadding &&
                        detailRegionRect(hovered, row) == slot,
                    "showing Taskbar controls widens the strip without moving any hover anchor");
        }
    }
    Layout layout;
    layout.viewport = {10, 12, 20, 16};
    layout.regions = {{{2, 3, 12, 20}, {Action::Detail, 0, {}}, false},
                      {{2, 3, 12, 20}, {Action::Detail, 1, {}}, true},
                      {{2, 3, 8, 20}, {Action::Detail, 2, {}}, true},
                      {{12, 0, 8, 8}, {Action::Refresh, 3, {}}, false}};
    require(detailRegionRect(layout, 0) == Rect{2, 3, 12, 20}, "unclipped regions retain their bounds");
    require(detailRegionRect(layout, 1) == Rect{10, 3, 4, 20}, "only horizontal edges are clipped");
    require(!detailRegionRect(layout, 2) && !detailRegionRect(layout, 3), "empty and non-detail regions have no anchor");
}

void hoveredAccountRows() {
    AppConfig config;
    config.rows = {{{ProviderKind::Codex, {}}, {}},
                   {{ProviderKind::Antigravity, {}}, {}},
                   {{ProviderKind::Claude, {}}, {}}};
    config.rows[1].quota.windows = {{"Gemini Week", 0, 1000}, {"Claude/GPT Week", 0, 1000}};
    const auto isHighlight = [](const Item& item) { return item.mark == Mark::Box && item.ink == Ink::Tonal; };
    for (bool compact : {false, true}) {
        config.compact = compact;
        View view;
        const auto idle = makeLayout(config, view);
        require(std::ranges::none_of(idle.items, isHighlight), "idle rows have no hover highlight");
        for (int row = 0; row < 3; ++row) {
            view.hoveredRow = row;
            const auto hovered = makeLayout(config, view);
            require(hovered.width == idle.width && hovered.height == idle.height &&
                        hovered.items.size() == idle.items.size() + (compact ? 1 : 0),
                    "only Compact adds an item on account hover, without resizing");
            if (!compact) {
                require(std::ranges::none_of(hovered.items, isHighlight), "Normal has no account hover highlight");
                continue;
            }
            const auto box = std::ranges::find_if(hovered.items, isHighlight);
            require(box != hovered.items.end() && box->clipped, "hovered row draws a clipped tonal box");
            const auto& r = box->rect;
            const auto& viewport = hovered.viewport;
            const auto gauge = std::next(box);
            require(gauge != hovered.items.end() && r.contains(gauge->rect.x, gauge->rect.y) &&
                        hovered.hit(gauge->rect.x, gauge->rect.y).index == row &&
                        r.x >= viewport.x && r.y >= viewport.y && r.x + r.w <= viewport.x + viewport.w &&
                        r.y + r.h <= viewport.y + viewport.h,
                    "hover highlight is drawn before the selected gauge and fits the viewport");
            require(r.h == 32 && box->radius == 14, "Compact highlight is a rounded account pill");
        }
    }
}

} // namespace

void accountTooltipTests() {
    tooltipPlacement();
    detailSlots();
    hoveredAccountRows();
#ifdef _WIN32
    Surface surface;
    const auto makeTooltip = [&](std::wstring_view text, float height) {
        return makeTooltipLayout(surface, text, false, 1000, height);
    };
#else
    const auto makeTooltip = [](std::wstring_view text, float height) {
        return makeMacTooltipLayout(text, false, 1000, height);
    };
#endif
    const auto measure = [](const Item&, float, void*) { return TextExtent{250.25f, 24.0f}; };
    const auto roomy = buildTooltipLayout(L"Quota tooltip", false, 1000, 200, measure, nullptr);
    const auto multi = buildTooltipLayout(L"Account\nDetail", false, 1000, 200, measure, nullptr);
    require(!roomy.items.at(0).bold && roomy.items[0].size == 11.5f && multi.items.at(0).bold && !multi.items.at(1).bold,
            "only multiline tooltips have a bold heading");
    const auto narrow = buildTooltipLayout(L"Quota tooltip", false, 250, 200, measure, nullptr);
    require(roomy.width == 273 && roomy.items.size() == 1 && !roomy.items.front().wrap &&
                narrow.width == 250 && narrow.items.size() == 1 && narrow.items.front().wrap,
            "Tooltip adds rounding headroom and still wraps at the work area width");
    const std::wstring cjk = L"日本語の長い表示名日本語の長い表示名日本語の長い表示名@example.test";
    const auto measured = makeTooltip(cjk, 200);
    require(measured.items.size() == 1 && measured.items.front().text == cjk && measured.items.front().wrap &&
                measured.items.front().rect.h > 18 && measured.width <= 320,
            "CJK tooltip uses measured glyph width");

    require(makeTooltip(L"Refresh", 200).width < 100,
            "single-word tooltip hugs its measured text");
    constexpr int64_t now = 1800000000;
    AccountRow codex{{ProviderKind::Codex, {}}, {}};
    codex.quota.email = "sample@example.test";
    codex.quota.tier = "Pro";
    codex.quota.savedResets = 1;
    codex.quota.fetchedEpoch = now - 901;
    codex.quota.windows = {{"5h", 14, now + 17280}, {"Week", 34, now + 597600}};
    const auto tip = formatAccountTooltip(codex, now);
    require(tip.starts_with(L"Codex · Pro\nsample@example.test") && tip.find(L"5h · 86%") != tip.npos &&
                tip.find(L"in 4h48m") != tip.npos && tip.find(L"Wk · 66%") != tip.npos &&
                tip.find(L"in 6d22h") != tip.npos && tip.find(L" (") != tip.npos &&
                tip.find(L"1 saved reset") != tip.npos && tip.ends_with(L"\nCached quota · 15m ago"),
            "Compact tooltip includes identity, remaining percentages and reset information");

    const auto freshness = [&](int64_t fetched, std::wstring_view expected) {
        auto row = codex;
        row.quota.fetchedEpoch = fetched;
        const auto detail = formatAccountTooltip(row, now);
        require(detail.substr(detail.rfind(L'\n') + 1) == expected, "freshness reflects the timestamp and stale threshold");
    };
    freshness(now - 59, L"Updated just now");
    freshness(now - 60, L"Updated 1m ago");
    freshness(now - 900, L"Updated 15m ago");
    freshness(now - 3599, L"Cached quota · 59m ago");
    freshness(now - 3600, L"Cached quota · 1h ago");
    freshness(now - 86400, L"Cached quota · 1d ago");
    freshness(0, L"Cached quota");
    freshness(now + 1, L"1 saved reset");

    const auto localDecember = [](int day) {
        std::tm date{};
        date.tm_year = 126;
        date.tm_mon = 11;
        date.tm_mday = day;
        date.tm_hour = 1;
        date.tm_min = 22;
        date.tm_isdst = -1;
        return static_cast<int64_t>(std::mktime(&date));
    };
    const auto dec1 = localDecember(1), dec2 = localDecember(2);
    AccountRow earlyDate{{ProviderKind::Codex, {}}, {}};
    earlyDate.quota.fetchedEpoch = dec1;
    earlyDate.quota.windows = {{"5h", 14, dec2}};
    earlyDate.quota.savedResets = 1;
    earlyDate.quota.resetExpiries = {dec2};
    const auto earlyTip = formatAccountTooltip(earlyDate, dec1);
    require(earlyTip.find(L"(Dec 2 01:22)") != earlyTip.npos && earlyTip.ends_with(L"exp. Dec 2\nUpdated just now") &&
                earlyTip.find(L"  ") == earlyTip.npos,
            "Single-digit reset dates and expiries have no padding spaces");

    AccountRow ag{{ProviderKind::Antigravity, {}}, {}};
    ag.quota.tier = "Ultra";
    ag.quota.fetchedEpoch = now;
    ag.quota.windows = {{"Claude/GPT Week", 9, now}, {"Claude/GPT 5h", 25, now + 1800}};
    AppConfig config;
    config.compact = true;
    config.rows = {codex, ag};
    View view;
    view.now = now;
    const auto layout = makeLayout(config, view);
    require(layout.hit(20, 20).index == 0 && layout.hit(86, 20).index == 1,
            "Adjacent micro-rings expose their own accounts");
    const auto secondary = formatAccountTooltip(config.rows[layout.hit(86, 20).index], now);
    require(secondary.starts_with(L"Antigravity · Ultra") &&
                secondary.find(L"Claude 5h · 75%") < secondary.find(L"Claude Wk · 91% · due") &&
                makeTooltip(secondary, 300).width <= 320,
            "Legacy secondary pool uses consistent order and fits the tooltip");
    require(formatTraySummary({}) == L"QuotaGadget" &&
                formatTraySummary({ag}) == L"Antigravity · Claude 5h 75% Claude Wk 91%",
            "tray names the provider and keeps complete windows in canonical order");
    AccountRow offline{{ProviderKind::Codex, L"synthetic-profile-directory"}, {}};
    offline.quota.error = "Quota unavailable";
    require(formatAccountTooltip(offline, now) == L"Codex\nQuota unavailable",
            "unavailable account tooltip omits the profile directory");
    const std::vector<AccountRow> many{codex, ag, offline, codex, ag, offline};
    const auto full = formatTraySummary(many, 1024);
    require(full.size() > 127 && full.starts_with(L"Codex (sample) · 5h 86% Wk 66%\nAntigravity · ") &&
                full.ends_with(L"\nCodex · —"),
            "roomy status menu identifies repeated providers and includes the last offline account");
    require(formatTraySummary(many) == formatTraySummary(many, 127), "Windows tray default limit");
    for (size_t limit = 0; limit <= full.size(); ++limit) {
        const auto summary = formatTraySummary(many, limit);
        require(summary.size() <= limit, "tray honors the character budget");
        if (limit == full.size()) {
            require(summary == full, "exact-fit summary keeps the last window");
        } else if (limit && summary != L"…") {
            require(summary.ends_with(L" …"), "truncated tray marks omitted windows");
            const auto prefix = std::wstring_view(summary).substr(0, summary.size() - 2);
            require(full.starts_with(prefix) && (prefix.ends_with(L'%') || prefix.ends_with(L'—')),
                    "tray truncates only after a complete window or offline row");
        }
    }

    const Hit update{Action::UpdateApp, -1, L"Check for updates"};
    require(view.tooltip(update) == update.tip, "idle update action has its hint");
    view.manualUpdateFeedback = true;
    view.appUpdateStatus = L"Up to date";
    require(view.tooltip(update).empty(), "clean update result has no redundant tooltip");
    for (auto detail : {L"Updated · Restarting…", L"Updated · Reopen app", L"Run installer to update",
                        L"Move to Applications to update", L"App check failed"}) {
        view.appUpdateStatus = detail;
        require(view.tooltip(update) == detail, "update tooltip retains distinct result detail");
    }
}

} // namespace qg::test
