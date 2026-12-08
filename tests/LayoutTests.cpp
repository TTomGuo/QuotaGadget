#include "Test.h"
#include "ui/OverlayLayout.h"
#ifdef _WIN32
#include "ui/Overlays.h"
#endif
#include <algorithm>
#include <cmath>

namespace qg::test {

namespace {
bool hasAction(const Layout& l, Action a) {
    return std::ranges::any_of(l.regions, [&](const Region& r) { return r.hit.action == a; });
}

void contextMenuTests() {
    AccountRow row{{ProviderKind::Codex, {}}, {}};
    row.quota.windows = {{"Week", 25, 0}};
    row.quota.savedResets = 2;
    row.quota.email = "long-confirmation-header@example.test";
    for (const auto style : {DisplayStyle::Normal, DisplayStyle::Compact, DisplayStyle::Taskbar}) {
        const bool compact = style == DisplayStyle::Compact;
        const bool taskbar = style == DisplayStyle::Taskbar;
        const auto tray = buildTrayContextMenu(true, compact, taskbar);
#ifdef _WIN32
        MenuItems expected{{Action::Refresh, L"Refresh", Mark::Refresh}};
        if (taskbar) {
            expected.push_back({Action::ModeNormal, L"Expand", Mark::Expand});
            expected.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
        } else if (compact) {
            expected.push_back({Action::ModeNormal, L"Expand", Mark::Expand});
            expected.push_back({Action::ModeTaskbar, L"Taskbar", Mark::Taskbar});
        } else {
            expected.push_back({Action::ModeCompact, L"Compact", Mark::Collapse});
            expected.push_back({Action::ModeTaskbar, L"Taskbar", Mark::Taskbar});
        }
        expected.push_back({Action::Settings, L"Settings", Mark::Gear});
        expected.push_back({Action::Surface, {}});
        expected.push_back({Action::Hide, L"Hide", Mark::Hide});
        expected.push_back({Action::Quit, L"Quit", Mark::Close, true});
        const size_t visibilityIndex = 5;
        const size_t dividerIndex = 4;
#else
        if (taskbar) continue;
        const MenuItems expected{{Action::Refresh, L"Refresh", Mark::Refresh},
                                 {Action::ToggleCompact, compact ? L"Expand" : L"Compact",
                                  compact ? Mark::Expand : Mark::Collapse},
                                 {Action::Settings, L"Settings", Mark::Gear}, {Action::Surface, {}},
                                 {Action::Hide, L"Hide", Mark::Hide}, {Action::Quit, L"Quit", Mark::Close, true}};
        const size_t visibilityIndex = 4;
        const size_t dividerIndex = 3;
#endif
        require(tray == expected, "visible tray offers the other display styles and Hide in base order");
        auto hidden = buildTrayContextMenu(false, compact, taskbar);
        require(hidden.at(visibilityIndex).action == Action::Show && hidden[visibilityIndex].label == L"Show" &&
                    hidden[visibilityIndex].icon == Mark::Show,
                "hidden tray offers Show with an open eye");
        hidden[visibilityIndex] = tray[visibilityIndex];
        require(tray == hidden, "visibility changes only the Show/Hide entry");
        for (auto provider : {ProviderKind::Codex, ProviderKind::Claude, ProviderKind::Antigravity}) {
            auto account = row;
            account.account.provider = provider;
            const auto widget = buildWidgetContextMenu(compact, &account, false, taskbar);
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
    const auto measure = [](const Item& item, float, void*) -> TextExtent {
        return {static_cast<float>(item.text.size()) * 6.5f, item.size};
    };
    const auto model = buildResetConfirmation(row);
    require(model.size() == 5 && model[0].icon == Mark::Box && model[1].icon == Mark::Box &&
                model[2].label.empty() && model[2].icon == Mark::Box &&
                model[3].action == Action::ConfirmReset && model[3].icon == Mark::Check && model[3].label == L"Confirm Reset" &&
                model[4].action == Action::CancelReset && model[4].icon == Mark::Close && model[4].label == L"Cancel",
            "confirmation uses two plain headers, a divider, a check and a close icon");
    for (bool light : {false, true}) {
        const auto layout = buildPopupMenuLayout(model, light, 1, -1, measure, nullptr);
        const auto& title = layout.items.at(1);
        const auto& summary = layout.items.at(2);
        const auto& divider = layout.items.at(3);
        require(layout.items.size() == 8 && layout.height == 117 && title.mark == Mark::Text && summary.mark == Mark::Text &&
                    title.bold && !summary.bold && title.ink == Ink::Primary && summary.ink == Ink::SecondaryText &&
                    title.size == 12 && summary.size == 12 && title.rect.x == 13 && summary.rect.x == 13 &&
                    title.rect.h == 21 && summary.rect.h == 21 && title.rect.w == layout.width - 26 &&
                    layout.width == std::ceil(measure(title, 0, nullptr).width) + 26 && divider.ink == Ink::Divider &&
                    layout.hit(20, 19).action == Action::Surface && layout.hit(20, 37).action == Action::Surface,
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
                    check.rgb == confirm.rgb && check.rgb == (light ? std::optional<uint32_t>{0x2563eb} : std::nullopt) &&
                    close.mark == Mark::Close && close.ink == Ink::Secondary && cancel.ink == Ink::Primary &&
                    !close.rgb && !cancel.rgb && layout.hit(20, 70).action == Action::ConfirmReset,
                "confirmation actions have a blue check and a neutral cancel glyph below the divider");
        for (bool busy : {false, true}) {
            const auto reset = buildPopupMenuLayout(buildWidgetContextMenu(false, &row, busy), light, 1, -1, measure, nullptr);
            const auto& glyph = reset.items.at(1);
            const auto& label = reset.items.at(2);
            require(glyph.mark == Mark::Reset && glyph.ink == (busy ? Ink::Secondary : Ink::Accent) &&
                        label.ink == (busy ? Ink::SecondaryText : Ink::Accent) && glyph.rgb == label.rgb &&
                        glyph.rgb == (busy ? std::nullopt : check.rgb) && label.size == 13.5f && label.rect.h == 28,
                    "reset icon and text show availability in both themes");
        }
    }
}

void savedResetBadgeTests() {
    AppConfig config;
    View view;
    view.now = 1000;
    for (auto provider : {ProviderKind::Codex, ProviderKind::Claude, ProviderKind::Antigravity}) {
        auto& row = config.rows.emplace_back();
        row.account.provider = provider;
        row.quota.windows = {{provider == ProviderKind::Antigravity ? "Gemini Week" : "Week", 0, 86400}};
        row.quota.resetExpiries = {172800, 345600};
        row.quota.savedResets = 0;
        const auto emptyTip = formatAccountTooltip(row, view.now);
        require((emptyTip.find(L"\n0 saved resets") != emptyTip.npos) == (provider == ProviderKind::Codex),
                "only Codex includes a zero saved reset count in the tooltip");
        row.quota.savedResets = 2;
        const auto tip = formatAccountTooltip(row, view.now);
        const auto expiry = tip.find(L"\n2 saved resets · exp. ");
        require(expiry != tip.npos && tip.find(L", ", expiry) != tip.npos,
                "every provider includes the count and both expiry dates in the tooltip");
    }
    for (bool compact : {false, true}) {
        config.compact = compact;
        for (bool light : {false, true}) {
            view.light = light;
            for (auto& row : config.rows) row.quota.savedResets = -1;
            const auto unknown = makeLayout(config, view);
            for (auto& row : config.rows) row.quota.savedResets = 0;
            const auto empty = makeLayout(config, view);
            require(empty.items.size() == unknown.items.size() &&
                        std::ranges::none_of(empty.items, [](const Item& item) {
                            return item.ink == Ink::Glass || item.ink == Ink::Accent || item.text == L"0";
                        }),
                    "zero and unknown reset counts leave the rings bare");
            for (int count : {2, 12}) {
                for (auto& row : config.rows) row.quota.savedResets = count;
                const auto layout = makeLayout(config, view);
                require(layout.width == empty.width && layout.height == empty.height &&
                            (compact ? layout.height == 40 : layout.width == 156) &&
                            layout.viewport == empty.viewport && layout.items.size() == empty.items.size() + 9,
                        "the three badges add only paint marks and preserve gadget dimensions");
                for (size_t i = 0; i < layout.items.size(); ++i) {
                    const auto& fill = layout.items[i];
                    if (fill.ink != Ink::Accent) continue;
                    const auto& icon = layout.items.at(i - 2);
                    const auto& halo = layout.items.at(i - 1);
                    const auto& label = layout.items.at(i + 1);
                    const float h = compact ? 12.0f : 14.0f;
                    const float w = count > 9 ? (compact ? 17.0f : 20.0f) : h;
                    const float right = icon.rect.x + (compact ? 21.0f : 28.5f);
                    const float bottom = icon.rect.y + (compact ? 21.5f : 28.5f);
                    require(fill.mark == Mark::Box && fill.radius == h / 2 &&
                                fill.rect == Rect{right - w, bottom - h, w, h} &&
                                fill.rgb == (light ? std::optional<uint32_t>{0x2563eb} : std::nullopt) &&
                                halo.mark == Mark::Box && halo.ink == Ink::Glass && halo.radius == h / 2 + 1.5f &&
                                halo.rect == Rect{right - w - 1.5f, bottom - h - 1.5f, w + 3, h + 3},
                            "badge pill and glass halo fit the bottom-right corner of each ring");
                    require(label.mark == Mark::Text && label.text == (count > 9 ? L"9+" : L"2") &&
                                label.size == (compact ? 8 : 9) && label.bold && label.mono &&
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
                require(std::ranges::count_if(layout.items, [](const Item& item) {
                            return item.mark == Mark::Box && item.ink == Ink::Accent;
                        }) == 3,
                        "Codex, Claude and Antigravity each have a badge in both modes");
            }
        }
    }
    view.maxWidth = 95;
    view.scroll = 20;
    const auto partial = makeLayout(config, view);
    require(std::ranges::none_of(partial.items, [](const Item& item) {
                return item.ink == Ink::Accent;
            }),
            "a badge intersecting the compact viewport edge is hidden as a unit");
    view.scroll = 9999;
    const auto end = makeLayout(config, view);
    require(std::ranges::count_if(end.items, [](const Item& item) {
                return item.ink == Ink::Accent;
            }) == 1 && end.hit(25, 21).index == 2,
            "the last compact account shows its complete badge at the scroll limit");
}

void hoverBarLayoutTests() {
#ifdef _WIN32
    constexpr RECT work{-1920, -100, 0, 900};
    const auto above = placeHoverBarRect({-170, -74, -14, 60}, work, 76, 26);
    const RECT expectedAbove{-90, -100, -14, -74};
    require(!above.below && EqualRect(&above.rect, &expectedAbove),
            "the bar fits exactly above the card and shares its right edge");
    const auto flipped = placeHoverBarRect({-170, -75, -14, 60}, work, 76, 26);
    const RECT expectedBelow{-90, 60, -14, 86};
    require(flipped.below && EqualRect(&flipped.rect, &expectedBelow),
            "one pixel less room flips the bar directly below");
    const auto left = placeHoverBarRect({-2020, 10, -1864, 90}, work, 76, 26);
    const auto right = placeHoverBarRect({-140, 10, 16, 90}, work, 76, 26);
    const auto tall = placeHoverBarRect({-312, -100, 0, 892}, work, 152, 52);
    require(left.rect.left == work.left && right.rect.right == work.right &&
                tall.below && tall.rect.bottom == work.bottom,
            "placement clamps both horizontal edges and stays inside a work area with a tall card");
#endif
    for (bool below : {false, true}) {
        const auto bar = makeHoverBarLayout(below, below, false, 57, Action::ToggleCompact);
        const float pillY = below ? 4.0f : 0.0f;
        const auto& pill = bar.items.front();
        require(bar.width == hoverBarWidth && bar.height == 26 && !bar.glass && bar.light == below &&
                    pill.mark == Mark::Box && pill.ink == Ink::Glass && pill.radius == 11 &&
                    pill.rect == Rect{0, pillY, hoverBarWidth, 22},
                "the hover bar leaves four transparent DIPs on the card side of the pill");
        const auto refresh = bar.hit(16, pillY + 11), compact = bar.hit(38, pillY + 11),
                   settings = bar.hit(hoverBarWidth - 16, pillY + 11);
#ifdef _WIN32
        const auto taskbarBtn = bar.hit(60, pillY + 11);
        require(taskbarBtn.action == Action::ModeTaskbar && taskbarBtn.tip == L"Taskbar",
                "the Windows hover bar exposes a Taskbar dock action");
        constexpr size_t expectedItems = 6;
#else
        constexpr size_t expectedItems = 5;
#endif
        require(refresh.action == Action::Refresh && refresh.tip == L"Refresh" &&
                    compact.action == Action::ToggleCompact && compact.tip == L"Compact" &&
                    settings.action == Action::Settings && settings.tip == L"Settings" &&
                    bar.hit(38, below ? 2.0f : 24.0f).action == Action::Surface,
                "the hover bar controls have labeled hit targets and the touch strip has no action");
        const auto& refreshGlyph = bar.items.at(1);
        const auto& highlight = bar.items.at(2);
        require(bar.items.size() == expectedItems && refreshGlyph.mark == Mark::Refresh && refreshGlyph.angle == 57 &&
                    highlight.mark == Mark::Box && highlight.ink == (bar.light ? Ink::Tonal : Ink::Elevated) &&
                    highlight.opacity == 1 && highlight.radius == 7 && highlight.rect == Rect{28, pillY + 2, 20, 18},
                "only the hovered control has a highlight and the refresh glyph uses the live spin angle");
        const auto pressed = makeHoverBarLayout(below, below, false, 57, Action::ToggleCompact, Action::ToggleCompact);
        const auto outside = makeHoverBarLayout(below, below, false, 57, Action::ToggleCompact, Action::Settings);
        require(pressed.items.at(2).opacity == .65f && outside.items.at(2).opacity == 1 &&
                    pressed.items.at(2).rect == highlight.rect,
                "only pressing the hovered toolbar control dims its highlight");
        const auto expandedControl = makeHoverBarLayout(below, below, true, 0);
        require(expandedControl.hit(38, pillY + 11).tip == L"Expand" && expandedControl.items.at(2).mark == Mark::Expand,
                "the compact hover bar offers the expand action");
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
        const auto label = std::ranges::find_if(layout.items,
                                        [](const Item& i) { return i.text == L"Retry"; });
        const auto glyph = std::ranges::find_if(layout.items,
                                        [](const Item& i) { return i.mark == Mark::Refresh; });
        require(label != layout.items.end() && glyph != layout.items.end() &&
                    label->rgb == (light ? 0x92400eu : 0xfbbf24u) && glyph->rgb == label->rgb,
                "the Retry glyph and its label use the same amber foreground in both themes");
    }
}
} // namespace
void layoutTests() {
    AppConfig cfg;
    AccountQuota q;
    q.email = "studio@example.com";
    q.tier = "Pro";
    q.windows = {{"5h", 78, 36000}, {"Week", 12, 86400}};
    q.savedResets = 2;
    q.resetExpiries = {86700};
    q.fetchedEpoch = 35000;
    cfg.rows.push_back({{ProviderKind::Codex, {}}, q});
    AccountQuota ag;
    ag.windows = {{"Gemini 5h", 10, 37000}, {"Claude/GPT Week", 88, 86400}};
    ag.fetchedEpoch = 35000;
    cfg.rows.push_back({{ProviderKind::Antigravity, {}}, ag});
    View view;
    view.now = 35000;
    view.face = Face::Settings;
    auto layout = makeLayout(cfg, view);
    require(layout.width == 286, "Settings retains its 286 DIP width");
    require(layout.cards.size() == 2 && layout.cards[0].y == 50, "account list starts below the header");
    const float first = layout.cards[0].y + 16, second = layout.cards[1].y + 16;
    require(layout.hit(250, first).action == Action::Remove && layout.hit(27, first).action == Action::ReorderAccount,
            "remove precedes row hit");
    require(layout.hit(27, first).index == 0 && layout.hit(27, second).index == 1 &&
                second - first == ReorderState::pitch,
            "Settings exposes consecutive resting slots in config order");
    require(layout.hit(253, 300).action != Action::Remove && hasAction(layout, Action::AlwaysOnTop) &&
                hasAction(layout, Action::ToggleStartup) && hasAction(layout, Action::ThemeAuto) &&
                hasAction(layout, Action::ThemeDark) && hasAction(layout, Action::ThemeLight),
            "Settings prefers distinct control hit regions");
    require(std::ranges::none_of(layout.items,
                [](const Item& i) { return i.text == L"Skin" || i.text == L"Card" || i.text == L"Radial"; }) &&
                !hasAction(layout, Action::ToggleCompact),
            "Settings shows only current preferences");
    require(!layout.togglesOnDoubleClick(40, 21, view.face), "Settings ignores gadget double-click");
    require(!hasAction(layout, Action::AddAntigravity) && hasAction(layout, Action::AddClaude),
            "singleton add availability");
    cfg.rows.push_back({{ProviderKind::Claude, {}}, {}});
    const auto withClaude = makeLayout(cfg, view);
    for (std::wstring_view label : {L"✓ Claude", L"✓ Antigravity", L"+ Codex"}) {
        const bool enabled = label == L"+ Codex";
        const auto item = std::ranges::find(withClaude.items, label, &Item::text);
        require(item != withClaude.items.end() && item->bold == enabled &&
                    item->ink == (enabled ? Ink::Primary : Ink::SecondaryText) &&
                    std::ranges::any_of(withClaude.items, [&](const Item& bg) {
                        return bg.mark == Mark::Box && bg.rect == item->rect &&
                               bg.ink == Ink::Tonal && bg.opacity == (enabled ? 1.f : .45f);
                    }) && withClaude.hit(item->rect.x + 5, item->rect.y + 10).action ==
                              (enabled ? Action::AddCodex : Action::Surface),
                "only the enabled add pill has strong ink and an action");
    }
    require(!hasAction(layout, Action::UndoRemove), "idle Settings has no Undo button");
    view.canUndoRemove = true;
    view.status = L"Removed example.";
    const auto undoLayout = makeLayout(cfg, view);
    const auto undo = std::ranges::find(undoLayout.items, L"Undo", &Item::text);
    const auto status = std::ranges::find(undoLayout.items, view.status, &Item::text);
    require(undo != undoLayout.items.end() && status != undoLayout.items.end() &&
                undo->rect == Rect{210, status->rect.y + 3, 58, 25} && status->rect.w == 184 &&
                undoLayout.hit(239, undo->rect.y + 12).action == Action::UndoRemove,
            "Undo has its own hit target beside the removal message");
    view.canUndoRemove = false;
    view.status.clear();
    cfg.rows.pop_back();
    const Hit back = layout.hit(28, 24);
    require(back.action == Action::Done && back.tip == L"Back" && !hasAction(layout, Action::Hide), "Back header and quiet footer");
    const auto hasItem = [&](auto predicate) { return std::ranges::any_of(layout.items, predicate); };
    require(hasItem([](const Item& i) { return i.radius == 10 && i.ink == Ink::Tonal && i.rect.x == 14 &&
                                              i.rect.w == 258 && i.rect.h == 108; }), "three compact preference rows");
    require(!hasAction(layout, Action::ModeNormal) && !hasAction(layout, Action::ModeCompact) &&
                !hasAction(layout, Action::ModeTaskbar),
            "Settings omits display style toggles in favor of panel buttons and context menus");
    const auto slider = std::ranges::find_if(layout.regions,
                                     [](const Region& r) { return r.hit.action == Action::SetOpacity; });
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
    const auto savedAlwaysOnTop = cfg.alwaysOnTop;
    for (bool enabled : {false, true}) {
        cfg.alwaysOnTop = enabled;
        layout = makeLayout(cfg, view);
        require(hasItem([&](const Item& i) { return i.text == (enabled ? L"✓ Always on top" : L"Always on top") &&
                layout.hit(i.rect.x + 1, i.rect.y + i.rect.h / 2).action == Action::AlwaysOnTop; }),
                "full Always on top label toggles the setting in either state");
    }
    cfg.alwaysOnTop = savedAlwaysOnTop;
    const Hit remove = layout.hit(250, first);
    view.setPointer(remove);
    layout = makeLayout(cfg, view);
    require(hasItem([](const Item& i) { return i.rgb == 0xef4444u && i.opacity == .14f; }), "remove hover");
    view.setPointer(remove, remove);
    layout = makeLayout(cfg, view);
    require(hasItem([](const Item& i) { return i.rgb == 0xef4444u && i.opacity == .24f; }), "remove press");
    view.setPointer(layout.hit(250, second), remove);
    require(view.pressedAction == Action::Surface && view.hoveredIndex == 1, "same action on another row is not pressed");
    view.setPointer({});
    view.reorder.begin(cfg.rows.size(), 0);
    view.reorder.move(53, 17, 1000);
    layout = makeLayout(cfg, view);
    const auto lifted = std::ranges::find_if(layout.items,
                                     [](const Item& i) { return i.mark == Mark::Shadow; });
    const auto sibling = std::ranges::find_if(layout.items,
                                      [](const Item& i) { return i.mark == Mark::Antigravity; });
    require(lifted != layout.items.end() && sibling < lifted && lifted->rect.y == layout.cards[0].y + 36 &&
                layout.hit(27, layout.cards[1].y + 8).index == 0,
            "lifted row follows pointer and paints and hits above its sibling");
    view.reorder.finish(false, 1000);
    view.reorder.advance(1140);
    view.signingIn = true;
    view.maxHeight = 190;
    view.scroll = 9999;
    layout = makeLayout(cfg, view);
    require(layout.height == 190 && layout.scroll == layout.maxScroll && layout.maxScroll > 0, "scroll bound");
    require(hasAction(layout, Action::Cancel) && !hasAction(layout, Action::AddCodex),
            "sign-in cancellation target");
    require(layout.hit(28, 23).action == Action::Done &&
                layout.hit(246, layout.height - 24).action == Action::Quit,
            "scrolled viewport keeps header and footer accessible");
    view.face = Face::Gadget;
    view.now += 901;
    cfg.rows[0].quota.email = "あおい・ソフトウェア開発チーム・国際アカウント@example.com";
    view.scroll = 0;
    view.maxHeight = 960;
    layout = makeLayout(cfg, view);
    const auto account = layout.hit(25, 46);
    require(account.index == 0 && account.action == Action::Detail, "hover targets the first account");
    const auto tip = formatAccountTooltip(cfg.rows[account.index], view.now);
    require(tip.starts_with(L"Codex · Pro\n" + utf8ToWide(cfg.rows[0].quota.email)),
            "full Unicode identity and tier are present");
    require(tip.find(L"2 saved resets · exp. ") != tip.npos && tip.find(L"5h · 22% · in ") != tip.npos &&
                tip.find(L" (") != tip.npos,
            "saved reset history and exact local times are present");
    require(tip.ends_with(L"\nCached quota · 15m ago"), "stale data is identified in the account tooltip");
    savedResetBadgeTests();
    contextMenuTests();
    hoverBarLayoutTests();
    retryColorTests();
}

} // namespace qg::test
