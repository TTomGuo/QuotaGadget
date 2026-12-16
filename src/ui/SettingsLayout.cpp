#include "Layout.h"
#include "core/Core.h"
#include <algorithm>
#include <cmath>

namespace qg {
namespace {
constexpr float sliderX = 101, sliderWidth = 126, statusHeight = 28;

struct SettingsBuilder : Builder {
    const AppConfig& cfg;
    const View& v;
    SettingsBuilder(const AppConfig& config, const View& view) : Builder(view.light), cfg(config), v(view) {}
    bool over(Action a, int i = -1) const { return v.hoveredAction == a && v.hoveredIndex == i; }
    bool down(Action a, int i = -1) const { return v.pressedAction == a && v.pressedIndex == i; }
    void pill(Rect r, Action a, bool enabled) {
        add(Mark::Box, r, enabled && over(a) ? Ink::Elevated : Ink::Tonal, r.h / 2).opacity =
            !enabled ? .45f : down(a) ? .65f : 1.f;
    }
    void button(Rect r, const wchar_t* label, Action a, bool enabled = true) {
        pill(r, a, enabled);
        text(r, label, 11, enabled ? Ink::Primary : Ink::SecondaryText, enabled, Align::Center);
        region(r, enabled ? a : Action::Disabled);
    }
    void destructive(Rect r, Action a, int index = -1) {
        const bool hot = over(a, index);
        if (hot) {
            auto& bg = add(Mark::Box, r, Ink::Primary, 6);
            bg.rgb = 0xef4444;
            bg.opacity = down(a, index) ? .24f : a == Action::Remove ? .14f : .12f;
        }
        auto& glyph = a == Action::Remove ? add(Mark::Close, r, Ink::Secondary) :
                                            text(r, L"Quit", 11, Ink::SecondaryText, false, Align::Center);
        if (hot) glyph.rgb = v.light ? 0x991b1b : 0xf87171;
        region(r, a, a == Action::Remove ? L"Remove account" : L"", index);
    }
    void accountRow(int i, bool lifted) {
        const auto& row = cfg.rows[static_cast<size_t>(i)];
        auto r = out.cards[static_cast<size_t>(i)];
        r.y += v.reorder.offset(i);
        const bool hot = over(Action::ReorderAccount, i) || over(Action::Account, i);
        if (lifted) add(Mark::Shadow, r, Ink::Elevated, 8);
        box(r, lifted || hot ? Ink::Elevated : Ink::Tonal, 8);
        add(Mark::Grip, {20, r.y + 6, 16, 22}, hot ? Ink::Primary : Ink::Secondary);
        add(providerMark(row.account.provider), {43, r.y + 9, 16, 16});
        text({67, r.y, 169, 34}, utf8ToWide(shortAccountLabel(cfg.rows, static_cast<size_t>(i))), 12, Ink::Primary, true);
#ifdef _WIN32
        region(r, Action::Account, L"Alt+Up or Alt+Down to reorder · Delete to remove", i);
#else
        region(r, Action::Account, {}, i);
#endif
        region({18, r.y + 3, 21, 28}, Action::ReorderAccount, L"Drag to reorder", i);
        destructive({240, r.y + 4, 28, 26}, Action::Remove, i);
    }
    void themeRow(float y) {
        struct ThemeChoice { const wchar_t* name; Action action; };
        static constexpr ThemeChoice choices[] = {
            {L"System", Action::ThemeAuto}, {L"Light", Action::ThemeLight}, {L"Dark", Action::ThemeDark},
        };
        const auto selected = cfg.theme == "dark" ? Action::ThemeDark : cfg.theme == "light" ? Action::ThemeLight : Action::ThemeAuto;
        text({26, y, 62, 34}, L"Theme");
        box({101, y + 4, 166, 26}, Ink::Track, 8);
        float x = 103;
        for (auto [name, action] : choices) {
            Rect r{x, y + 6, 54, 22};
            const bool chosen = action == selected;
            if (chosen) box(r, Ink::Elevated, 6);
            if (over(action)) add(Mark::Box, r, Ink::Primary, 6).opacity = down(action) ? .14f : .06f;
            text(r, name, 11, chosen || over(action) ? Ink::Primary : Ink::SecondaryText, chosen, Align::Center);
            region(r, action);
            x += r.w;
        }
    }
    void opacityRow(float y) {
        box({26, y, 234, 1}, Ink::Divider);
        text({26, y, 68, 34}, L"Opacity");
        text({230, y, 37, 34}, std::to_wstring(cfg.opacity) + L"%", 11, Ink::SecondaryText, false, Align::Right).mono = true;
        const float fill = sliderWidth * cfg.opacity / 100;
        box({sliderX, y + 15, sliderWidth, 4}, Ink::Track, 2);
        if (fill > 0) box({sliderX, y + 15, fill, 4}, Ink::Accent, 2);
        float radius = over(Action::SetOpacity) || down(Action::SetOpacity) ? 8.f : 7.f;
        const float x = sliderX + fill, centerY = y + 17;
        if (v.light) {
            box({x - radius, centerY - radius, 2 * radius, 2 * radius}, Ink::Accent, radius);
            radius -= 1;
        }
        box({x - radius, centerY - radius, 2 * radius, 2 * radius}, v.light ? Ink::White : Ink::LightInk, radius);
        region({94, y, 140, 34}, Action::SetOpacity);
    }
    void togglePill(Rect r, const wchar_t* label, bool on, Action action, float radius, std::wstring_view tip = {}) {
        if (on) {
            const float opacity = down(action) ? .28f : over(action) ? .22f : .16f;
            add(Mark::Box, r, Ink::Accent, radius).opacity = v.light ? opacity - .02f : opacity;
            // Keep 4.5:1 even on the pressed tint over the least favorable desktop backdrop.
            text(r, label, 11, Ink::Primary, true, Align::Center).rgb = v.light ? 0x1a3789u : 0xc7ecfeu;
        } else {
            const auto idle = action == Action::AutoUpdateApp ? Ink::Tonal : Ink::Track;
            add(Mark::Box, r, over(action) ? Ink::Elevated : idle, radius).opacity = down(action) ? .65f : 1.f;
            text(r, label, 11, Ink::SecondaryText, false, Align::Center);
        }
        region(r, action, tip);
    }
    void statusRow(float y) {
        box({14, y, 258, statusHeight}, Ink::Tonal, 8);
        if (!v.signingIn) {
            const Rect message{22, y, v.undoCount ? 184.f : 242.f, statusHeight};
            text(message, v.status, 11, Ink::SecondaryText);
            region(message, Action::Status);
            if (v.undoCount) button({210, y + 2, 58, 24}, L"Undo", Action::UndoRemove);
            return;
        }
        add(Mark::Refresh, {19, y, 20, statusHeight}, Ink::Secondary).angle = v.spin;
        const auto label = v.status == L"Cancelling sign-in…" ? v.status.c_str() :
            v.signingInProvider == ProviderKind::Claude ? L"Adding Claude…" :
            v.signingInProvider == ProviderKind::Antigravity ? L"Adding Antigravity…" : L"Signing in to Codex…";
        text({44, y, 162, statusHeight}, label, 11, Ink::SecondaryText);
        button({210, y + 2, 58, 24}, L"Cancel", Action::Cancel);
    }
    void updateControls(float y) {
        constexpr Action action = Action::UpdateApp;
        const auto& status = v.appUpdateStatus;
        const bool result = v.manualUpdateFeedback && !v.updatingApp;
        const bool retry = result && status == L"App check failed";
        const bool needsInstaller = result && (status == L"Run installer to update" ||
                                               status == L"Move to Applications to update");
        const bool warning = retry || needsInstaller;
        const bool busy = v.manualUpdateFeedback && v.updatingApp;
        togglePill({52, y, 94, 24}, cfg.autoUpdateApp ? L"✓ Auto-update" : L"Auto-update", cfg.autoUpdateApp,
                   Action::AutoUpdateApp, 12);
        if (!v.appUpdateAvailable) return;
        const Rect r{150, y, 84, 24};
        if (result) {
            auto& bg = add(Mark::Box, r, Ink::Primary, 12);
            bg.rgb = warning ? 0xf59e0b : 0x10b981;
            bg.opacity = down(action) ? .30f : over(action) ? .20f : .14f;
        } else pill(r, action, !v.updatingApp);
        const bool refresh = !result || retry;
        const auto amber = v.light ? 0x92400eu : 0xfbbf24u;
        if (refresh) {
            auto& glyph = add(Mark::Refresh, {r.x + 6, y, 16, 24}, Ink::Secondary);
            glyph.angle = busy ? v.spin : 0;
            if (retry) glyph.rgb = amber;
        }
        const auto label = busy ? L"Checking…" : !result ? L"Check" : retry ? L"Retry" :
            needsInstaller ? L"Installer needed" : status.starts_with(L"Updated") ? L"✓ Updated" : L"✓ Up to date";
        const float inset = refresh ? 25.f : 0.f;
        const bool idleCheck = !result && !v.updatingApp;
        auto& title = text({r.x + inset, y, r.w - inset, r.h}, label, needsInstaller ? 10.f : 11.f,
                           idleCheck ? Ink::Primary : Ink::SecondaryText, idleCheck, refresh ? Align::Left : Align::Center);
        if (result) title.rgb = warning ? amber : (v.light ? 0x065f46 : 0x6ee7b7);
        region(r, v.updatingApp ? Action::Disabled : action, L"Check for updates");
    }
    void settings() {
        out.cards.reserve(cfg.rows.size());
        out.regions.reserve(16 + 3 * cfg.rows.size());
        out.items.reserve(36 + 5 * cfg.rows.size());
        Rect back{14, 10, 28, 28};
        if (over(Action::Done)) add(Mark::Box, back, v.light ? Ink::Tonal : Ink::Elevated, 9).opacity = down(Action::Done) ? .65f : 1.f;
        add(Mark::Back, back, over(Action::Done) ? Ink::Primary : Ink::Secondary);
        region(back, Action::Done, L"Back");
        text({46, 10, 180, 28}, L"Settings", 20, Ink::Primary, true);
        clipped = true;
        float y = 50;
        const int lifted = v.reorder.lifted(), count = static_cast<int>(cfg.rows.size());
        for (int i = 0; i < count; ++i) {
            out.cards.push_back({14, y, 258, ReorderState::height});
            if (i != lifted) accountRow(i, false);
            y += ReorderState::pitch;
        }
        if (lifted >= 0 && lifted < count) accountRow(lifted, true);
        if (cfg.rows.empty()) {
            text({16, y, 250, 22}, L"No accounts", 12, Ink::SecondaryText);
            y += 22;
        } else y -= ReorderState::pitch - ReorderState::height;
        y += 6;
        struct AddControl { Action action; ProviderKind provider; const wchar_t* add; const wchar_t* present; };
        static constexpr AddControl controls[]{
            {Action::AddCodex, ProviderKind::Codex, L"+ Codex", nullptr},
            {Action::AddClaude, ProviderKind::Claude, L"+ Claude", L"✓ Claude"},
            {Action::AddAntigravity, ProviderKind::Antigravity, L"+ Antigravity", L"✓ Antigravity"}};
        float x = 14;
        for (const auto& c : controls) {
            const bool present = c.present && cfg.hasProvider(c.provider);
            button({x, y, 82, 27}, present ? c.present : c.add, c.action, !v.signingIn && !present);
            x += 88;
        }
        y += 27;
        if (v.signingIn || v.undoCount || !v.status.empty()) statusRow(y + 6);
        else if (count > 1) {
#ifdef _WIN32
            constexpr auto hint = L"Drag the grips or use Alt+↑ / ↓ to reorder";
#else
            constexpr auto hint = L"Drag the grips to reorder accounts";
#endif
            text({16, y + 6, 254, statusHeight}, hint, 11, Ink::SecondaryText, false, Align::Center);
        }
        y += 6 + statusHeight + 6;
        box({14, y, 258, 108}, Ink::Tonal, 10);
        themeRow(y);
        opacityRow(y += 34);
        y += 34;
        box({26, y, 234, 1}, Ink::Divider);
        togglePill({22, y + 7, 117, 26}, cfg.alwaysOnTop ? L"✓ Always on top" : L"Always on top", cfg.alwaysOnTop,
                   Action::AlwaysOnTop, 8);
        togglePill({147, y + 7, 117, 26}, cfg.launchAtStartup ? L"✓ Launch at login" : L"Launch at login", cfg.launchAtStartup,
                   Action::ToggleStartup, 8);
        y += 52;
        text({14, y, 36, 24}, appVersionWide, 11, Ink::SecondaryText);
        updateControls(y);
        destructive({236, y, 36, 24}, Action::Quit);
        vertical(44, y + 38, v);
    }
};
} // namespace

int opacityFromSliderDip(float dipX) {
    const float fraction = std::clamp((dipX - sliderX) / sliderWidth, 0.f, 1.f);
    return static_cast<int>(std::lround(fraction * 100));
}

Layout makeSettingsLayout(const AppConfig& config, const View& view) {
    SettingsBuilder builder(config, view);
    builder.settings();
    return std::move(builder.out);
}

} // namespace qg
