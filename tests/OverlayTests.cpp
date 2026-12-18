#include "Test.h"
#include "ui/Layout.h"
#include <algorithm>
#include <ctime>
#include <iterator>

namespace qg::test {
namespace {

void statusPlacement() {
    constexpr ScreenEdges<int> work{-1000, -50, 0, 750};
    const auto check = [&](ScreenEdges<int> owner, bool compact, ScreenPoint<int> expected, int width = 220,
                           int height = 80) {
        const auto origin = placeStatusOrigin(owner, work, width, height, 8, compact);
        require(origin.x == expected.x && origin.y == expected.y && origin.x >= work.left &&
                    origin.x + width <= work.right && origin.y >= work.top && origin.y + height <= work.bottom,
                "status stays inside the work area");
    };
    check({-210, 90, -54, 280}, false, {-438, 90});
    check({-944, 90, -788, 280}, false, {-780, 90});
    check({-760, 690, -230, 730}, false, {-998, 670}, 230);
    check({-900, 90, -110, 280}, false, {-900, 288});
    check({-890, 660, -90, 730}, false, {-310, 572});
    check({-900, 90, -720, 130}, true, {-920, 138});
    check({-238, 90, -58, 130}, true, {-258, 138});
    check({-238, 700, -58, 740}, true, {-258, 612});
    check({-1040, -55, -860, -15}, true, {-1000, -7});
    check({-218, 0, 32, 740}, true, {-220, -50});
    const auto tooWide = placeStatusOrigin({-800, 90, -760, 130}, work, 1200, 80, 8, true);
    require(tooWide.x == work.left, "status wider than work area pins to the left edge");
}

void hoveredAccountRows() {
    AppConfig config;
    config.rows = {
        {{ProviderKind::Codex, {}}, {}}, {{ProviderKind::Antigravity, {}}, {}}, {{ProviderKind::Claude, {}}, {}}};
    config.rows[1].quota.windows = {{"Gemini Week", 0, 1000}, {"Claude/GPT Week", 0, 1000}};
    const auto isHighlight = [](const Item& item) {
        return item.mark == Mark::Box && item.ink == Ink::Tonal && item.clipped;
    };
    for (bool compact : {false, true}) {
        config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        View view;
        const auto idle = makeLayout(config, view);
        require(std::ranges::none_of(idle.items, isHighlight), "idle rows have no hover highlight");
        for (int row = 0; row < 3; ++row) {
            view.setPointer({Action::Detail, row, {}});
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
            const auto& rect = box->rect;
            const auto& viewport = hovered.viewport;
            const auto gauge = std::next(box);
            require(gauge != hovered.items.end() && rect.contains(gauge->rect.x, gauge->rect.y) &&
                        hovered.hit(gauge->rect.x, gauge->rect.y).index == row && rect.x >= viewport.x &&
                        rect.y >= viewport.y && rect.x + rect.w <= viewport.x + viewport.w &&
                        rect.y + rect.h <= viewport.y + viewport.h,
                    "hover highlight is drawn before the selected gauge and fits the viewport");
            require(rect.h == 26 && box->radius == 12, "Compact highlight is a rounded account pill");
        }
    }
}

} // namespace

void overlayTests() {
    statusPlacement();
    hoveredAccountRows();
    const auto makeStatus = [](std::wstring_view text, float height) {
        return buildStatusLayout(text, false, 1000, height);
    };
    const auto measure = [](const Item&, float) { return TextExtent{250.25f, 24.0f}; };
    const auto roomy = buildStatusLayout(L"Sync status", false, 1000, 200, measure);
    const auto multi = buildStatusLayout(L"Account\nDetail", false, 1000, 200, measure);
    require(!roomy.items.at(0).bold && roomy.items[0].size == 11.5f && multi.items.at(0).bold &&
                !multi.items.at(1).bold,
            "only multiline messages have a bold heading");
    const auto narrow = buildStatusLayout(L"Sync status", false, 250, 200, measure);
    require(roomy.width == 273 && roomy.items.size() == 1 && !roomy.items.front().wrap && narrow.width == 250 &&
                narrow.items.size() == 1 && narrow.items.front().wrap,
            "Status adds rounding headroom and still wraps at the work area width");
    const std::wstring cjk = L"日本語の長い表示名日本語の長い表示名日本語の長い表示名@example.test";
    const auto measured = makeStatus(cjk, 200);
    require(measured.items.size() == 1 && measured.items.front().text == cjk && measured.items.front().wrap &&
                measured.items.front().rect.h > 18 && measured.width <= 320,
            "CJK status uses measured glyph width");

    require(makeStatus(L"Refresh", 200).width < 100, "single-word status hugs its measured text");
    constexpr int64_t now = 1800000000;
    AccountRow codex{{ProviderKind::Codex, {}}, {}};
    codex.quota.email = "sample@example.test";
    codex.quota.savedResets = 1;
    codex.quota.windows = {{"5h", 14, now + 17280}, {"Week", 34, now + 597600}};
    View view;
    view.now = now;
    for (const auto count : {6u, 9u, 12u}) {
        std::vector<AccountRow> failed(count, codex);
        for (unsigned i = 0; i < count; ++i) {
            failed[i].quota.email = "person" + std::to_string(i) + "@example.test";
            failed[i].quota.error = "Request timed out";
            failed[i].quota.fetchedEpoch = now - 30;
        }
        const auto detail = freshnessDetail(failed, view);
        const float fullHeight = 60.f * count + 42;
        for (const auto height : {66.f, 119.f, 120.f, 539.f, 540.f, fullHeight - 1, fullHeight, 1000.f}) {
            const auto status = buildStatusLayout(detail, false, 1280, height);
            const auto& lines = status.items;
            require(status.height <= height && lines.size() >= 3 && lines.front().text == L"Sync failed" &&
                        lines.back().text == L"Select Refresh to retry",
                    "bounded sync banner reserves the retry footer");
            size_t i = 1, shown = 0;
            while (i < lines.size() - 1 && !lines[i].text.starts_with(L'+')) {
                if (shown) require(lines.at(i++).text.empty(), "account separator");
                require(lines.at(i++).text == L"Codex · person" + std::to_wstring(shown) + L"@example.test" &&
                            lines.at(i++).text == L"Request timed out" &&
                            lines.at(i++).text.starts_with(L"Last success "),
                        "show an entire failed account in order");
                ++shown;
            }
            if (shown < count)
                require(lines.at(i++).text == L"+" + std::to_wstring(count - shown) + L" more failed",
                        "summarize every omitted account");
            const auto expected = height >= fullHeight ? count : (static_cast<size_t>(height) - 60) / 60;
            require(i + 1 == lines.size() && shown == expected,
                    "fit as many full accounts as possible without leaving an orphan heading");
        }
        const auto tiny = makeStatus(detail, 48);
        require(tiny.items.size() == 2 &&
                    tiny.items.front().text == L"+" + std::to_wstring(count) + L" more failed" &&
                    tiny.items.back().text == L"Select Refresh to retry" && makeStatus(detail, 29).items.empty(),
                "tiny work areas prioritize a complete count and retry hint");
        failed.front().quota.email = std::string(55, 'W') + "@example.test";
        const auto wrapped = makeStatus(freshnessDetail(failed, view), 120);
        require(wrapped.items.size() == 3 && wrapped.items.at(1).text == tiny.items.front().text &&
                    wrapped.items.back().text == tiny.items.back().text,
                "a wrapped account that would displace the summary is omitted in full");
    }
    const auto freshness = [&](int64_t fetched, std::wstring_view expected) {
        codex.quota.fetchedEpoch = fetched;
        const auto detail = freshnessDetail({&codex, 1}, view);
        const auto label = detail.substr(0, detail.find(L'\n'));
        require(expected.empty() ? !label.starts_with(L"Stale") : label == expected,
                "freshness diagnostics mark only stale quotas and report cache age");
    };
    freshness(now + 1, {});
    freshness(now - 900, {});
    freshness(now - 901, L"Stale · 15m");
    freshness(now - 3599, L"Stale · 59m");
    freshness(now - 3600, L"Stale · 1h");
    freshness(now - 86400, L"Stale · 1d");
    freshness(0, L"Stale");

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
    codex.quota.resetExpiries = {localDecember(10), localDecember(2)};
    require(buildResetConfirmation(codex, 0).at(1).label == L"Reset to 100%? · exp. Dec 2",
            "confirmation shows the earliest local expiry without padding the day");

    AccountRow ag{{ProviderKind::Antigravity, {}}, {}};
    ag.quota.fetchedEpoch = now;
    ag.quota.windows = {{"Claude/GPT Week", 9, now}, {"Claude/GPT 5h", 25, now + 1800}};
    AppConfig config;
    config.style = DisplayStyle::Compact;
    config.rows = {codex, ag};
    const auto layout = makeLayout(config, view);
    require(layout.hit(20, 20).index == 0 && layout.hit(86, 20).index == 1,
            "Adjacent micro-rings expose their own accounts");
    require(formatTraySummary({}) == L"QuotaGadget" &&
                formatTraySummary({ag}) == L"Antigravity · Claude 5h 75% Claude Wk 91%",
            "tray names the provider and keeps complete windows in canonical order");
    auto mixed = ag;
    mixed.quota.windows = {{"Other 7d", 10, 0},      {"Claude/GPT Week", 20, 0}, {"Claude Wk", 21, 0},
                           {"Gemini Weekly", 30, 0}, {"Claude 5h", 40, 0},       {"Gemini 5h", 50, 0}};
    const auto expected = L"Antigravity · Gemini 5h 50% Gemini Wk 70% Claude 5h 60% Claude Wk 80% "
                          L"Claude Wk 79% Other Wk 90%";
    require(!quotaWindowsInOrder(mixed.quota) && formatTraySummary({mixed}) == expected,
            "legacy tray order normalizes aliases and keeps the order of equal ranks");
    orderQuotaWindows(mixed.quota);
    require(quotaWindowsInOrder(mixed.quota) && formatTraySummary({mixed}) == expected,
            "ordered provider windows yield the same tray summary as a legacy cache");
    AccountRow offline{{ProviderKind::Codex, L"synthetic-profile-directory"}, {}};
    offline.quota.error = "Request timed out";
    const auto missing = freshnessDetail({&offline, 1}, view);
    require(missing.find(L"Request timed out") != missing.npos &&
                missing.find(L"synthetic-profile") == missing.npos,
            "unavailable account diagnostics omit the profile directory");
    const std::vector<AccountRow> many{codex, ag, offline, codex, ag, offline};
    const auto full = formatTraySummary(many, 1024);
    require(full.size() > 127 &&
                full.starts_with(L"Sync failed · Codex · Request timed out\nCodex · Request timed out\n") &&
                full.find(L"Codex (sample) · 5h 86% Wk 66%\nAntigravity · ") != full.npos,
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
            require(full.starts_with(prefix) &&
                        (prefix.ends_with(L'%') || prefix.ends_with(L"Request timed out") ||
                         prefix == L"Sync failed · "),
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
