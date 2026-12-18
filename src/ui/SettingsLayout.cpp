// ui — Arrange account rows, preferences and transient feedback on the Settings face.
// UI-thread layout and input share the same top-left DIP coordinates, including the opacity slider.

#include "Layout.h"
#include "core/Core.h"
#include <algorithm>
#include <cmath>

namespace qg {
namespace {
constexpr float kPad = 14, kCardWidth = settingsWidth - 2 * kPad, kSectionGap = 6;
constexpr float kCardRadius = 8, kControlRadius = 6, kDividerHeight = 1;
constexpr float kRowHeight = ReorderState::height, kPillHeight = 24, kStatusHeight = 28;
constexpr float kBodySize = 12, kLabelSize = 11, kSmallSize = 10;
constexpr float kLabelX = kPad + 12, kRuleWidth = settingsWidth - 2 * kLabelX;
constexpr float kSliderX = 101, kSliderWidth = 126;
constexpr float kInsetX = kPad + 8, kToggleWidth = 117, kToggleHeight = 26;
constexpr float kFooterEdgeWidth = 36;

struct SettingsBuilder : Builder {
    const AppConfig& config;
    const View& view;

    SettingsBuilder(const AppConfig& accounts, const View& state)
        : Builder(state.light), config(accounts), view(state) {}

    bool over(Action action, int index = -1) const {
        return view.hoveredAction == action && view.hoveredIndex == index;
    }

    bool down(Action action, int index = -1) const {
        return view.pressedAction == action && view.pressedIndex == index;
    }

    void pill(Rect rect, Action action, bool enabled) {
        add(Mark::Box, rect, enabled && over(action) ? Ink::Elevated : Ink::Tonal, rect.h / 2).opacity =
            enabled ? colors::controlAlpha(down(action)) : colors::disabledAlpha;
    }

    void button(Rect rect, const wchar_t* label, Action action, bool enabled = true) {
        pill(rect, action, enabled);
        text(rect, label, kLabelSize, enabled ? Ink::Primary : Ink::SecondaryText, enabled, Align::Center);
        region(rect, enabled ? action : Action::Disabled);
    }

    void destructive(Rect rect, Action action, int index = -1) {
        const bool hot = over(action, index);
        if (hot) {
            auto& background = add(Mark::Box, rect, Ink::Primary, kControlRadius);
            background.rgb = colors::destructiveFill;
            const auto tint = action == Action::Remove ? colors::removeTint : colors::quitTint;
            background.opacity = tint(hot, down(action, index));
        }
        auto& glyph = action == Action::Remove
                          ? add(Mark::Close, rect, Ink::Secondary)
                          : text(rect, L"Quit", kLabelSize, Ink::SecondaryText, false, Align::Center);
        if (hot) glyph.rgb = colors::destructive(view.light);
        region(rect, action, action == Action::Remove ? L"Remove account" : L"", index);
    }

    void accountRow(int index, bool lifted) {
        constexpr float gripX = 20, gripWidth = 16, gripHeight = 22, iconX = 43, iconSize = 16;
        constexpr float nameX = 67, nameWidth = 169;
        constexpr float handleX = 18, handleWidth = 21, handleHeight = 28;
        constexpr float removeX = 240, removeWidth = 28, removeHeight = 26;
        const auto& row = config.rows[static_cast<size_t>(index)];
        auto rect = out.cards[static_cast<size_t>(index)];
        rect.y += view.reorder.offset(index);
        const auto centered = [&](float x, float w, float h) -> Rect {
            return {x, rect.y + (rect.h - h) / 2, w, h};
        };
        const bool hot = over(Action::ReorderAccount, index) || over(Action::Account, index);
        if (lifted) add(Mark::Shadow, rect, Ink::Elevated, kCardRadius);
        box(rect, lifted || hot ? Ink::Elevated : Ink::Tonal, kCardRadius);
        // A one-DIP radius leaves only partially covered pixels at 100% scaling.
        add(Mark::Grip, centered(gripX, gripWidth, gripHeight), hot ? Ink::Primary : Ink::Secondary, 1.25f);
        add(providerMark(row.account.provider), centered(iconX, iconSize, iconSize));
        text({nameX, rect.y, nameWidth, rect.h},
             utf8ToWide(shortAccountLabel(config.rows, static_cast<size_t>(index))), kBodySize, Ink::Primary,
             true);
        region(rect, Action::Account, {}, index);
        region(centered(handleX, handleWidth, handleHeight), Action::ReorderAccount, L"Drag to reorder", index);
        destructive(centered(removeX, removeWidth, removeHeight), Action::Remove, index);
    }

    void themeRow(float y) {
        constexpr float labelWidth = 62, inset = 2, segmentWidth = 54, segmentHeight = 22;
        constexpr float trackHeight = segmentHeight + 2 * inset;

        struct ThemeChoice {
            const wchar_t* name;
            Action action;
        };

        static constexpr ThemeChoice choices[] = {
            {L"System", Action::ThemeAuto},
            {L"Light", Action::ThemeLight},
            {L"Dark", Action::ThemeDark},
        };
        const auto selected = config.theme == "dark"    ? Action::ThemeDark
                              : config.theme == "light" ? Action::ThemeLight
                                                        : Action::ThemeAuto;
        text({kLabelX, y, labelWidth, kRowHeight}, L"Theme", kBodySize);
        box({kSliderX, y + (kRowHeight - trackHeight) / 2, segmentWidth * std::size(choices) + 2 * inset,
             trackHeight},
            Ink::Track, kCardRadius);
        float x = kSliderX + inset;
        for (auto [name, action] : choices) {
            Rect rect{x, y + (kRowHeight - segmentHeight) / 2, segmentWidth, segmentHeight};
            const bool chosen = action == selected;
            if (chosen) box(rect, Ink::Elevated, kControlRadius);
            if (over(action))
                add(Mark::Box, rect, Ink::Primary, kControlRadius).opacity =
                    colors::themeTint(over(action), down(action));
            text(rect, name, kLabelSize, chosen || over(action) ? Ink::Primary : Ink::SecondaryText, chosen,
                 Align::Center);
            region(rect, action);
            x += rect.w;
        }
    }

    void opacityRow(float y) {
        constexpr float labelWidth = 68, valueX = 230, valueWidth = 37, trackHeight = 4;
        constexpr float idleRadius = 7, activeRadius = 8, border = 1.5f;
        constexpr float hitWidth = kSliderWidth + 2 * idleRadius;
        const float centerY = y + kRowHeight / 2;
        box({kLabelX, y, kRuleWidth, kDividerHeight}, Ink::Divider);
        text({kLabelX, y, labelWidth, kRowHeight}, L"Opacity", kBodySize);
        auto& label = text({valueX, y, valueWidth, kRowHeight}, std::to_wstring(config.opacity) + L"%", kLabelSize,
                           Ink::SecondaryText, false, Align::Right);
        label.mono = true;
        const float fill = kSliderWidth * config.opacity / 100;
        box({kSliderX, centerY - trackHeight / 2, kSliderWidth, trackHeight}, Ink::Track, trackHeight / 2);
        if (fill > 0) box({kSliderX, centerY - trackHeight / 2, fill, trackHeight}, Ink::Accent, trackHeight / 2);
        float radius = over(Action::SetOpacity) || down(Action::SetOpacity) ? activeRadius : idleRadius;
        const float x = kSliderX + fill;
        if (view.light) {
            box({x - radius, centerY - radius, 2 * radius, 2 * radius}, Ink::Accent, radius);
            radius -= border;
        }
        box({x - radius, centerY - radius, 2 * radius, 2 * radius}, view.light ? Ink::White : Ink::LightInk,
            radius);
        region({kSliderX - idleRadius, y, hitWidth, kRowHeight}, Action::SetOpacity);
    }

    void togglePill(Rect rect, const wchar_t* label, bool on, Action action, float radius) {
        if (on) {
            const float opacity = colors::toggleTint(over(action), down(action));
            add(Mark::Box, rect, Ink::Accent, radius).opacity =
                view.light ? opacity - colors::lightToggleReduction : opacity;
            // Keep 4.5:1 even on the pressed tint over the least favorable desktop backdrop.
            text(rect, label, kLabelSize, Ink::Primary, true, Align::Center).rgb = colors::toggleOn(view.light);
        } else {
            const auto idle = action == Action::AutoUpdateApp ? Ink::Tonal : Ink::Track;
            add(Mark::Box, rect, over(action) ? Ink::Elevated : idle, radius).opacity =
                colors::controlAlpha(down(action));
            text(rect, label, kLabelSize, over(action) ? Ink::Primary : Ink::SecondaryText, false, Align::Center);
        }
        region(rect, action);
    }

    void statusRow(float y) {
        constexpr float normalWidth = 242, undoWidth = 184;
        constexpr float spinnerX = 19, spinnerWidth = 20, labelX = 44, labelWidth = 162;
        constexpr float actionX = 210, actionWidth = 58;
        const Rect actionRect{actionX, y + (kStatusHeight - kPillHeight) / 2, actionWidth, kPillHeight};
        box({kPad, y, kCardWidth, kStatusHeight}, Ink::Tonal, kCardRadius);
        if (!view.signingIn) {
            const Rect message{kInsetX, y, view.undoCount ? undoWidth : normalWidth, kStatusHeight};
            text(message, view.status, kLabelSize, Ink::SecondaryText);
            region(message, Action::Status);
            if (view.undoCount) button(actionRect, L"Undo", Action::UndoRemove);
            return;
        }
        add(Mark::Refresh, {spinnerX, y, spinnerWidth, kStatusHeight}, Ink::Secondary).angle = view.spin;
        const auto label = view.status == L"Cancelling sign-in…"                 ? view.status.c_str()
                           : view.signingInProvider == ProviderKind::Claude      ? L"Adding Claude…"
                           : view.signingInProvider == ProviderKind::Antigravity ? L"Adding Antigravity…"
                                                                                 : L"Signing in to Codex…";
        text({labelX, y, labelWidth, kStatusHeight}, label, kLabelSize, Ink::SecondaryText);
        button(actionRect, L"Cancel", Action::Cancel);
    }

    void updateControls(float y) {
        constexpr float autoX = 52, autoWidth = 94, checkX = 150, checkWidth = 84;
        constexpr float iconInset = 6, iconWidth = 16, textInset = 25, pillRadius = kPillHeight / 2;
        constexpr Action action = Action::UpdateApp;
        const auto& status = view.appUpdateStatus;
        const bool result = view.manualUpdateFeedback && !view.updatingApp;
        const bool retry = result && status == L"App check failed";
        const bool needsInstaller =
            result && (status == L"Run installer to update" || status == L"Move to Applications to update");
        const bool warning = retry || needsInstaller;
        const bool busy = view.manualUpdateFeedback && view.updatingApp;
        togglePill({autoX, y, autoWidth, kPillHeight}, config.autoUpdateApp ? L"✓ Auto-update" : L"Auto-update",
                   config.autoUpdateApp, Action::AutoUpdateApp, pillRadius);
        if (!view.appUpdateAvailable) return;
        const Rect rect{checkX, y, checkWidth, kPillHeight};
        if (result) {
            auto& background = add(Mark::Box, rect, Ink::Primary, pillRadius);
            background.rgb = warning ? colors::updateWarningFill : colors::updateSuccessFill;
            background.opacity = colors::updateTint(over(action), down(action));
        } else
            pill(rect, action, !view.updatingApp);
        const bool refresh = !result || retry;
        const auto amber = colors::updateWarning(view.light);
        if (refresh) {
            auto& glyph = add(Mark::Refresh, {rect.x + iconInset, y, iconWidth, kPillHeight}, Ink::Secondary);
            glyph.angle = busy ? view.spin : 0;
            if (retry) glyph.rgb = amber;
        }
        const auto label = busy                             ? L"Checking…"
                           : !result                        ? L"Check"
                           : retry                          ? L"Retry"
                           : needsInstaller                 ? L"Installer needed"
                           : status.starts_with(L"Updated") ? L"✓ Updated"
                                                            : L"✓ Up to date";
        const float inset = refresh ? textInset : 0.f;
        const bool idleCheck = !result && !view.updatingApp;
        auto& title =
            text({rect.x + inset, y, rect.w - inset, rect.h}, label, needsInstaller ? kSmallSize : kLabelSize,
                 idleCheck ? Ink::Primary : Ink::SecondaryText, idleCheck, refresh ? Align::Left : Align::Center);
        if (result) title.rgb = warning ? amber : colors::updateSuccess(view.light);
        region(rect, view.updatingApp ? Action::Disabled : action, L"Check for updates");
    }

    void settings() {
        constexpr float backY = 10, backSize = 28, backRadius = 9;
        constexpr float titleX = 46, titleWidth = 180, titleSize = 20;
        constexpr float clipTop = 44, firstRowY = clipTop + kSectionGap;
        constexpr float emptyX = 16, emptyWidth = 250, emptyHeight = 22;
        constexpr float addWidth = 82, addHeight = 27;
        constexpr float preferenceHeight = 108, preferenceRadius = 10;
        constexpr float toggleInset = 7, toggleGap = 8, footerGap = 12;

        out.cards.reserve(config.rows.size());
        out.regions.reserve(16 + 3 * config.rows.size());
        out.items.reserve(36 + 5 * config.rows.size());
        const Rect back{kPad, backY, backSize, backSize};
        if (over(Action::Done))
            add(Mark::Box, back, view.light ? Ink::Tonal : Ink::Elevated, backRadius).opacity =
                colors::controlAlpha(down(Action::Done));
        add(Mark::Back, back, over(Action::Done) ? Ink::Primary : Ink::Secondary);
        region(back, Action::Done, L"Back");
        text({titleX, backY, titleWidth, backSize}, L"Settings", titleSize, Ink::Primary, true);
        clipped = true;
        float y = firstRowY;
        const int lifted = view.reorder.lifted(), count = static_cast<int>(config.rows.size());
        for (int i = 0; i < count; ++i) {
            out.cards.push_back({kPad, y, kCardWidth, kRowHeight});
            if (i != lifted) accountRow(i, false);
            y += ReorderState::pitch;
        }
        if (lifted >= 0 && lifted < count) accountRow(lifted, true);
        if (config.rows.empty()) {
            text({emptyX, y, emptyWidth, emptyHeight}, L"No accounts", kBodySize, Ink::SecondaryText);
            y += emptyHeight;
        } else
            y -= ReorderState::pitch - ReorderState::height;
        y += kSectionGap;

        struct AddControl {
            Action action;
            ProviderKind provider;
            const wchar_t* add;
            const wchar_t* present;
        };

        static constexpr AddControl controls[]{
            {Action::AddCodex, ProviderKind::Codex, L"+ Codex", nullptr},
            {Action::AddClaude, ProviderKind::Claude, L"+ Claude", L"✓ Claude"},
            {Action::AddAntigravity, ProviderKind::Antigravity, L"+ Antigravity", L"✓ Antigravity"}};
        float x = kPad;
        for (const auto& control : controls) {
            const bool present = control.present && config.hasProvider(control.provider);
            button({x, y, addWidth, addHeight}, present ? control.present : control.add, control.action,
                   !view.signingIn && !present);
            x += addWidth + kSectionGap;
        }
        y += addHeight + kSectionGap;
        if (view.signingIn || view.undoCount || !view.status.empty()) {
            statusRow(y);
            y += kStatusHeight + kSectionGap;
        }
        const float footerY = y + preferenceHeight + footerGap;
        box({kPad, y, kCardWidth, preferenceHeight}, Ink::Tonal, preferenceRadius);
        themeRow(y);
        opacityRow(y + kRowHeight);
        y += 2 * kRowHeight;
        box({kLabelX, y, kRuleWidth, kDividerHeight}, Ink::Divider);
        togglePill({kInsetX, y + toggleInset, kToggleWidth, kToggleHeight},
                   config.alwaysOnTop ? L"✓ Always on top" : L"Always on top", config.alwaysOnTop,
                   Action::AlwaysOnTop, kCardRadius);
        togglePill({kInsetX + kToggleWidth + toggleGap, y + toggleInset, kToggleWidth, kToggleHeight},
                   config.launchAtStartup ? L"✓ Launch at login" : L"Launch at login", config.launchAtStartup,
                   Action::ToggleStartup, kCardRadius);
        text({kPad, footerY, kFooterEdgeWidth, kPillHeight}, appVersionWide, kLabelSize, Ink::SecondaryText);
        updateControls(footerY);
        destructive({settingsWidth - kPad - kFooterEdgeWidth, footerY, kFooterEdgeWidth, kPillHeight},
                    Action::Quit);
        vertical(clipTop, footerY + kPillHeight + kPad, view);
    }
};
} // namespace

int opacityFromSliderDip(float dipX) {
    const float fraction = std::clamp((dipX - kSliderX) / kSliderWidth, 0.f, 1.f);
    return static_cast<int>(std::lround(fraction * 100));
}

Layout makeSettingsLayout(const AppConfig& config, const View& view) {
    SettingsBuilder builder(config, view);
    builder.settings();
    return std::move(builder.out);
}

} // namespace qg
