#include "PixelReadback.h"
#include "Preview.h"
#include "PreviewScenes.h"
#include "Test.h"
#include "core/Core.h"
#include "platform/FileSystem.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dwmapi.h>

namespace qg::test {
namespace {
constexpr auto dpi = PixelProbe::dpi;
constexpr auto scale = PixelProbe::scale;

constexpr Pixel desktop(bool light) {
    return light ? 0xeef2f8u : 0x1c1f27u;
}

int channel(Pixel p, unsigned shift) {
    return (p >> shift) & 255;
}

Pixel composite(Pixel p, Pixel backdrop) {
    Pixel color = 0;
    for (unsigned shift : {0u, 8u, 16u}) {
        const auto c = channel(p, shift) + (channel(backdrop, shift) * (255 - channel(p, 24)) + 127) / 255;
        color |= static_cast<Pixel>(std::min(255, c)) << shift;
    }
    return color;
}

double luminance(Pixel p) {
    static const auto linear = [] {
        std::array<double, 256> table{};
        for (size_t i = 0; i < table.size(); ++i) {
            const auto c = static_cast<double>(i) / 255;
            table[i] = c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
        }
        return table;
    }();
    return .2126 * linear[channel(p, 16)] + .7152 * linear[channel(p, 8)] + .0722 * linear[channel(p, 0)];
}

double ratio(Pixel a, Pixel b) {
    const auto x = luminance(a) + .05, y = luminance(b) + .05;
    return std::max(x, y) / std::min(x, y);
}

bool dot(const Item& item) {
    return item.mark == Mark::Box && item.rect.w == 5 && item.rect.h == 5 && item.rgb;
}

bool thumb(const Item& item) {
    return item.mark == Mark::Box &&
           (item.ink == Ink::White || item.ink == Ink::LightInk ||
            (item.ink == Ink::Accent && item.rect.h >= 14 && item.rect.w == item.rect.h));
}

bool foreground(const Item& item) {
    switch (item.mark) {
    case Mark::Box:
        return dot(item) || thumb(item);
    case Mark::Hairline:
    case Mark::Shadow:
    case Mark::Outline:
    case Mark::Arc:
        return false;
    case Mark::Text:
        return !item.text.empty();
    default:
        return true;
    }
}

Hit owner(const Layout& frame, const Item& item) {
    auto r = item.rect;
    return frame.hit(r.x + r.w / 2, r.y + r.h / 2);
}

bool intersects(Rect a, Rect b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

struct InkSample {
    unsigned visible{};
    // Track the weakest of four core pixels. A single bright fringe cannot satisfy the contrast check.
    std::array<double, 4> core{1, 1, 1, 1};

    void add(Pixel ink, Pixel background) {
        if (ink == background) return;
        const double contrast = ratio(ink, background);
        if (contrast >= 1.25) ++visible;
        if (contrast > core.front()) {
            core.front() = contrast;
            std::ranges::sort(core);
        }
    }

    bool legible(bool enabled) const { return visible >= 8 && (!enabled || core.front() >= 4.5); }

    void verify(bool enabled, const Item& item) const {
        if (legible(enabled)) return;
        throw std::runtime_error("mark " + std::to_string(static_cast<int>(item.mark)) + " " +
                                 wideToUtf8(item.text) + " at " + std::to_string(item.rect.x) + "," +
                                 std::to_string(item.rect.y) + " visible=" + std::to_string(visible) +
                                 " core contrast=" + std::to_string(core.front()));
    }
};

template <class F> void eachPixel(Rect rect, UINT width, UINT height, UINT resolution, F visit) {
    const auto factor = resolution / 96.f;
    const int left = std::max(0, static_cast<int>(std::floor(rect.x * factor)));
    const int top = std::max(0, static_cast<int>(std::floor(rect.y * factor)));
    const int right = std::min(static_cast<int>(width), static_cast<int>(std::ceil((rect.x + rect.w) * factor)));
    const int bottom = std::min(static_cast<int>(height), static_cast<int>(std::ceil((rect.y + rect.h) * factor)));
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
            visit(size_t(y) * width + x);
}

// Preserve clips, focus rings, halos, highlights and all backgrounds. When glyphs intersect (e.g. the
// reset badge over the Codex logo), erase just the one under test so its neighbor cannot provide ink.
Pixels withoutInk(const Layout& frame, UINT resolution = dpi) {
    auto empty = frame;
    std::erase_if(empty.items, foreground);
    return PixelProbe::direct(empty, resolution);
}

Pixels isolateOverlap(const Layout& frame, size_t index, UINT resolution) {
    const auto& item = frame.items[index];
    if (std::ranges::any_of(frame.items, [&](const Item& other) {
            return &other != &item && foreground(other) && intersects(item.rect, other.rect);
        })) {
        auto erased = frame;
        erased.items.erase(erased.items.begin() + index);
        return PixelProbe::direct(erased, resolution);
    }
    return {};
}

std::array<InkSample, 2> sample(const Layout& frame, size_t index, const Pixels& actual, const Pixels& empty) {
    const auto& item = frame.items[index];
    const auto isolated = isolateOverlap(frame, index, dpi);
    const auto& background = isolated.empty() ? empty : isolated;
    std::array<InkSample, 2> result{};
    eachPixel(item.rect, static_cast<UINT>(std::ceil(frame.width * scale)),
              static_cast<UINT>(std::ceil(frame.height * scale)), dpi, [&](size_t i) {
                  if (actual[i] == background[i]) return;
                  for (bool host : {false, true})
                      result[host].add(composite(actual[i], desktop(host)),
                                       composite(background[i], desktop(host)));
              });
    return result;
}

// Keep the switch exhaustive even when a new enumerator is appended after the last known action.
// Gesture commands below have no independent ink. Their entry and destination frames are both required.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(error : 4062)
#endif
Mark expectedMark(Action action, bool menu) {
    switch (action) {
    case Action::Refresh:
        return Mark::Refresh;
    case Action::Settings:
        return Mark::Gear;
    case Action::ModeNormal:
        return Mark::Expand;
    case Action::ModeCompact:
        return Mark::Collapse;
    case Action::ModeTaskbar:
        return Mark::Taskbar;
    case Action::Done:
        return Mark::Back;
    case Action::ReorderAccount:
        return Mark::Grip;
    case Action::Remove:
    case Action::CancelReset:
        return Mark::Close;
    case Action::SetOpacity:
        return Mark::Box;
    case Action::Hide:
        return Mark::Hide;
    case Action::Show:
        return Mark::Show;
    case Action::Quit:
        return menu ? Mark::Close : Mark::Text;
    case Action::UseReset:
        return Mark::Reset;
    case Action::ConfirmReset:
        return Mark::Check;
    case Action::Freshness:
    case Action::Account:
    case Action::Status:
    case Action::Detail:
    case Action::Disabled:
    case Action::UndoRemove:
    case Action::AddCodex:
    case Action::AddClaude:
    case Action::AddAntigravity:
    case Action::Cancel:
    case Action::AlwaysOnTop:
    case Action::ToggleStartup:
    case Action::ThemeAuto:
    case Action::ThemeDark:
    case Action::ThemeLight:
    case Action::AutoUpdateApp:
    case Action::UpdateApp:
        return Mark::Text;
    case Action::Surface:
    case Action::ToggleCompact:
    case Action::Count:
    case Action::ToggleFlyout:
        break;
    }
    throw std::runtime_error("no freestanding glyph for this action");
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

const Item& label(const Layout& frame, std::wstring_view text) {
    const auto it = std::ranges::find(frame.items, text, &Item::text);
    if (it == frame.items.end()) throw std::runtime_error("missing " + wideToUtf8(text));
    return *it;
}

const Region& target(const Layout& frame, Action action) {
    auto it = std::ranges::find_if(frame.regions, [=](const Region& r) { return r.hit.action == action; });
    if (it == frame.regions.end())
        throw std::runtime_error("missing target " + std::to_string(static_cast<int>(action)));
    return *it;
}

enum class Panel { Strip, Flyout, Compact, Normal, Settings, Menu, Banner };
constexpr std::array names{"Strip", "Flyout", "Compact", "Normal", "Settings", "Menu", "Banner"};

struct Matrix {
    PixelProbe probe;
    bool app{}, stripLight{};
    std::array<bool, static_cast<size_t>(Action::Count)> tested{};
    std::array<unsigned, names.size()> frames{};
    unsigned ink{}, disabled{}, pairs{}, mutations{};
    std::array<double, 2> minimum{21, 21};

    // Inert menu headers are read-only information. Only an inert row with a glyph is a disabled command.
    static bool inactive(const Layout& frame, const Item& item) {
        const auto hit = owner(frame, item);
        if (hit.action == Action::Disabled) return true;
        if (frame.glassInk != Ink::MenuGlass || hit.action != Action::Surface) return false;
        return std::ranges::any_of(frame.items, [&](const Item& other) {
            return foreground(other) && other.mark != Mark::Text && other.rect.y == item.rect.y;
        });
    }

    void controls(Panel panel, const Layout& frame) {
        const bool menu = panel == Panel::Menu;
        for (const auto& region : frame.regions) {
            const auto hit = region.hit;
            // Blank separators and the 10-DIP near-miss guard beside Settings deliberately own no ink.
            if (hit.action == Action::Surface || ((panel == Panel::Flyout || panel == Panel::Normal) &&
                                                  hit.action == Action::Disabled && region.rect.w == 10))
                continue;
            const auto owns = [&](Mark mark) {
                return std::ranges::any_of(frame.items, [&](const Item& item) {
                    const auto r = item.rect;
                    return item.mark == mark && foreground(item) &&
                           region.rect.contains(r.x + r.w / 2, r.y + r.h / 2) &&
                           owner(frame, item).sameTarget(hit);
                });
            };
            if (!owns(expectedMark(hit.action, menu)) || (menu && !owns(Mark::Text)))
                throw std::runtime_error("missing label/icon for action " +
                                         std::to_string(static_cast<int>(hit.action)));
            if (hit.action == Action::Detail || hit.action == Action::Account) {
                constexpr std::array providers{Mark::Codex, Mark::Claude, Mark::Antigravity};
                require(owns(providers.at(hit.index)) || (hit.index == 0 && owns(Mark::Refresh)),
                        "account text cannot substitute for its logo");
            }
            if (panel == Panel::Settings &&
                (hit.action == Action::UpdateApp || (hit.action == Action::Disabled && !hit.tip.empty()))) {
                for (const auto& item : frame.items) {
                    if (item.mark == Mark::Text &&
                        (item.text == L"Check" || item.text == L"Checking…" || item.text == L"Retry"))
                        require(owns(Mark::Refresh), "missing update glyph");
                }
            }
            tested.at(static_cast<size_t>(hit.action)) = true;
        }
    }

    void verify(Panel panel, const Layout& frame) try {
        const bool strip = panel == Panel::Strip;
        require(frame.light == (strip ? stripLight : app), "palette owner changed");
        controls(panel, frame);
        const auto actual = probe.render(frame);
        const auto empty = withoutInk(frame);
        unsigned checked = 0;
        for (size_t i = 0; i < frame.items.size(); ++i) {
            const auto& item = frame.items[i];
            if (!foreground(item)) continue;
            const bool enabled = !inactive(frame, item);
            // The app paints one transparent frame, then DWM composites it over the desktop.
            // Only the taskbar must be rerendered when the desktop changes independently.
            const auto results = sample(frame, i, actual, empty);
            for (bool host : {false, true}) {
                if (strip && stripLight != host) continue;
                results[host].verify(enabled, item);
                if (enabled) minimum[host] = std::min(minimum[host], results[host].core.front());
            }
            if (!enabled) ++disabled;
            ++checked;
        }
        require(checked != 0, "blank panel");
        ink += checked;
        ++frames.at(static_cast<size_t>(panel));
    } catch (const std::exception& e) {

        throw std::runtime_error(std::string(names.at(static_cast<size_t>(panel))) +
                                 (frame.light ? " Light " : " Dark ") + e.what());
    }

    // An erased glyph must fail the ink check in isolation, even with its full focus ring still painted.
    void eraseFocused(const Layout& frame, Mark mark, Action action) {
        require(std::ranges::find(frame.items, Mark::Outline, &Item::mark) != frame.items.end(),
                "focus ring missing");
        const auto it = std::ranges::find_if(frame.items, [&](const Item& item) {
            return item.mark == mark && owner(frame, item).action == action;
        });
        require(it != frame.items.end(), "mutation target");
        const size_t i = it - frame.items.begin();
        auto erased = frame;
        erased.items.erase(erased.items.begin() + i);
        const auto blank = probe.render(erased);
        const auto results = sample(frame, i, blank, withoutInk(frame));
        for (auto result : results)
            rejects([&] { result.verify(true, *it); }, "an erased foreground passed because of a focus ring");
        auto faded = frame;
        faded.items[i].opacity = .3f;
        const auto faint = probe.render(faded);
        for (auto result : sample(frame, i, faint, withoutInk(frame))) {
            result.verify(false, *it);
            rejects([&] { result.verify(true, *it); }, "visible low-contrast ink passed as enabled");
        }
        ++mutations;
    }

    // Compare just the captions, using identical text so wording and spinner motion cannot imply disability.
    void distinct(const Layout& enabled, Action action, Layout off, std::wstring_view caption) {
        const auto& offLabel = label(off, caption);
        require(inactive(off, offLabel), "expected a disabled button");
        const auto on = std::ranges::find_if(enabled.items, [&](const Item& item) {
            return item.mark == Mark::Text && owner(enabled, item).action == action;
        });
        require(on != enabled.items.end(), "missing enabled peer");
        auto& normalized = off.items[&offLabel - off.items.data()];
        normalized.text = on->text;
        normalized.rect.w = on->rect.w;
        const auto a = PixelProbe::direct(enabled), b = PixelProbe::direct(off), empty = withoutInk(enabled);
        const auto w1 = static_cast<UINT>(std::ceil(enabled.width * scale));
        const auto w2 = static_cast<UINT>(std::ceil(off.width * scale));
        const auto dx = static_cast<int>((normalized.rect.x - on->rect.x) * scale);
        const auto dy = static_cast<int>((normalized.rect.y - on->rect.y) * scale);
        for (bool host : {false, true}) {
            unsigned differences = 0;
            eachPixel(on->rect, w1, static_cast<UINT>(enabled.height * scale), dpi, [&](size_t i) {
                if (a[i] == empty[i]) return;
                const int x = static_cast<int>(i % w1) + dx, y = static_cast<int>(i / w1) + dy;
                const auto pa = composite(a[i], desktop(host)),
                           pb = composite(b.at(size_t(y) * w2 + x), desktop(host));
                if (std::abs(channel(pa, 16) - channel(pb, 16)) + std::abs(channel(pa, 8) - channel(pb, 8)) +
                        std::abs(channel(pa, 0) - channel(pb, 0)) >=
                    72)
                    ++differences;
            });
            if (differences < 24)
                throw std::runtime_error("indistinguishable peer " + wideToUtf8(caption) +
                                         " count=" + std::to_string(differences));
        }
        ++pairs;
    }

    void sweep(Panel panel, const AppConfig& config, const View& base, std::initializer_list<Action> only = {}) {
        auto idle = makeLayout(config, base);
        verify(panel, idle);
        const auto stateFrame = [&](const Layout& frame) {
            require(frame.regions == idle.regions, "interaction changed target geometry");
            require(std::ranges::count_if(frame.items, foreground) ==
                        std::ranges::count_if(idle.items, foreground),
                    "interaction lost a label or glyph");
            verify(panel, frame);
        };
        for (const auto& r : idle.regions) {
            const auto hit = r.hit;
            if (hit.action == Action::Disabled) {
                auto inactiveState = base;
                inactiveState.setPointer(hit, hit);
                require(makeLayout(config, inactiveState) == idle, "disabled control reacted to a press");
                continue;
            }
            if (only.size() && std::ranges::find(only, hit.action) == only.end()) continue;
            auto state = base;
            state.hovered = true;
            state.setPointer(hit);
            stateFrame(makeLayout(config, state));
            state.setPointer(hit, hit);
            stateFrame(makeLayout(config, state));
            // Keyboard reordering is Alt+Arrow on Account. The grip itself is pointer-only.
            if (hit.action == Action::ReorderAccount) continue;
            state = base;
            state.focus = hit;
            const auto focused = makeLayout(config, state);
            require(std::ranges::count(focused.items, Mark::Outline, &Item::mark) == 1, "missing focus outline");
            stateFrame(focused);
            if (panel == Panel::Normal && hit.action == Action::Refresh && !mutations)
                eraseFocused(focused, Mark::Refresh, hit.action);
            if (panel == Panel::Settings && hit.action == Action::Quit)
                eraseFocused(focused, Mark::Text, hit.action);
        }
    }

    void gadget(Panel panel) {
        AppConfig config;
        View view;
        populatePreviewSample(config, view);
        const bool strip = panel == Panel::Strip, compact = panel == Panel::Compact;
        config.setDisplayStyle(strip || panel == Panel::Flyout ? DisplayStyle::Taskbar
                               : compact                       ? DisplayStyle::Compact
                                                               : DisplayStyle::Normal);
        config.theme = app ? "light" : "dark";
        view.light = strip ? stripLight : config.lightTheme(!app);
        view.barFlyout = panel == Panel::Flyout;
        const auto base = makeLayout(config, view);
        const auto detail = target(base, Action::Detail).rect;
        const auto point = base.hit(detail.x + detail.w / 2, detail.y + detail.h / 2);
        require(point.movable() && point.index == 0 &&
                    base.hit(strip ? base.width - 1 : 1, 15).action == Action::Surface,
                "background and account gestures must stay reachable");
        tested[static_cast<size_t>(Action::Surface)] = true;
        if (strip) {
            require(base.glassOpacity == 0 && std::ranges::count_if(base.items, dot) == 1,
                    "resting strip with Claude warning");
            verify(panel, base);
            auto keyboard = view;
            keyboard.focus = point;
            const auto focused = makeLayout(config, keyboard);
            target(focused, Action::Refresh);
            require(std::ranges::count(focused.items, Mark::Outline, &Item::mark) == 1,
                    "keyboard alone must expand and focus the strip");
            verify(panel, focused);
            view.hovered = true;
        }
        const auto expanded = makeLayout(config, view);
        target(expanded, Action::Refresh);
        target(expanded, strip || panel == Panel::Flyout ? Action::ModeNormal
                         : compact                       ? Action::ModeTaskbar
                                                         : Action::ModeCompact);
        if (compact || strip) {
            require(std::ranges::count_if(expanded.items, dot) == 1, "nested Claude warning disappeared");
        } else {
            target(base, Action::Settings);
            target(base, Action::Freshness);
            label(base, L"2 resets");
            label(base, activeSavedResets(config.rows.front(), view.now).expiryText(view.now));
            require(std::ranges::count(base.items, Mark::Reset, &Item::mark) == 1, "missing saved-reset glyph");
            require(std::ranges::count(base.items, Mark::Claude, &Item::mark) == 2 &&
                        std::ranges::count(base.items, Mark::Arc, &Item::mark) == 4,
                    "dual-pool glyph or ring missing");
        }
        sweep(panel, config, view);
        if (!strip && !view.barFlyout) {
            require(base.togglesOnDoubleClick(detail.x + 10, detail.y + 10, Face::Gadget),
                    "Compact toggle unavailable");
            tested[static_cast<size_t>(Action::ToggleCompact)] = true;
        }
        if (strip) {
            view.barFlyout = true;
            auto flyout = view;
            flyout.light = app;
            flyout.hovered = false;
            const auto opened = makeLayout(config, flyout);
            target(opened, Action::ModeNormal);
            require(opened.light == app && opened.width == normalCardWidth, "strip opens an app-themed flyout");
            tested[static_cast<size_t>(Action::ToggleFlyout)] = true;
            view.barFlyout = false;
        }
        auto& row = config.rows.front();
        row.quota.resetExpiries.front() = view.now + 3600;
        if (!strip && !compact) {
            const auto warning = makeLayout(config, view);
            const auto& expiry = label(warning, activeSavedResets(row, view.now).expiryText(view.now));
            require(expiry.bold && expiry.rgb == colors::resetWarning(app), "sub-day countdown missing amber");
            verify(panel, warning);
        }
        view.refreshing = true;
        view.spin = 72;
        view.resetting = row.account;
        verify(panel, makeLayout(config, view));
        view.refreshing = false;
        view.spin = 0;
        view.resetting.reset();
        const auto saved = row.quota;
        for (int left : {0, 1, 20, 21, 42, 99, 100}) {
            for (auto& window : row.quota.windows)
                window.usedPercent = 100 - left;
            auto hovered = view;
            hovered.setPointer({Action::Detail, 0, {}});
            auto frame = makeLayout(config, hovered);
            label(frame, std::to_wstring(left) + L"%");
            verify(panel, frame);
        }
        for (int variant = 0; variant < 4; ++variant) {
            row.quota = saved;
            if (variant == 0) row.quota.fetchedEpoch = view.now - 901;
            if (variant == 1) row.quota.error = "Offline";
            if (variant >= 2) row.quota = {};
            if (variant == 2) row.quota.error = "No connection";
            const auto frame = makeLayout(config, view);
            if (variant == 2) label(frame, strip || compact ? L"!" : L"Quota unavailable");
            if (!strip && !compact)
                label(frame, variant == 0 ? L"Stale · 15m" : variant == 3 ? L"Loading…" : L"Sync failed");
            if (variant < 3)
                require(std::ranges::count_if(frame.items, dot) == (strip || compact ? 2 : 1), "sync dot missing");
            sweep(panel, config, view);
            if (strip) {
                auto rest = view;
                rest.hovered = false;
                verify(panel, makeLayout(config, rest));
            }
        }
        row.quota = saved;
        auto& pools = config.rows.back().quota.windows;
        pools = {{"Gemini Week", 26, 0}, {"Claude Week", 79, 0}};
        const auto noWarning = makeLayout(config, view);
        require(std::ranges::none_of(noWarning.items, dot), "Claude dot persisted above 20 percent");
        verify(panel, noWarning);
        pools = {{"Claude Week", 94, 0}};
        const auto missingGemini = makeLayout(config, view);
        label(missingGemini, strip || compact ? L"!" : L"Gemini unavailable");
        verify(panel, missingGemini);
        config.rows.clear();
        verify(panel, makeLayout(config, view));
    }

    void settings() {
        AppConfig config;
        View view;
        populatePreviewSample(config, view);
        view.face = Face::Settings;
        view.light = app;
        const auto settingsFrame = [&] { return makeLayout(config, view); };
        const auto present = settingsFrame();
        label(present, appVersionWide);
        label(present, L"88%");
        label(present, L"Opacity");
        label(present, L"Theme");
        label(present, L"Settings");
        require(std::ranges::count(present.items, Mark::Grip, &Item::mark) == 3 &&
                    std::ranges::count(present.items, Mark::Close, &Item::mark) == 3,
                "account row grip or remove missing");
        sweep(Panel::Settings, config, view);
        view.reorder.begin(config.rows.size(), 0);
        view.reorder.move(ReorderState::pitch + 17, 17, 0);
        view.reorder.advance(160);
        verify(Panel::Settings, settingsFrame());
        view.reorder.clear();
        view.reorder.begin(config.rows.size(), 0);
        view.reorder.move(29, 17, 0);
        view.reorder.finish(false, 0);
        for (auto ms : {0, 16, 40, 80, 160}) {
            view.reorder.advance(ms);
            verify(Panel::Settings, settingsFrame());
        }
        require(settingsFrame() == present, "cancelled drag did not settle back into its original row");
        view.status = L"Account removed";
        view.undoCount = 1;
        label(settingsFrame(), view.status);
        sweep(Panel::Settings, config, view, {Action::UndoRemove, Action::Status});
        view.undoCount = 0;
        view.status = L"Sign-in failed";
        label(settingsFrame(), view.status);
        verify(Panel::Settings, settingsFrame());
        view.status.clear();
        config.rows.clear();
        const auto enabled = settingsFrame();
        auto counterfeit = enabled;
        for (auto& region : counterfeit.regions)
            if (region.hit.action == Action::AddCodex) region.hit.action = Action::Disabled;
        rejects([&] { distinct(enabled, Action::AddCodex, counterfeit, L"+ Codex"); },
                "changed hit action alone passed the disabled appearance check");
        sweep(Panel::Settings, config, view, {Action::AddCodex, Action::AddClaude, Action::AddAntigravity});
        distinct(enabled, Action::AddClaude, present, L"✓ Claude");
        distinct(enabled, Action::AddAntigravity, present, L"✓ Antigravity");
        view.signingIn = true;
        view.spin = 72;
        const auto signing = settingsFrame();
        const Hit inert{Action::Disabled, -1, {}};
        view.setPointer(inert, inert);
        require(settingsFrame() == signing, "disabled add pills reacted to a pointer press");
        view.setPointer({});
        distinct(enabled, Action::AddCodex, signing, L"+ Codex");
        distinct(enabled, Action::AddClaude, signing, L"+ Claude");
        distinct(enabled, Action::AddAntigravity, signing, L"+ Antigravity");
        for (auto provider : {ProviderKind::Codex, ProviderKind::Claude, ProviderKind::Antigravity}) {
            view.signingInProvider = provider;
            sweep(Panel::Settings, config, view, {Action::Cancel});
        }
        view.status = L"Cancelling sign-in…";
        label(settingsFrame(), view.status);
        verify(Panel::Settings, settingsFrame());
        view.status.clear();
        view.signingIn = false;
        view.updatingApp = true;
        for (bool manual : {false, true}) {
            view.manualUpdateFeedback = manual;
            const auto busy = settingsFrame();
            verify(Panel::Settings, busy);
            distinct(enabled, Action::UpdateApp, busy, manual ? L"Checking…" : L"Check");
        }
        view.updatingApp = false;
        for (const auto* status :
             {L"Up to date", L"Updated · Restarting…", L"App check failed", L"Run installer to update"}) {
            view.appUpdateStatus = status;
            sweep(Panel::Settings, config, view, {Action::UpdateApp});
        }
        view.manualUpdateFeedback = false;
        view.appUpdateAvailable = false;
        verify(Panel::Settings, settingsFrame());
        view.appUpdateAvailable = true;
        for (const auto* theme : {"auto", "light", "dark"}) {
            config.theme = theme;
            const auto choices = settingsFrame();
            require(label(choices, L"System").bold == (config.theme == "auto") &&
                        label(choices, L"Light").bold == (config.theme == "light") &&
                        label(choices, L"Dark").bold == (config.theme == "dark"),
                    "wrong selected theme segment");
            sweep(Panel::Settings, config, view, {Action::ThemeAuto, Action::ThemeDark, Action::ThemeLight});
        }
        for (bool on : {false, true}) {
            config.alwaysOnTop = config.launchAtStartup = config.autoUpdateApp = on;
            const auto preferences = settingsFrame();
            for (auto name : {L"Always on top", L"Launch at login", L"Auto-update"})
                require(label(preferences, std::wstring(on ? L"✓ " : L"") + name).bold == on,
                        "toggle label and state disagree");
            sweep(Panel::Settings, config, view,
                  {Action::AlwaysOnTop, Action::ToggleStartup, Action::AutoUpdateApp});
        }
        for (int opacity : {0, 50, 100}) {
            config.opacity = opacity;
            label(settingsFrame(), std::to_wstring(opacity) + L"%");
            sweep(Panel::Settings, config, view, {Action::SetOpacity});
        }
    }

    void overlays() {
        AppConfig config;
        View view;
        populatePreviewSample(config, view);
        auto& row = config.rows.front();
        row.quota.resetExpiries.front() = view.now + 3600;
        const auto menu = [&](const MenuItems& items) {
            const auto base = buildPopupMenuLayout(items, app, scale);
            verify(Panel::Menu, base);
            for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                const auto& item = items[i];
                if (item.label.empty()) continue;
                label(base, item.label);
                if (item.icon != Mark::Box)
                    require(std::ranges::any_of(base.items,
                                                [&](const Item& glyph) {
                                                    return glyph.mark == item.icon &&
                                                           glyph.rect.y == base.regions.at(i).rect.y;
                                                }),
                            "missing menu icon");
                if (!item.detail.empty()) label(base, item.detail);
                // Keyboard selection, pointer hover and a held press all draw the same active index.
                const auto active = buildPopupMenuLayout(items, app, scale, i);
                if (item.action == Action::Surface)
                    require(active == base, "disabled or read-only row highlighted");
                else
                    require(active.items.front().rect == active.regions[i].rect, "menu highlight misplaced");
                verify(Panel::Menu, active);
            }
            return base;
        };
        menu(buildTrayContextMenu(false, true));
        menu(buildTrayContextMenu(true, false, true));
        const auto enabled = menu(buildWidgetContextMenu(false, &row, false, false, view.now));
        menu(buildResetConfirmation(row, view.now));
        for (int reason = 0; reason < 3; ++reason) {
            if (reason == 1) row.quota.error = "Offline";
            if (reason == 2) {
                row.quota.error.clear();
                for (auto& window : row.quota.windows)
                    window.usedPercent = 0;
            }
            const auto items = buildWidgetContextMenu(false, &row, reason == 0, false, view.now);
            const auto disabledMenu = menu(items);
            distinct(enabled, Action::UseReset, disabledMenu, items.front().label);
        }
        for (const auto* text : {L"Updated now", L"Offline", L"Sync failed\nSelect Refresh to retry",
                                 L"Quota updated\nTwo resets available"}) {
            const auto banner = buildStatusLayout(text, app, 320, 100);
            require(banner.items.size() ==
                        (std::wstring_view(text).find(L'\n') == std::wstring_view::npos ? 1u : 2u),
                    "missing status line");
            verify(Panel::Banner, banner);
        }
    }

    void run(bool light) {
        app = light;
        probe.checkLayers();
        gadget(Panel::Strip);
        const auto stripInk = ink;
        const auto stripFrames = frames.front();
        const auto stripActions = tested;
        tested.fill(false);
        ink = frames.front() = 0;
        stripLight = true;
        gadget(Panel::Strip);
        require(ink == stripInk && frames.front() == stripFrames && tested == stripActions,
                "strip coverage changed with system theme");
        gadget(Panel::Flyout);
        gadget(Panel::Normal);
        gadget(Panel::Compact);
        settings();
        overlays();
        for (size_t i = 0; i < tested.size(); ++i)
            if (!tested[i]) throw std::runtime_error("untested Action " + std::to_string(i));
        for (bool host : {false, true}) {
            std::printf("Pixel matrix %s on %s: %zu actions, %u ink (%u disabled), %u peer comparisons, %u "
                        "erasures + fades, minimum %.3f",
                        app ? "Light" : "Dark", host ? "Light" : "Dark", tested.size(), ink, disabled, pairs,
                        mutations, minimum[host]);
            for (size_t i = 0; i < frames.size(); ++i)
                std::printf(" %s=%u", names[i], frames[i]);
            std::puts("");
        }
    }
};
} // namespace

namespace {
struct Capture {
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    HBITMAP bitmap{};
    HGDIOBJ previous{};
    void* data{};

    ~Capture() {
        if (previous) SelectObject(memory, previous);
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        if (screen) ReleaseDC(nullptr, screen);
    }

    void init(LONG w, LONG h) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &data, nullptr, 0);
        require(screen && memory && bitmap && data, "create live readback bitmap");
        previous = SelectObject(memory, bitmap);
        require(previous != nullptr, "select readback bitmap");
    }
};

int distance(Pixel a, Pixel b) {
    return std::max({std::abs(channel(a, 0) - channel(b, 0)), std::abs(channel(a, 8) - channel(b, 8)),
                     std::abs(channel(a, 16) - channel(b, 16))});
}
} // namespace

// Only called by the private-desktop input child. Never repaint into the capture DC on WM_PRINT.
// NOREDIRECTIONBITMAP windows may return success but no pixels. Always check the displayed desktop too.
void readPresented(HWND window, const Layout& frame, UINT resolution, bool hostLight, const char* fixture,
                   const char* panel) try {
    RECT client{};
    POINT origin{};
    require(onPrivateDesktop() && IsWindowVisible(window) && GetClientRect(window, &client) &&
                ClientToScreen(window, &origin),
            "locate the live window");
    const auto w = static_cast<UINT>(client.right), h = static_cast<UINT>(client.bottom);
    const auto stride = static_cast<UINT>(std::ceil(frame.width * resolution / 96.f));
    const auto pixels = PixelProbe::direct(frame, resolution);
    const auto empty = withoutInk(frame, resolution);
    require(w > 0 && h > 0 && w <= stride && stride - w <= 1 && size_t(h) * stride <= pixels.size() &&
                pixels.size() - size_t(h) * stride <= stride,
            "live window differs from oracle dimensions");
    Capture capture;
    capture.init(client.right, client.bottom);
    const auto directory = environment(L"QUOTAGADGET_TEST_PROOFS");
    static unsigned sequence{};
    const auto number = ++sequence;
    const auto save = [&](const wchar_t* source) {
        if (directory.empty()) return;
        createDirectories(directory);
        const auto name = std::to_wstring(number) + L"-" + utf8ToWide(fixture) + L"-" + utf8ToWide(panel) +
                          (frame.light ? L"-light" : L"-dark") + (hostLight ? L"-on-light-" : L"-on-dark-") +
                          source + L".png";
        saveCapturePng(joinPath(directory, name), w, h, resolution, capture.data);
    };

    // Build the WIC coverage masks on the intended desktop. In a PrintWindow DIB the same dark
    // logo can have little RGB distance from transparent black even when displayed contrast is high.
    struct Glyph {
        bool enabled;
        std::vector<std::pair<size_t, Pixel>> points;
    };

    std::vector<Glyph> glyphs;
    const auto host = desktop(hostLight);
    for (size_t index = 0; index < frame.items.size(); ++index) {
        const auto& item = frame.items[index];
        if (!foreground(item)) continue;
        const auto isolated = isolateOverlap(frame, index, resolution);
        const auto& background = isolated.empty() ? empty : isolated;
        auto& glyph = glyphs.emplace_back(Glyph{!Matrix::inactive(frame, item), {}});
        eachPixel(item.rect, w, h, resolution, [&](size_t i) {
            const auto k = (i / w) * stride + i % w;
            const auto backdrop = composite(background[k], host);
            if (distance(composite(pixels[k], host), backdrop) >= 40) glyph.points.emplace_back(i, backdrop);
        });
        require(!glyph.points.empty(), "live glyph has no visible reference ink");
    }
    require(!glyphs.empty(), "empty live reference");
    const auto* read = static_cast<const Pixel*>(capture.data);
    const auto assess = [&](Pixel base, bool screen = false) {
        GdiFlush();
        uint64_t error = 0;
        for (UINT y = 0; y < h; ++y)
            for (UINT x = 0; x < w; ++x)
                error += distance(read[y * w + x], composite(pixels[y * stride + x], base));
        const auto mean = static_cast<double>(error) / (w * h);
        for (const auto& glyph : glyphs) {
            size_t matched = 0;
            InkSample measured;
            for (const auto& [i, backdrop] : glyph.points) {
                const auto k = (i / w) * stride + i % w;
                const auto expected = composite(pixels[k], base);
                if (distance(read[i], expected) <= 16) ++matched;
                if (screen) measured.add(read[i] & 0xffffff, backdrop);
            }
            if (10 * matched < 9 * glyph.points.size() || (screen && !measured.legible(glyph.enabled)))
                return std::pair{mean, false};
        }
        return std::pair{mean, mean <= 1};
    };
    UpdateWindow(window);
    check(DwmFlush());
    std::memset(capture.data, 0, size_t(w) * h * 4);
    require(!assess(0).second && !assess(host, true).second, "blank live image passed the readback oracle");
    const bool printed = PrintWindow(window, capture.memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT) != FALSE;
    auto print = assess(0);
    if (!print.second) print = assess(desktop(hostLight));
    save(L"print");
    for (int attempt = 0; attempt < 4; ++attempt) {
        check(DwmFlush());
        require(onPrivateDesktop() &&
                    BitBlt(capture.memory, 0, 0, client.right, client.bottom, capture.screen, origin.x, origin.y,
                           SRCCOPY | CAPTUREBLT) &&
                    onPrivateDesktop(),
                "read visible compositor pixels");
        const auto [mean, match] = assess(host, true);
        if (match || attempt == 3) {
            save(L"desktop");
            std::printf("%s %s %s %s on %s %ux%u PrintWindow=%s (%.2f), desktop=%.2f\n",
                        match && printed && print.second ? "PASS" : "FAIL", fixture, panel,
                        frame.light ? "Light" : "Dark", hostLight ? "Light" : "Dark", w, h,
                        printed && print.second ? "match"
                        : printed               ? "unusable"
                                                : "unsupported",
                        print.first, mean);
            require(printed && print.second, "PrintWindow pixels differ from WIC");
            require(match, "composited window or glyph differs from WIC");
            return;
        }
    }
} catch (const Failure&) {

    throw std::runtime_error("DWM or WIC readback failure");
}

void pixelLegibility() {
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize pixel probe");

    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;

    try {
        for (bool app : {true, false})
            Matrix{}.run(app);
    } catch (const Failure& error) {
        char message[64]{};
        std::snprintf(message, sizeof(message), "pixel readback HRESULT %08lx", error.hr);
        throw std::runtime_error(message);
    }
}
} // namespace qg::test
