#include "LayoutBuilder.h"
#include "core/Version.h"
#include <algorithm>
#include <cmath>

namespace qg {
namespace {
constexpr float sliderX = 101, sliderWidth = 126;

struct SettingsBuilder : Builder {
    const AppConfig& cfg;
    const View& v;
    SettingsBuilder(const AppConfig& config, const View& view) : Builder(view.light), cfg(config), v(view) {}
    bool over(Action a, int i = -1) const { return v.hoveredAction == a && v.hoveredIndex == i; }
    bool down(Action a, int i = -1) const { return v.pressedAction == a && v.pressedIndex == i; }
    void pill(Rect r, Action a, bool enabled) {
        add(Mark::Box, r, enabled && over(a) ? Ink::Elevated : Ink::Tonal, r.h / 2).opacity =
            enabled && down(a) ? .65f : 1.f;
    }
    void button(Rect r, const wchar_t* label, Action a, bool enabled = true) {
        pill(r, a, enabled);
        text(r, label, 11, enabled ? Ink::Primary : Ink::Secondary, true, Align::Center);
        if (enabled) region(r, a);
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
        if (hot) glyph.rgb = v.light ? 0xdc2626 : 0xf87171;
        region(r, a, a == Action::Remove ? L"Remove account" : L"", index);
    }
    void accountRow(int i, bool lifted) {
        const auto& row = cfg.rows[static_cast<size_t>(i)];
        auto r = out.cards[static_cast<size_t>(i)];
        r.y += v.reorder.offset(i);
        const bool hot = over(Action::ReorderAccount, i);
        if (lifted) add(Mark::Shadow, r, Ink::Elevated, 8);
        box(r, lifted || hot ? Ink::Elevated : Ink::Tonal, 8);
        add(Mark::Grip, {20, r.y + 6, 16, 22}, hot ? Ink::Primary : Ink::Secondary);
        add(providerMark(row.account.provider), {43, r.y + 9, 16, 16});
        text({67, r.y, 169, 34}, utf8ToWide(shortAccountLabel(cfg.rows, static_cast<size_t>(i))), 12, Ink::Primary, true);
        region(r, Action::ReorderAccount, {}, i);
        destructive({240, r.y + 4, 28, 26}, Action::Remove, i);
    }
    void themeRow(float y) {
        struct ThemeChoice { const wchar_t* name; Action action; };
        static constexpr ThemeChoice choices[] = {
            {L"Auto", Action::ThemeAuto}, {L"Dark", Action::ThemeDark}, {L"Light", Action::ThemeLight},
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
    void preference(float y, const wchar_t* label, bool on, Action action) {
        box({26, y, 234, 1}, Ink::Divider);
        if (over(action)) add(Mark::Box, {17, y + 2, 252, 30}, Ink::Primary, 8).opacity = .05f;
        text({26, y, 200, 34}, label);
        box({240, y + 8, 31, 18}, on ? Ink::Accent : Ink::Track, 9);
        const float width = down(action) ? 15.f : 12.f;
        box({on ? 268 - width : 243.f, y + 11, width, 12}, on && !v.light ? Ink::DarkInk : Ink::White, 6);
        region({14, y, 258, 34}, action);
    }
    void statusRow(float y) {
        box({14, y, 258, 31}, Ink::Tonal, 8);
        if (!v.signingIn) {
            text({22, y, 242, 31}, v.status, 11, Ink::SecondaryText);
            return;
        }
        add(Mark::Refresh, {19, y, 20, 31}, Ink::Secondary).angle = v.spin;
        const auto label = v.status == L"Cancelling sign-in…" ? v.status.c_str() :
            v.signingInProvider == ProviderKind::Claude ? L"Adding Claude…" :
            v.signingInProvider == ProviderKind::Antigravity ? L"Adding Antigravity…" : L"Signing in to Codex…";
        text({44, y, 162, 31}, label, 11, Ink::SecondaryText);
        button({210, y + 3, 58, 25}, L"Cancel", Action::Cancel);
    }
    void updatePill(float y) {
        constexpr Action action = Action::UpdateApp;
        const auto& status = v.appUpdateStatus;
        const bool result = v.manualUpdateFeedback && !v.updatingApp;
        const bool retry = result && status == L"App check failed";
        const bool needsInstaller = result && (status == L"Run installer to update" ||
                                               status == L"Move to Applications to update");
        const bool warning = retry || needsInstaller;
        const bool busy = v.manualUpdateFeedback && v.updatingApp;
        const bool showDetail = result && (needsInstaller || status == L"Updated · Restarting…");
        Rect r{64, y, showDetail ? 158.f : busy || result ? 96.f : 67.f, 24};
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
            r.x += 25;
        }
        const auto label = busy ? L"Checking…" : !result ? L"Check" : retry ? L"Retry" :
            showDetail ? status.c_str() : status == L"Updated · Reopen app" ? L"✓ Updated" : L"✓ Up to date";
        auto& title = text({r.x, y, r.w - (refresh ? 25 : 0), 24}, label, needsInstaller ? 10.f : 11.f,
                           Ink::SecondaryText, false, refresh ? Align::Left : Align::Center);
        if (result) title.rgb = warning ? amber : (v.light ? 0x059669 : 0x34d399);
        if (!v.updatingApp) region({64, y, r.w, 24}, action, L"Check for updates");
    }
    void settings() {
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
        button({14, y, 82, 27}, L"+ Codex", Action::AddCodex, !v.signingIn);
        const bool hasClaude = cfg.hasProvider(ProviderKind::Claude);
        button({102, y, 82, 27}, hasClaude ? L"✓ Claude" : L"+ Claude", Action::AddClaude, !v.signingIn && !hasClaude);
        const bool hasAg = cfg.hasProvider(ProviderKind::Antigravity);
        button({190, y, 82, 27}, hasAg ? L"✓ Antigravity" : L"+ Antigravity", Action::AddAntigravity, !v.signingIn && !hasAg);
        y += 27;
        if (v.signingIn || !v.status.empty()) {
            statusRow(y + 6);
            y += 37;
        }
        y += 12;
#ifdef __APPLE__
        constexpr auto startupLabel = L"Launch at login";
#else
        constexpr auto startupLabel = L"Start with Windows";
#endif
        box({14, y, 258, 5 * 34}, Ink::Tonal, 10);
        themeRow(y);
        opacityRow(y += 34);
        preference(y += 34, L"Always on top", cfg.alwaysOnTop, Action::AlwaysOnTop);
        preference(y += 34, startupLabel, cfg.launchAtStartup, Action::ToggleStartup);
        preference(y += 34, L"Auto-update", cfg.autoUpdateApp, Action::AutoUpdateApp);
        y += 46;
        text({16, y, 46, 24}, appVersionWide, 11, Ink::SecondaryText);
        if (v.appUpdateAvailable) updatePill(y);
        destructive({226, y, 44, 24}, Action::Quit);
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
