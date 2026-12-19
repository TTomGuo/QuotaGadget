#include "Test.h"
#include "ui/Layout.h"
#include "Preview.h"
#include "PreviewScenes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace qg::test {

namespace {
const Item& textItem(const Layout& layout, std::wstring_view value) {
    auto it = std::ranges::find_if(
        layout.items, [&](const Item& item) { return item.mark == Mark::Text && item.text == value; });
    if (it == layout.items.end()) throw std::runtime_error("missing Radial text: " + wideToUtf8(value));
    return *it;
}

Layout arcScene(bool light) {
    AppConfig config;
    config.rows = {{{ProviderKind::Codex, {}}, {}},  {{ProviderKind::Antigravity, {}}, {}},
                   {{ProviderKind::Claude, {}}, {}}, {{ProviderKind::Codex, {}}, {}},
                   {{ProviderKind::Claude, {}}, {}}, {{ProviderKind::Antigravity, {}}, {}}};
    config.rows[0].quota.windows = {{"Week", 0, 0}};
    config.rows[1].quota.windows = {{"Gemini 5h", 58, 0}, {"Gemini Wk", 90, 0}, {"Claude Wk", 16, 0}};
    config.rows[2].quota.windows = {{"Week", 99.95, 0}};
    config.rows[3].quota.windows = {{"5h", 0, 0}, {"Week", 0, 0}};
    config.rows[4].quota.windows = {{"Week", 100, 0}};
    config.rows[5].quota.windows = {{"Gemini Week", 40, 0}};
    View view;
    view.light = light;
    auto scene = makeLayout(config, view);
    scene.glass = false;
    std::erase_if(scene.items, [](const Item& item) { return item.mark != Mark::Arc; });
    require(scene.items.size() == 7, "render full, empty and partial provider and nested pool rings");
    return scene;
}

using Rgba = std::array<uint8_t, 4>;

Rgba opaque(uint32_t rgb) {
    return {static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb), 255};
}

template <class Sample> void checkArcPixels(const Layout& scene, Sample sample) {
    const Rgba track = scene.light ? Rgba{2, 3, 5, 31} : Rgba{46, 48, 54, 255}; // Premultiplied.
    const auto check = [&](const Item& arc, double degrees, Rgba expected, const char* reason) {
        const double radians = degrees * std::numbers::pi / 180;
        const auto x = arc.rect.x + arc.rect.w / 2 + arc.radius * std::cos(radians);
        const auto y = arc.rect.y + arc.rect.h / 2 + arc.radius * std::sin(radians);
        const auto pixel = sample(static_cast<int>(2 * x), static_cast<int>(2 * y));
        for (size_t i = 0; i < expected.size(); ++i)
            require(std::abs(pixel[i] - expected[i]) <= 2, reason);
    };
    const auto active = [&](const Item& arc, double start, double sweep, float fraction) {
        const auto color = opaque(quotaGradient(scene.light, fraction, true));
        for (double t : {0.0, .5, 1.0})
            check(arc, start + sweep * fraction * t, color,
                  "arc start, midpoint and tip must all use the pool health color");
        if (fraction < 1)
            check(arc, start + sweep * (1 + fraction) / 2, track, "unspent arc length exposes the recessed track");
    };
    for (double angle : {-90.0, 0.0, 90.0, 180.0}) {
        check(scene.items[0], angle, opaque(quotaGradient(scene.light, 1.f, true)),
              "full quota paints the active ellipse at every cardinal point");
        check(scene.items[5], angle, track, "zero quota paints the recessed ellipse at every cardinal point");
    }
    active(scene.items[6], -90, 360, .60f);
    check(scene.items[6], -100, track, "the track precedes the 12 o'clock start");
    check(scene.items[6], 116, opaque(quotaGradient(scene.light, .60f, true)),
          "the active arc extends past the bottom toward its 126-degree tip");
    check(scene.items[6], 136, track, "the track follows the 126-degree tip");
    active(scene.items[1], -90, 360, .10f);
    active(scene.items[2], -90, 360, .84f);
    active(scene.items[3], -90, 360, .0005f);
    active(scene.items[4], -90, 360, 1.f);
}

double luminance(uint32_t rgb) {
    auto linear = [&](int shift) {
        const double s = ((rgb >> shift) & 255) / 255.0;
        return s <= .04045 ? s / 12.92 : std::pow((s + .055) / 1.055, 2.4);
    };
    return .2126 * linear(16) + .7152 * linear(8) + .0722 * linear(0);
}

double contrast(uint32_t first, uint32_t second) {
    const auto [dark, light] = std::minmax({luminance(first), luminance(second)});
    return (light + .05) / (dark + .05);
}

void mixedWindowTests() {
    AppConfig config;
    auto& quota = config.rows.emplace_back().quota;
    View view;
    view.now = quota.fetchedEpoch = 1000;
    for (const auto name : {"5h", "Week"}) {
        quota.windows = {{name, 20, view.now + 3600}, {"Day", 80, view.now + 7200}};
        const auto daily = makeLayout(config, view);
        const auto& value = textItem(daily, L"20%");
        require(textItem(daily, L"Day").rect.y < value.rect.y &&
                    textItem(daily, L"2h00m").rect.y == value.rect.y &&
                    std::ranges::none_of(
                        daily.items,
                        [&](const Item& item) {
                            return item.rect.y == value.rect.y && (item.text == L"5h" || item.text == L"Wk");
                        }),
                "a limiting Day window keeps its own name, percentage and countdown");
        quota.windows.back().usedPercent = 10;
        const auto standard = makeLayout(config, view);
        const auto& label = textItem(standard, std::string_view(name) == "5h" ? L"5h" : L"Wk");
        require(label.rect.y == textItem(standard, L"80%").rect.y &&
                    label.rect.y == textItem(standard, L"1h00m").rect.y,
                "a limiting standard window shows its own value and countdown");
    }
    quota.windows = {{"Day", 20.1, view.now + 3600}, {"5h", 20.1, view.now + 7200}};
    for (int order = 0; order < 2; ++order) {
        const auto tied = makeLayout(config, view);
        require(textItem(tied, L"5h").rect.y == textItem(tied, L"2h00m").rect.y,
                "a five-hour window wins an exact tie in either order");
        std::ranges::reverse(quota.windows);
    }
    quota.windows.front().usedPercent = 20.2;
    const auto rounded = makeLayout(config, view);
    require(textItem(rounded, L"Day").rect.y < textItem(rounded, L"1h00m").rect.y,
            "the smaller unrounded balance wins even when both percentages round to 80");
}

void savedResetExpiryTests() {
    AppConfig config;
    View view;
    std::tm date{};
    date.tm_year = 126;
    date.tm_mon = 11;
    date.tm_mday = 20;
    date.tm_hour = 12;
    date.tm_isdst = -1;
    const auto expiry = static_cast<int64_t>(std::mktime(&date));
    view.now = expiry - 86400;
    auto& row = config.rows.emplace_back();
    row.account.provider = ProviderKind::Codex;
    auto& quota = row.quota;
    quota.windows = {{"5h", 15, 0}, {"Week", 0, 0}};
    quota.fetchedEpoch = view.now;
    for (bool light : {false, true}) {
        view.light = light;
        quota.savedResets = 2;
        quota.resetExpiries = {-1, 0, expiry + 86400, expiry};
        const auto normal = makeLayout(config, view);
        const auto& count = textItem(normal, L"2 resets");
        const auto& detail = textItem(normal, L"exp. Dec 20");
        const auto icon = std::ranges::find(normal.items, Mark::Reset, &Item::mark);
        require(icon != normal.items.end() && icon->rect == Rect{55, 99, 10, 10} && count.rect.y == 97 &&
                    count.rect.h == 14 && count.size == 9.5f && count.ink == Ink::SecondaryText &&
                    detail.rect.y == count.rect.y && detail.rect.x + detail.rect.w == normal.width - 12 &&
                    detail.size == 9.5f && detail.mono && detail.align == Align::Right && !detail.bold &&
                    !detail.rgb && detail.ink == Ink::SecondaryText &&
                    normal.hit(160, 103).action == Action::Detail,
                "at 24 hours the quiet reset row shows the earliest local date on the metric rails");
        for (bool full : {false, true}) {
            quota.windows.front().usedPercent = full ? 0 : 15;
            const auto items = buildWidgetContextMenu(DisplayStyle::Normal, &row, false, view.now);
            const auto& first = items.front();
            const auto popup = buildPopupMenuLayout(items, light, 2);
            const auto& label = textItem(popup, full ? L"At 100% (2)" : L"Use Reset (2)");
            const auto& dateLabel = textItem(popup, L"exp. Dec 20");
            require(!first.warning && first.detail == dateLabel.text && dateLabel.mono && !dateLabel.bold &&
                        dateLabel.align == Align::Right &&
                        dateLabel.rect.x + dateLabel.rect.w == popup.width - 14 &&
                        label.rect.x + label.rect.w + 14 <= dateLabel.rect.x &&
                        popup.hit(dateLabel.rect.x, 20).action == (full ? Action::Surface : Action::UseReset),
                    "enabled and full menus expose the same expiry inside the correct hit target");
        }
        quota.windows.front().usedPercent = 15;
        quota.resetExpiries = {view.now, 0, -1, view.now + 14 * 3600 + 5 * 60};
        const auto soon = makeLayout(config, view);
        const auto& warning = textItem(soon, L"exp. 14h05m");
        const auto items = buildWidgetContextMenu(DisplayStyle::Normal, &row, false, view.now);
        const auto menu = buildPopupMenuLayout(items, light, 2);
        const auto& menuWarning = textItem(menu, warning.text);
        require(textItem(soon, L"1").bold && textItem(soon, L"1 reset").size == 9.5f &&
                    items.front().label == L"Use Reset (1)" && items.front().warning && warning.bold &&
                    warning.mono && warning.rgb && menuWarning.rgb == warning.rgb && menuWarning.bold &&
                    (light ? contrast(0xdcdddf, *warning.rgb) >= 4.5 : *warning.rgb == 0xfbbf24) &&
                    buildResetConfirmation(row, view.now).at(1).label == L"Reset to 100%? · exp. 14h05m",
                "a partial expiry updates the badge, singular label, warning, menu and confirmation together");
        quota.savedResets = 123456;
        quota.resetExpiries = {view.now + 540};
        const auto large = makeLayout(config, view);
        const auto& many = textItem(large, L"123456 resets");
        const auto& shortExpiry = textItem(large, L"exp. 9m");
        require(TextMeasurer{}(many).width <= many.rect.w && many.rect.x + many.rect.w + 4 <= shortExpiry.rect.x &&
                    shortExpiry.rect.x + shortExpiry.rect.w == large.width - 12,
                "a large count uses the space before a short right-aligned expiry");
        quota.savedResets = 2;
        quota.resetExpiries = {view.now - 1, view.now, expiry};
        require(buildWidgetContextMenu(DisplayStyle::Normal, &row, false, view.now) ==
                    buildWidgetContextMenu(DisplayStyle::Normal),
                "expired credits remove the reset action and its separator even with surplus dates");
        for (auto style : {DisplayStyle::Normal, DisplayStyle::Compact, DisplayStyle::Taskbar}) {
            config.setDisplayStyle(style);
            view.barFlyout = style == DisplayStyle::Taskbar;
            quota.savedResets = 2;
            const auto expired = makeLayout(config, view);
            quota.savedResets = 0;
            require(expired == makeLayout(config, view),
                    "expired and zero credits have identical geometry and paint");
        }
        config.setDisplayStyle(DisplayStyle::Normal);
        view.barFlyout = false;
    }
    for (auto provider : {ProviderKind::Claude, ProviderKind::Antigravity}) {
        row.account.provider = provider;
        quota.savedResets = 0;
        const auto empty = makeLayout(config, view);
        quota.savedResets = 3;
        quota.resetExpiries = {expiry};
        require(empty == makeLayout(config, view), "non-Codex reset metadata never changes a layout");
    }
}

template <class Render> void checkSurfaceContrast(bool light, Render render) {
    // Preserve the actual stack of glass, tints and opacity. Sample flat ink and its adjacent background
    // at 2x so that glyph coverage and antialiasing do not get mistaken for color contrast.
    const auto check = [&](Layout frame, const char* surface, bool systemBar = false) {
        for (auto& item : frame.items) {
            if (item.mark != Mark::Text || item.text.empty()) continue;
            auto& r = item.rect;
            r = {std::floor(r.x + r.w / 2) - 2, std::floor(r.y + r.h / 2) - 1, 2, 2};
            item.mark = Mark::Box;
        }
        for (bool desktop : {false, true}) {
            if (systemBar && desktop != light) continue;
            const auto pixel = render(frame, desktop ? 0xeef2f8u : 0x1c1f27u);
            for (const auto& item : frame.items) {
                if (item.mark != Mark::Box || item.text.empty()) continue;
                const int x = static_cast<int>(item.rect.x * 2 + 2), y = static_cast<int>(item.rect.y * 2 + 2);
                const auto ratio = contrast(pixel(x, y), pixel(x + 4, y));
                if (ratio < 4.5)
                    throw std::runtime_error(std::string(surface) + (light ? " Light" : " Dark") +
                                             (desktop ? " on light " : " on dark ") + wideToUtf8(item.text) +
                                             " contrast " + std::to_string(ratio));
            }
        }
    };
    AppConfig config;
    View view;
    view.light = light;
    auto& quota = config.rows.emplace_back().quota;
    view.now = quota.fetchedEpoch = 1000;
    quota.windows = {{"Week", 0, 3600}};
    for (int left = 0; left <= 100; ++left) {
        quota.windows.front().usedPercent = 100 - left;
        const auto expected = std::to_wstring(left) + L"%";
        config.setDisplayStyle(DisplayStyle::Normal);
        check(makeLayout(config, view), "Normal");
        config.setDisplayStyle(DisplayStyle::Taskbar);
        view.barFlyout = true;
        check(makeLayout(config, view), "Flyout");
        view.barFlyout = false;
        check(makeMenuBarLayout(config, view), "Menu bar", true);
        for (bool bar : {false, true}) {
            config.setDisplayStyle(bar ? DisplayStyle::Taskbar : DisplayStyle::Compact);
            for (int state : {0, 1, 2}) {
                if (!bar && state == 1) continue;
                view.hovered = state != 0;
                view.setPointer(state == 2 ? Hit{Action::Detail, 0, {}} : Hit{});
                const auto strip = makeTaskbarLayout(config, view);
                require(textItem(strip, expected).rgb.has_value(), "fresh quota uses the health ramp");
                check(strip, bar ? "Taskbar" : "Compact", bar);
                quota.error = "offline";
                const auto dim = makeTaskbarLayout(config, view);
                check(dim, bar ? "Taskbar offline" : "Compact offline", bar);
                const auto& offline = textItem(dim, expected);
                require(!offline.rgb && offline.ink == Ink::Primary && offline.opacity == colors::dimmedQuotaAlpha,
                        "offline quota uses neutral ink");
                quota.error.clear();
                quota.fetchedEpoch = view.now - 901;
                const auto stale = makeTaskbarLayout(config, view);
                require(textItem(stale, expected) == offline, "age-only staleness uses the same neutral value");
                check(stale, bar ? "Taskbar stale" : "Compact stale", bar);
                quota.fetchedEpoch = view.now;
            }
        }
        view.hovered = false;
        view.setPointer({});
    }
    config = AppConfig{};
    populatePreviewSample(config, view);
    check(makeLayout(config, view), "Provider labels");
    config.rows.front().quota.resetExpiries.front() = view.now + 3600;
    check(makeLayout(config, view), "Expiry warning");
    view.face = Face::Settings;
    view.status = L"Sync failed";
    config.alwaysOnTop = config.autoUpdateApp = false;
    for (auto action : {Action::Surface, Action::AlwaysOnTop, Action::AutoUpdateApp, Action::Quit,
                        Action::UpdateApp, Action::ThemeAuto}) {
        const Hit target{action, -1, {}};
        for (bool pressed : {false, true}) {
            view.setPointer(target, pressed ? target : Hit{});
            view.manualUpdateFeedback = action == Action::UpdateApp;
            view.appUpdateStatus = L"App check failed";
            check(makeLayout(config, view), "Settings");
        }
    }
    view.setPointer({});
    view.updatingApp = view.manualUpdateFeedback = view.signingIn = true;
    check(makeLayout(config, view), "Settings busy");
    view.updatingApp = view.manualUpdateFeedback = view.signingIn = false;
    for (int opacity = 0; opacity <= 100; ++opacity) {
        config.opacity = opacity;
        check(makeLayout(config, view), "Settings opacity");
    }
    check(buildStatusLayout(L"Sync status\nDetails", light, 300, 100), "Status");
    for (bool soon : {false, true}) {
        auto& row = config.rows.front();
        row.quota.resetExpiries.front() = view.now + (soon ? 3600 : 86400);
        const auto menu = buildWidgetContextMenu(DisplayStyle::Normal, &row, false, view.now);
        for (int active = -1; active < static_cast<int>(menu.size()); ++active)
            check(buildPopupMenuLayout(menu, light, 2, active), "Quick Menu");
        check(buildPopupMenuLayout(buildWidgetContextMenu(DisplayStyle::Taskbar, &row, true, view.now), light, 2),
              "Quick Menu busy");
    }
    check(buildPopupMenuLayout(buildResetConfirmation(config.rows.front(), view.now), light, 2, 3),
          "Confirmation");
}

struct StarInk {
    unsigned colored{}, warmLeft{}, coolRight{};

    void sample(uint32_t rgb, uint32_t base, bool light, bool left, uint8_t coverage) {
        if (contrast(rgb, base) < 4.5) return;
        const auto pixel = opaque(rgb);
        const auto [lo, hi] = std::minmax({pixel[0], pixel[1], pixel[2]});
        // Opaque tinted channels are <=153 in Light or >=102 in Dark. Allow soft edges.
        if (hi - lo < 24 || (light ? hi > 161 : lo < 94)) return;
        ++colored;
        // Require at least 96% coverage. An antialiased edge must not supply the second hue.
        if (coverage < 246) return;
        const int r = pixel[0], g = pixel[1], b = pixel[2];
        if (left && r >= b + 24 && r >= g + 12) ++warmLeft;
        if (!left && b >= r + 24 && b >= g + 12) ++coolRight;
    }

    bool distinct() const { return warmLeft >= 2 && coolRight >= 2; }
};

// Composite a single saturated blue through the real glyph's coverage mask.
uint32_t flatStar(bool light, uint32_t base, uint8_t alpha) {
    const auto blue = opaque(light ? 0x1c597eu : 0x82bfe4u);
    const auto background = opaque(base);
    uint32_t rgb = 0;
    for (size_t i = 0; i < 3; ++i)
        rgb = (rgb << 8) | ((blue[i] * alpha + background[i] * (255 - alpha) + 127) / 255);
    return rgb;
}

// Exercise the native 2x status-item and lifted-row composites on both renderers.
template <class Render> void checkProviderContrast(bool light, Render render) {
    AppConfig config;
    View view;
    populatePreviewSample(config, view);
    view.light = light;
    const auto check = [&](const Layout& frame, Mark mark, uint32_t backdrop) {
        auto erased = frame;
        const auto logo = std::ranges::find(erased.items, mark, &Item::mark);
        require(logo != erased.items.end(), "missing provider artwork");
        const auto r = logo->rect;
        const int x = static_cast<int>(2 * r.x), y = static_cast<int>(2 * r.y), side = static_cast<int>(2 * r.w);
        std::vector<uint8_t> coverage;
        if (mark == Mark::Antigravity) {
            auto isolated = frame;
            isolated.items = {*logo};
            isolated.glass = false;
            // Copy the alpha crop before the next render reuses the Windows bitmap.
            const auto mask = render(isolated, std::nullopt);
            for (int dy = 0; dy < side; ++dy)
                for (int dx = 0; dx < side; ++dx)
                    coverage.push_back(static_cast<uint8_t>(mask(x + dx, y + dy) >> 24));
        }
        erased.items.erase(logo);
        const auto base = render(erased, backdrop)(x + side / 2, y + side / 2);
        const auto pixel = render(frame, backdrop);
        const auto tint = opaque(colors::claudeGlyph(light));
        StarInk star, flat, fringe;
        unsigned cores = 0;
        for (int dy = 0; dy < side; ++dy) {
            for (int dx = 0; dx < side; ++dx) {
                const auto rgb = pixel(x + dx, y + dy);
                if (mark == Mark::Claude) {
                    if (contrast(rgb, base) < 4.5) continue;
                    const auto rgba = opaque(rgb);
                    if (std::abs(rgba[0] - tint[0]) <= 16 && std::abs(rgba[1] - tint[1]) <= 16 &&
                        std::abs(rgba[2] - tint[2]) <= 16)
                        ++cores;
                } else {
                    const auto alpha = coverage[dy * side + dx];
                    star.sample(rgb, base, light, dx < side / 2, alpha);
                    const auto blue = flatStar(light, base, alpha);
                    flat.sample(blue, base, light, dx < side / 2, alpha);
                    fringe.sample(alpha >= 246 ? blue : rgb, base, light, dx < side / 2, alpha);
                }
            }
        }
        if (mark == Mark::Claude) {
            require(cores >= 4, "Claude mask tint or contrast");
        } else {
            require(star.colored >= 4, "star tint or contrast");
            require(star.distinct(), "star needs warm and cool regions inside the opaque silhouette");
            require(flat.colored >= 4 && flat.coolRight >= 2 && !flat.distinct(),
                    "a flat blue star must pass the tint check but fail the two-hue check");
            require(fringe.coolRight >= 2 && !fringe.distinct(), "a colored fringe cannot rescue a flat core");
        }
    };
    const auto strip = makeMenuBarLayout(config, view);
    view.face = Face::Settings;
    for (auto mark : {Mark::Claude, Mark::Antigravity}) {
        check(strip, mark, light ? 0xeef2f8 : 0x1c1f27);
        view.reorder.begin(config.rows.size(), mark == Mark::Claude ? 1 : 2);
        const auto lifted = makeLayout(config, view);
        require(std::ranges::count(lifted.items, Mark::Shadow, &Item::mark) == 1, "expected a lifted account");
        for (auto backdrop : {0xeef2f8u, 0x1c1f27u})
            check(lifted, mark, backdrop);
    }
}

template <class Render> void checkTogglePillContrast(bool light, Render render) {
    AppConfig config;
    config.alwaysOnTop = config.launchAtStartup = config.autoUpdateApp = true;
    View view;
    view.face = Face::Settings;
    view.light = light;
    view.manualUpdateFeedback = true;
    view.appUpdateStatus = L"Up to date";
    constexpr std::array targets{Hit{Action::AlwaysOnTop, -1, {}}, Hit{Action::ToggleStartup, -1, {}},
                                 Hit{Action::AutoUpdateApp, -1, {}}, Hit{Action::UpdateApp, -1, {}}};
    constexpr std::array labels{L"✓ Always on top", L"✓ Launch at login", L"✓ Auto-update", L"✓ Up to date"};
    for (size_t i = 0; i < targets.size(); ++i) {
        for (int state : {0, 1, 2}) {
            view.setPointer(state ? targets[i] : Hit{}, state == 2 ? targets[i] : Hit{});
            auto layout = makeLayout(config, view);
            std::array<Rect, labels.size()> pills;
            for (size_t j = 0; j < labels.size(); ++j) {
                const auto& text = textItem(layout, labels[j]);
                pills[j] = text.rect;
                // Render flat ink swatches so glyph antialiasing doesn't skew the contrast measurement.
                auto& swatch = layout.items[&text - layout.items.data()];
                swatch.mark = Mark::Box;
                swatch.rect = {text.rect.x + text.rect.w / 2 - 2, text.rect.y + text.rect.h / 2 - 2, 4, 4};
            }
            for (uint32_t backdrop : {0x000000u, 0xffffffu}) {
                const auto pixel = render(layout, backdrop);
                for (const auto& pill : pills) {
                    const int y = static_cast<int>(2 * pill.y + pill.h);
                    require(contrast(pixel(static_cast<int>(2 * pill.x) + 8, y),
                                     pixel(static_cast<int>(2 * pill.x + pill.w), y)) >= 4.5,
                            "active Settings pill ink meets 4.5:1 over tinted glass in all pointer states");
                }
            }
        }
    }
}

#ifdef _WIN32
void renderedInkContrast(bool light) {
    const auto result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    require(SUCCEEDED(result), "initialize COM for Radial contrast");

    struct Uninitialize {
        ~Uninitialize() { CoUninitialize(); }
    } uninitialize;

    const auto arcs = arcScene(light);
    PreviewBitmap image(440, std::max(440.f, arcs.height), 192);
    auto& target = image.target;
    auto& bitmap = image.bitmap;
    AppConfig config;
    View view;
    view.light = light;
    auto layout = makeLayout(config, view);
    require(textItem(layout, L"Add an account in Settings").ink == Ink::SecondaryText,
            "empty label uses secondary ink");
    // Draw a flat swatch with the same ink to measure composition without glyph antialiasing.
    layout.items.clear();
    Item swatch;
    swatch.mark = Mark::Box;
    swatch.rect = {76, 16, 24, 8};
    swatch.ink = Ink::SecondaryText;
    layout.items.push_back(swatch);
    Renderer renderer;
    Item probe;
    probe.text = L"wide label repeated twice";
    probe.wrap = true;
    const auto narrowMetrics = image.graphics->measureText(probe, 50);
    require(narrowMetrics.height > image.graphics->measureText(probe, 300).height,
            "measurement tracks wrap width");
    probe.wrap = false;
    require(narrowMetrics.height > image.graphics->measureText(probe, 50).height,
            "wrap flag invalidates same-width text");
    probe.wrap = true;
    for (int i = 1; i <= 512; ++i) {
        probe.size = static_cast<float>(8 + i % 80);
        probe.text = std::to_wstring(i);
        image.graphics->measureText(probe, 50);
    }
    probe.text = L"wide label repeated twice";
    probe.size = 12;
    require(narrowMetrics.height == image.graphics->measureText(probe, 50).height,
            "measurement survives font and layout churn");
    auto sample = [&](int x, int y) {
        const WICRect rect{x, y, 1, 1};
        std::array<BYTE, 4> bgra{};
        require(SUCCEEDED(bitmap->CopyPixels(&rect, 4, 4, bgra.data())), "read rendered alpha and ink");
        return bgra;
    };
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0.f));
    const auto arcsDrawn = renderer.draw(target.Get(), arcs);
    require(SUCCEEDED(target->EndDraw()) && SUCCEEDED(arcsDrawn),
            "draw Direct2D gauge arcs to the 192-DPI bitmap");
    checkArcPixels(arcs, [&](int x, int y) {
        const auto bgra = sample(x, y);
        return Rgba{bgra[2], bgra[1], bgra[0], bgra[3]};
    });
    config.rows = {
        {{ProviderKind::Codex, {}}, {}}, {{ProviderKind::Claude, {}}, {}}, {{ProviderKind::Antigravity, {}}, {}}};
    config.rows.front().quota.windows = {{"Week", 0, 0}};
    config.rows.front().quota.savedResets = 1;
    constexpr int64_t now = 1000;
    view.now = now;
    config.rows.front().quota.fetchedEpoch = now;
    require(!isQuotaStale(config.rows.front().quota, now), "opacity fixture requires fresh quota");
    constexpr std::array surfaces{std::pair{Face::Gadget, false}, std::pair{Face::Gadget, true},
                                  std::pair{Face::Settings, false}};
    for (const auto& [face, compact] : surfaces) {
        config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        view.face = face;
        view.maxHeight = 400;
        for (int opacity : {0, 25, 50, 88, 100}) {
            config.opacity = opacity;
            const auto surface = makeLayout(config, view);
            const int right = static_cast<int>(surface.width * 2) - 1,
                      bottom = static_cast<int>(surface.height * 2) - 1;
            const auto render = [&](D2D1_COLOR_F backdrop) {
                target->BeginDraw();
                target->Clear(backdrop);
                const auto drawn = renderer.draw(target.Get(), surface);
                require(SUCCEEDED(target->EndDraw()) && SUCCEEDED(drawn), "draw gadget or Settings");
            };
            render(D2D1::ColorF(0, 0.f));
            require(sample(0, 0)[3] == 0 && sample(right, 0)[3] == 0 && sample(0, bottom)[3] == 0 &&
                        sample(right, bottom)[3] == 0,
                    "all four surface corners are transparent");
            const auto glass = sample(3, bottom / 2);
            const int expectedAlpha = face == Face::Settings
                                          ? (light ? 224 : 219)
                                          : std::max(1, static_cast<int>(std::lround(255 * opacity / 100.0)));
            // The 30 DIP capsule has no straight vertical side. Skip its antialiased rim.
            const int inset = compact ? 1 : 0;
            require(std::abs(glass[3] - expectedAlpha) <= 1 && glass[3] > 0 &&
                        sample(inset, bottom / 2) == glass && sample(right - inset, bottom / 2) == glass &&
                        sample(right / 2, 0) == glass && sample(right / 2, bottom) == glass,
                    "gadget follows the slider and Settings retains its glass at all four edges");
            if (face == Face::Settings) continue;
            if (opacity == 0 || opacity == 100)
                require(glass[3] == expectedAlpha, "hit-testable transparent glass and fully opaque endpoints");
            require(surface.cards.empty() && std::ranges::none_of(surface.regions,
                                                                  [](const Region& region) {
                                                                      return region.hit.action ==
                                                                             Action::ReorderAccount;
                                                                  }),
                    "both gadget modes leave account reordering to Settings");
            for (const auto& item : surface.items) {
                if (item.mark == Mark::Box && item.ink == Ink::Glass)
                    require(item.opacity == static_cast<float>(opacity) / 100, "badge halo fades with the glass");
            }

            const auto arc = std::ranges::find(surface.items, Mark::Arc, &Item::mark);
            require(arc != surface.items.end(), "gadget contains a quota ring");
            const int arcX = static_cast<int>(2 * arc->rect.x + arc->rect.w);
            const int arcY = static_cast<int>(2 * arc->rect.y + arc->rect.h - 2 * arc->radius);
            auto stroke = opaque(quotaGradient(light, 1, true));
            std::swap(stroke[0], stroke[2]); // WIC reads BGRA.
            require(sample(arcX, arcY) == stroke, "ring retains its full color and alpha");

            const auto label = textItem(surface, L"100%").rect;
            const WICRect crop{static_cast<int>(2 * label.x), static_cast<int>(2 * label.y),
                               static_cast<int>(2 * label.w), static_cast<int>(2 * label.h)};
            std::vector<Rgba> glyphs(crop.Width * crop.Height);
            require(SUCCEEDED(bitmap->CopyPixels(&crop, crop.Width * 4, static_cast<UINT>(glyphs.size() * 4),
                                                 reinterpret_cast<BYTE*>(glyphs.data()))),
                    "read percentage glyphs");
            auto ink = opaque(textItem(surface, L"100%").rgb.value());
            std::swap(ink[0], ink[2]);
            require(std::ranges::find(glyphs, ink) != glyphs.end(), "percentage retains fully opaque ink");

            render(D2D1::ColorF(0x4080c0));
            const auto composed = sample(3, bottom / 2);
            constexpr std::array<int, 3> backdrop{0xc0, 0x80, 0x40};
            for (size_t i = 0; i < backdrop.size(); ++i)
                require(std::abs(composed[i] - glass[i] - backdrop[i] * (1 - glass[3] / 255.0)) <= 2,
                        "desktop color shows through the card according to its opacity");
        }
    }
    target->BeginDraw();
    target->Clear(D2D1::ColorF(light ? 0xeef2f8 : 0x1c1f27));
    const auto draw = renderer.draw(target.Get(), layout);
    require(SUCCEEDED(target->EndDraw()) && SUCCEEDED(draw), "draw Radial secondary ink over glass");
    auto pixel = [&](int x) {
        const auto bgra = sample(x, 40);
        require(bgra[3] == 255, "opaque preview pixel");
        return (uint32_t(bgra[2]) << 16) | (uint32_t(bgra[1]) << 8) | bgra[0];
    };
    const auto glass = pixel(116);
    require(contrast(glass, pixel(176)) >= 4.5, "composited secondary ink meets 4.5:1 on preview glass");
    for (int percent = 0; percent <= 100; ++percent)
        require(contrast(glass, quotaGradient(light, static_cast<float>(percent) / 100)) >= 4.5,
                "percentage ink meets 4.5:1 on composited preview glass");

    const auto renderSurface = [&](const Layout& settings, std::optional<uint32_t> backdrop) {
        target->BeginDraw();
        target->Clear(backdrop ? D2D1::ColorF(*backdrop) : D2D1::ColorF(0, 0.f));
        const auto drawn = renderer.draw(target.Get(), settings);
        require(SUCCEEDED(target->EndDraw()) && SUCCEEDED(drawn), "draw composited ink swatches");
        return [&](int x, int y) {
            const auto bgra = sample(x, y);
            return (uint32_t(bgra[3]) << 24) | (uint32_t(bgra[2]) << 16) | (uint32_t(bgra[1]) << 8) | bgra[0];
        };
    };
    checkTogglePillContrast(light, renderSurface);
    checkSurfaceContrast(light, renderSurface);
    checkProviderContrast(light, renderSurface);

    view.face = Face::Gadget;
    config.rows.front().quota.windows = {{"5h", 14, 3600}, {"Week", 34, 86400}};
    constexpr int width = static_cast<int>(normalCardWidth * 1.25f), height = 200, stride = width * 4;
    const auto drawCard = [&](const Layout& current) {
        target->BeginDraw();
        target->Clear(D2D1::ColorF(0, 0.f));
        const auto drawn = renderer.draw(target.Get(), current);
        require(SUCCEEDED(target->EndDraw()) && SUCCEEDED(drawn), "draw radial card at fractional DPI");
    };
    const auto pixels = [&] {
        const WICRect crop{0, 0, width, height};
        std::vector<BYTE> data(stride * height);
        require(SUCCEEDED(bitmap->CopyPixels(&crop, stride, static_cast<UINT>(data.size()), data.data())),
                "read exact radial card pixels");
        return data;
    };
    const auto idle = makeLayout(config, view);
    for (float dpi : {96.f, 120.f, 144.f, 192.f}) {
        target->SetDpi(dpi, dpi);
        drawCard(idle);
        const int y = static_cast<int>(28 * dpi / 96);
        require(sample(20, y - 1) == sample(20, y + 1) && sample(20, y) != sample(20, y - 1),
                "toolbar divider occupies exactly one device pixel");
    }
    target->SetDpi(120, 120);
    drawCard(idle);
    const auto idlePixels = pixels();
    view.setPointer({Action::Detail, 0, {}});
    auto hovered = makeLayout(config, view);
    drawCard(hovered);
    require(idlePixels == pixels(), "hover leaves every rendered card pixel unchanged at 125% scaling");

    const auto arc = std::ranges::find(hovered.items, Mark::Arc, &Item::mark);
    require(arc != hovered.items.end(), "cache churn fixture has a quota arc");
    const auto fraction = arc->fraction;
    arc->fraction = .25f;
    drawCard(hovered);
    const auto quarterPixels = pixels();
    require(quarterPixels != idlePixels, "changing quota changes rendered pixels");
    for (int i = 1; i < 512; ++i) {
        arc->fraction = static_cast<float>(i) / 512;
        drawCard(hovered);
    }
    // Path eviction must preserve the exact fractional-DPI tessellation on recreation.
    arc->fraction = .25f;
    drawCard(hovered);
    require(quarterPixels == pixels(), "recreated arc matches every reference pixel at 125% scaling");
    arc->fraction = fraction;
    drawCard(hovered);
    require(idlePixels == pixels(), "returning to the original quota reproduces the original card pixels");
}
#elif defined(__APPLE__)
void renderedMacArcs(bool light) {
    const auto scene = arcScene(light);
    const auto width = static_cast<size_t>(scene.width * 2);
    const auto pixels = renderCard(scene);
    checkArcPixels(scene, [&](int x, int y) { return pixels.at(y * width + x); });
    const auto renderSurface = [](const Layout& layout, std::optional<uint32_t> backdrop) {
        return [pixels = renderCard(layout, backdrop ? opaque(*backdrop) : Rgba{}),
                stride = static_cast<int>(std::ceil(layout.width * 2))](int x, int y) {
            const auto rgba = pixels.at(y * stride + x);
            return (uint32_t(rgba[3]) << 24) | (uint32_t(rgba[0]) << 16) | (uint32_t(rgba[1]) << 8) | rgba[2];
        };
    };
    checkTogglePillContrast(light, renderSurface);
    checkSurfaceContrast(light, renderSurface);
    checkProviderContrast(light, renderSurface);
}
#endif
#ifdef __APPLE__
constexpr float twoDigitQuotaWidth = 21, threeDigitQuotaWidth = 28, macCardExtra = 8, macSampleStripExtra = 3;
#else
constexpr float twoDigitQuotaWidth = 20, threeDigitQuotaWidth = 27, macCardExtra = 0, macSampleStripExtra = 0;
#endif

template <class Measure> void requireLayoutTextFit(Measure measure) {
    AppConfig config;
    View view;
    view.now = 1000;
    std::string overflow;
    const auto checkedLayout = [&] {
        auto layout = makeLayout(config, view);
        for (const auto& item : layout.items) {
            if (item.mark != Mark::Text || item.text.empty()) continue;
            if (item.text == L"first.middle.last@gmail.com") continue; // Intentionally ellipsized stress identity.
            const float width = measure(item);
            if (!(width > 0 && width <= item.rect.w)) {
                overflow += wideToUtf8(item.text) + " measured " + std::to_string(width) + " DIP in a " +
                            std::to_string(item.rect.w) + " DIP box\n";
            }
        }
        return layout;
    };
    for (bool compact : {false, true}) {
        config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        checkedLayout();
    }
    populatePreviewSample(config, view);
    checkedLayout();
    config.style = DisplayStyle::Normal;
    checkedLayout();
    view.refreshing = true;
    checkedLayout();
    view.refreshing = false;
    config.rows.back().quota.fetchedEpoch -= 900;
    checkedLayout();
    config.rows.back().quota.fetchedEpoch -= 1;
    checkedLayout();
    config.rows.back().quota.error = "Offline";
    checkedLayout();
    config.rows = {{{ProviderKind::Codex, {}}, {}},
                   {{ProviderKind::Antigravity, {}}, {}},
                   {{ProviderKind::Codex, {}}, {}},
                   {{ProviderKind::Claude, {}}, {}}};
    auto& codex = config.rows[0].quota;
    const auto reset = view.now + 6 * 86400 + 23 * 3600;
    codex.windows = {{"5h", 0, reset}, {"Week", 0, reset}};
    codex.savedResets = 12;
    codex.email = config.rows[1].quota.email = "first.middle.last@gmail.com";
    auto& ag = config.rows[1].quota;
    ag.windows = {
        {"Gemini 5h", 0, reset}, {"Gemini Week", 0, reset}, {"Claude 5h", 100, reset}, {"Claude Week", 0, reset}};
    config.rows[2].quota.email = "alex@example.com";
    config.rows[3].quota.email = "alex@work.dev";
    config.rows[3].quota.error = "Unavailable";
    config.style = DisplayStyle::Normal;
    auto normal = checkedLayout();
    const auto& normalValue = textItem(normal, L"100%");
    const auto& timer = textItem(normal, L"6d23h");
    require(normalValue.rect.x == 74 && normalValue.rect.w == 34 && normalValue.align == Align::Right &&
                timer.mono && timer.align == Align::Right && timer.rect.x == 128 + macCardExtra &&
                timer.rect.w == 64 && textItem(normal, L"9+").mono,
            "normal percentage, countdown and badge fit their columns");

    config.style = DisplayStyle::Compact;
    view.setPointer({Action::Detail, 0, {}});
    const auto compact = checkedLayout();
    const auto& value = textItem(compact, L"100%");
    const auto pill = std::ranges::find_if(
        compact.items, [](const Item& i) { return i.mark == Mark::Box && i.ink == Ink::Tonal; });
    const auto nextRing = std::ranges::find_if(
        compact.items, [&](const Item& i) { return i.mark == Mark::Arc && i.rect.x > value.rect.x; });
    const auto& rect = value.rect;
    require(textItem(compact, L"9+").mono && pill != compact.items.end() && nextRing != compact.items.end() &&
                rect.x > pill->rect.x && rect.x + rect.w < pill->rect.x + pill->rect.w && rect.h == 30 &&
                rect.w == threeDigitQuotaWidth && value.align == Align::Left &&
                nextRing->rect.x - (rect.x + rect.w) == 8,
            "compact 100% fits its hover pill and clears the next ring");

    config.style = DisplayStyle::Normal;
    ag.windows = {{"Gemini", 0, reset}};
    textItem(checkedLayout(), L"Gemini");
    ag.windows = {{"Claude", 0, reset}};
    textItem(checkedLayout(), L"Gemini unavailable");
    view.face = Face::Settings;
    view.signingIn = true;
    auto settings = checkedLayout();
    textItem(settings, L"Signing in to Codex…");
    textItem(settings, L"alex@example.com");
    textItem(settings, L"alex@work.dev");
    require(std::ranges::count_if(settings.items,
                                  [](const Item& item) { return item.text == L"first.middle.last"; }) == 2,
            "both providers display the shared local part");
    view.signingIn = false;
    for (bool light : {true, false}) {
        view.light = light;
        for (unsigned toggles = 0; toggles < 8; ++toggles) {
            config.alwaysOnTop = (toggles & 1) != 0;
            config.launchAtStartup = (toggles & 2) != 0;
            config.autoUpdateApp = (toggles & 4) != 0;
            const auto toggled = checkedLayout();
            const auto& startup =
                textItem(toggled, config.launchAtStartup ? L"✓ Launch at login" : L"Launch at login");
            require(toggled.hit(startup.rect.x, startup.rect.y + startup.rect.h / 2).action ==
                        Action::ToggleStartup,
                    "Launch at login identifies the startup toggle in both themes and states");
            textItem(toggled, config.alwaysOnTop ? L"✓ Always on top" : L"Always on top");
            require(std::ranges::any_of(
                        toggled.items,
                        [&](const Item& item) {
                            return item.mark == Mark::Text &&
                                   item.text == (config.autoUpdateApp ? L"✓ Auto-update" : L"Auto-update") &&
                                   toggled.hit(item.rect.x, item.rect.y + item.rect.h / 2).action ==
                                       Action::AutoUpdateApp;
                        }),
                    "footer Auto-update is distinct from System in both themes and states");
        }
    }
    const float checkSize = textItem(checkedLayout(), L"Check").size;
    view.appUpdateStatus = L"Move to Applications to update";
    require(textItem(checkedLayout(), L"Check").size == checkSize,
            "background guidance keeps the idle Check label size");
    view.updatingApp = true;
    textItem(checkedLayout(), L"Check");
    view.manualUpdateFeedback = true;
    textItem(checkedLayout(), L"Checking…");
    view.updatingApp = false;
    for (const auto& [status, label] :
         {std::pair{L"Up to date", L"✓ Up to date"}, std::pair{L"Updated · Restarting…", L"✓ Updated"},
          std::pair{L"Updated · Reopen app", L"✓ Updated"},
          std::pair{L"Run installer to update", L"Installer needed"},
          std::pair{L"Move to Applications to update", L"Installer needed"},
          std::pair{L"App check failed", L"Retry"}}) {
        view.appUpdateStatus = status;
        textItem(checkedLayout(), label);
    }
    if (!overflow.empty()) throw std::runtime_error(overflow);
}
} // namespace

void freshnessTests() {
    for (bool light : {false, true}) {
        AppConfig config;
        View view;
        populatePreviewSample(config, view);
        view.light = light;
        const auto normal = makeLayout(config, view);
        const auto& live = textItem(normal, L"Updated now");
        require(live.rect.x == 12 && live.ink == Ink::SecondaryText && !live.rgb &&
                    normal.regions[1].rect == Rect{130 + macCardExtra, 4, 20, 20} &&
                    normal.regions[2].rect == Rect{152 + macCardExtra, 4, 20, 20} &&
                    normal.regions[3].rect == Rect{174 + macCardExtra, 4, 20, 20},
                "plain freshness label and right-aligned toolbar");
        const auto warning = [&](const Layout& layout, std::wstring_view value) {
            const auto& label = textItem(layout, value);
            require(label.rgb && label.rect.x == 22 &&
                        std::ranges::any_of(layout.items,
                                            [&](const Item& i) {
                                                return i.mark == Mark::Box && i.rect == Rect{12, 11.5f, 5, 5} &&
                                                       i.rgb == label.rgb;
                                            }),
                    "warning has a matching dot and tinted text");
            if (light)
                require(contrast(0xdcdddf, *label.rgb) >= 4.5, "Light warning reads on default glass over black");
        };
        const auto stableControls = [&](const Layout& other) {
            const auto rect = other.regions.front().rect;
            return rect.x + rect.w + 8 <= other.regions.at(1).rect.x && normal.regions == other.regions;
        };
        view.refreshing = true;
        view.spin = 72;
        const auto busy = makeLayout(config, view);
        textItem(busy, L"Refreshing…");
        require(stableControls(busy), "busy label stays inside the toolbar");
        require(std::ranges::any_of(busy.items,
                                    [](const Item& i) {
                                        return i.mark == Mark::Refresh && i.angle == 72 &&
                                               i.rect.x == 130 + macCardExtra;
                                    }),
                "the Refresh button spins during sync");
        view.refreshing = false;
        auto& quota = config.rows.back().quota;
        const auto fetched = view.now;
        for (const int age : {0, 30, 240, 899, 900, 901}) {
            quota.fetchedEpoch = fetched - age;
            quota.error = "Network offline";
            const auto failed = makeLayout(config, view);
            warning(failed, L"Sync failed");
            require(std::ranges::equal(std::span(normal.regions).first(5), std::span(failed.regions).first(5)) &&
                        failed.height == normal.height + 20 && textItem(failed, L"Network offline").rect.x == 55 &&
                        formatTraySummary(config.rows, 127, view.now).starts_with(L"Sync failed"),
                    "failure is immediate and stable");
            const auto detail = freshnessDetail(config.rows, view);
            for (auto token : {L"Network offline", L"Last success", L"retry"})
                require(detail.find(token) != detail.npos,
                        "failure detail includes last success, cause and retry");
            for (bool taskbar : {false, true}) {
                config.setDisplayStyle(taskbar ? DisplayStyle::Taskbar : DisplayStyle::Compact);
                const auto strip = makeTaskbarLayout(config, view);
                require(textItem(strip, L"74%").opacity < 1 && textItem(strip, L"66%").opacity == 1 &&
                            std::ranges::any_of(
                                strip.items,
                                [&](const Item& i) {
                                    return i.mark == Mark::Box && i.rect.w == 5 &&
                                           i.rgb == (light ? 0xc81e40u : 0xf38ba8u);
                                }),
                        "failed strip has a rose dot and dims only the affected value");
                if (taskbar) {
                    const auto dot = strip.items.back().rect;
                    require(dot.x >= strip.viewport.x + strip.viewport.w - 1 && dot.x + 5 <= strip.width - 4 &&
                                dot.y == 12.5f && dot.w == 5 && dot.h == 5,
                            "resting status clears slots and rim");
                    view.hovered = true;
                    const auto expanded = makeTaskbarLayout(config, view);
                    require(strip.viewport == expanded.viewport && strip.width < expanded.width,
                            "status cannot move hover targets");
                    view.hovered = false;
                }
                quota.error.clear();
                const auto recovered = makeTaskbarLayout(config, view);
                require(recovered.regions == strip.regions &&
                            (!taskbar || recovered.width == strip.width - (age > 900 ? 0 : 6)) &&
                            (textItem(recovered, L"74%").opacity < 1) == (age > 900),
                        "stale threshold stays independent");
                quota.error = "Network offline";
            }
            config.setDisplayStyle(DisplayStyle::Normal);
            quota.error.clear();
            const auto recovered = makeLayout(config, view);
            require(recovered.height == normal.height && stableControls(recovered),
                    "stale age and recovery cannot move accounts");
            if (age == 240) textItem(recovered, L"Updated 4m");
            if (age > 900) {
                warning(recovered, L"Stale · 15m");
                view.refreshing = true;
                warning(makeLayout(config, view), L"Stale · 15m");
                view.refreshing = false;
                require(formatTraySummary(config.rows, 127, fetched).starts_with(L"Stale"),
                        "tray marks age-only staleness");
            }
        }
        quota = {};
        textItem(makeLayout(config, view), L"Loading…");
        config.style = DisplayStyle::Compact;
        textItem(makeLayout(config, view), L"…");
        quota.error = "offline";
        textItem(makeLayout(config, view), L"!");
        config.style = DisplayStyle::Normal;
        textItem(makeLayout(config, view), L"offline");
    }
}

void compactLimitTests() {
    mixedWindowTests();
    savedResetExpiryTests();
    AppConfig config;
    View view;
    populatePreviewSample(config, view);
    View touchpad;
    for (int i = 0; i < 4; ++i)
        touchpad.scrollBy(13.f, true, 104.f);
    require(touchpad.scroll == 52, "four fractional wheel events move one account");
    touchpad.scrollBy(-156.f, true, 104.f);
    require(touchpad.scroll == 0, "scroll clamps at the first account");
    const auto normal = makeLayout(config, view);
    require(normal.width == 204 + macCardExtra && normal.height == 311 && normal.cornerRadius == 14 &&
                std::ranges::count(normal.items, Mark::Hairline, &Item::mark) == 4,
            "flat glass sections");
    for (const auto& item : normal.items) {
        require(item.mark != Mark::Outline && (item.mark != Mark::Box || item.rect.w <= 15) &&
                    !item.text.starts_with(L"Low · "),
                "no inner card, pill or tier background");
        if (item.mark == Mark::Arc)
            require(item.sweep == 360 && item.rect.h == item.rect.w &&
                        ((item.rect.x == 12 && item.rect.w == 32 && item.size == 3) ||
                         (item.rect.x == 17 && item.rect.w == 22 && item.size == 2.4f)),
                    "primary and secondary rings share a center line");
        if (item.text == L"5h" || item.text == L"Wk")
            require(item.mono && item.rect.x == 55 && item.rect.w == 18, "quota labels align across all pools");
        if (item.align == Align::Right && !item.text.ends_with(L'%'))
            require(item.rect.x + item.rect.w == 192 + macCardExtra, "tier and countdown share the right rail");
    }
    require(std::ranges::count_if(normal.items,
                                  [](const Item& i) { return i.mark == Mark::Arc && i.rect.w == 32; }) == 3 &&
                std::ranges::count_if(normal.items,
                                      [](const Item& i) {
                                          return i.mark == Mark::Claude && i.rect.w == 9 && i.rect.x == 23.5f;
                                      }) == 1 &&
                textItem(normal, L"74%").rect.y < textItem(normal, L"6%").rect.y &&
                textItem(normal, L"6%").rect.x == textItem(normal, L"74%").rect.x &&
                textItem(normal, L"orbit@example.com").size == 9.5f,
            "Antigravity has one nested Claude mini-row");
    auto focusView = view;
    focusView.focus = {Action::Detail, 2, {}};
    const auto keyboard = makeLayout(config, focusView);
    const auto outline = std::ranges::find(keyboard.items, Mark::Outline, &Item::mark);
    require(outline != keyboard.items.end() &&
                outline->rect.y + outline->rect.h + outline->size / 2 <= keyboard.viewport.y + keyboard.viewport.h,
            "the last account's keyboard outline clears the bottom clip");
    auto lightView = view;
    lightView.light = true;
    const auto lightLayout = makeLayout(config, lightView);
    for (auto tier : {L"Pro", L"Max 5×", L"Ultra"}) {
        const auto& label = textItem(lightLayout, tier);
        require(label.align == Align::Right && label.rgb && contrast(0xdcdddf, *label.rgb) >= 4.5,
                "plain Light tier reads on default glass over black");
    }
    config.style = DisplayStyle::Compact;
    const auto compact = makeLayout(config, view);
    require(compact.width == 210 + macSampleStripExtra && compact.height == 30 && compact.cornerRadius == 15 &&
                compact.hit(177 + macSampleStripExtra, 15).action == Action::Refresh &&
                compact.hit(197 + macSampleStripExtra, 15).action == Action::ModeTaskbar &&
                !compact.togglesOnDoubleClick(177 + macSampleStripExtra, 15, Face::Gadget),
            "three compact slots plus two fixed controls");
    config.setDisplayStyle(DisplayStyle::Taskbar);
    const auto rest = makeTaskbarLayout(config, view);
    view.hovered = true;
    const auto expanded = makeTaskbarLayout(config, view);
    require(rest.width == 158 + macSampleStripExtra && expanded.width == 208 + macSampleStripExtra &&
                rest.height == 30 && expanded.viewport == rest.viewport &&
                expanded.hit(195 + macSampleStripExtra, 15).action == Action::ModeNormal,
            "hover adds Float and Refresh without reflow");
    for (auto strip : {&compact, &expanded}) {
        const auto& last = textItem(*strip, L"74%").rect;
        const auto divider = std::ranges::find(strip->items, Ink::Divider, &Item::ink);
        const auto& refresh = strip->regions.at(3).rect;
        const auto& mode = strip->regions.at(4).rect;
        require(divider != strip->items.end() && divider->rect.x == last.x + last.w + 6 &&
                    refresh.x == divider->rect.x + divider->rect.w + 5 && mode.x == refresh.x + refresh.w + 2 &&
                    strip->width == mode.x + mode.w + 6,
                "inline controls have balanced gaps");
    }
    const auto menu = makeMenuBarLayout(config, view);
    require(menu.width == 148 + macSampleStripExtra && menu.height == 22 && !menu.glass &&
                makeMenuBarLayout({}, view).width == 0,
            "macOS sizes each account to its limiting value");
    {
        AppConfig mixed;
        mixed.style = DisplayStyle::Taskbar;
        for (int left : {6, 9, 100, 10}) {
            auto& row = mixed.rows.emplace_back();
            row.quota.windows = {{"Week", 100. - left, 0}};
        }
        View narrow;
        narrow.maxWidth = 144; // Two one-digit slots, or just one wider value.
        narrow.hovered = true;
        const auto first = makeTaskbarLayout(mixed, narrow);
        require(first.width == 144 && textItem(first, L"9%").rect.w == 14 && first.hit(91, 15).index == 1 &&
                    first.hit(92, 15).action != Action::Detail,
                "two one-digit accounts fit exactly");
        narrow.focus = {Action::Detail, 2, {}};
        const auto focused = makeTaskbarLayout(mixed, narrow);
        require(focused.scroll == 92 && focused.hit(10, 15).index == 2 &&
                    textItem(focused, L"100%").rect.w == threeDigitQuotaWidth,
                "keyboard focus reveals the entire wider slot");
    }
    config.rows.back().quota.windows = {{"Gemini Week", 100, 0}};
    for (float width : {110.f, 160.f, 190.f}) {
        view.maxWidth = width;
        view.scroll = 9999;
        view.hovered = false;
        const auto narrow = makeTaskbarLayout(config, view);
        view.hovered = true;
        const auto over = makeTaskbarLayout(config, view);
        require(over.width <= width && narrow.viewport == over.viewport && narrow.width + 50 == over.width &&
                    narrow.scroll == over.maxScroll && narrow.hit(narrow.viewport.w - 1, 15).index == 2 &&
                    narrow.regions.at(2).rect.w == 46,
                "overflow preserves complete slots and the hover reserve");
    }
}

void geminiCompactTests() {
    AppConfig config;
    View view;
    populatePreviewSample(config, view);
    auto& ag = config.rows.back();
    const auto checkStrips = [&](std::wstring_view label, float fraction, int claude) {
        config.setDisplayStyle(DisplayStyle::Compact);
        const auto compact = makeLayout(config, view);
        config.setDisplayStyle(DisplayStyle::Taskbar);
        const auto rest = makeTaskbarLayout(config, view);
        view.hovered = true;
        const auto expanded = makeTaskbarLayout(config, view);
        view.hovered = false;
        const auto menu = makeMenuBarLayout(config, view);
        for (auto strip : {&compact, &rest, &expanded, &menu}) {
            const bool mac = strip == &menu;
            const float diameter = mac ? 16.f : 20.f;
            const auto& codex = textItem(*strip, L"66%");
            const auto& claudeAccount = textItem(*strip, L"38%");
            // Other accounts can report the same percentage as Gemini.
            const auto found = std::find_if(strip->items.rbegin(), strip->items.rend(),
                                            [&](const Item& item) { return item.text == label; });
            require(found != strip->items.rend(), "Gemini strip label");
            const auto& value = *found;
            const float x = claudeAccount.rect.x + claudeAccount.rect.w + 8;
            const float y = (strip->height - diameter) / 2;
            require(claudeAccount.rect.x == codex.rect.x + codex.rect.w + 8 + diameter + 4 &&
                        value.rect.x == x + diameter + 4 && value.align == Align::Left &&
                        value.rect.w == (label == L"100%"   ? threeDigitQuotaWidth
                                         : label.size() < 3 ? 14
                                                            : twoDigitQuotaWidth),
                    "the displayed primary determines strip spacing and digit width");
            require(
                std::ranges::count(strip->items, Mark::Antigravity, &Item::mark) == 1 &&
                    std::ranges::count(strip->items, Mark::Arc, &Item::mark) == (label == L"!" ? 2 : 3) &&
                    std::ranges::count_if(strip->items, [](const Item& i) { return i.text.ends_with(L'%'); }) ==
                        (label == L"!" ? 2 : 3),
                "only primary quotas have percentages and arcs");
            if (label != L"!") {
#ifdef __APPLE__
                require(macTextWidth(value) <= value.rect.w, "Core Text fits every percentage without truncation");
#endif
                const auto gradient = quotaGradient(view.light, fraction);
                const auto expected = view.light ? colors::scaleRgbSevenEighths(gradient) : gradient;
                require(value.rgb == expected && value.mono && value.size == 11 && value.bold &&
                            std::ranges::any_of(strip->items,
                                                [&](const Item& i) {
                                                    return i.mark == Mark::Arc && i.size == (mac ? 2.f : 2.2f) &&
                                                           i.fraction == fraction &&
                                                           i.rect == Rect{x, y, diameter, diameter};
                                                }),
                        "Gemini drives the Antigravity ring and percentage color");
            }
            const auto dot = std::ranges::find_if(
                strip->items, [](const Item& i) { return i.mark == Mark::Box && i.rect.w == 5 && i.rect.h == 5; });
            require((dot != strip->items.end()) == (claude <= 20),
                    "Claude warning includes 20% and clears at 21%");
            if (dot != strip->items.end()) {
                require(dot->rect == Rect{x + diameter - 5, y, 5, 5} &&
                            dot->rgb == quotaGradient(view.light, claude / 100.f) &&
                            std::ranges::any_of(strip->items,
                                                [&](const Item& i) {
                                                    return i.mark == Mark::Box &&
                                                           i.rect == Rect{dot->rect.x - 1, y - 1, 7, 7} &&
                                                           i.ink ==
                                                               (view.light ? Ink::LightTaskbar : Ink::DarkTaskbar);
                                                }),
                        "the low Claude dot has a contrasting halo on the top-right edge");
            }
        }
    };
    for (bool light : {false, true}) {
        view.light = light;
        checkStrips(L"74%", .74f, 6);
        view.barFlyout = true;
        const auto flyout = makeLayout(config, view);
        for (auto label : {L"92%", L"74%", L"17%", L"6%"})
            textItem(flyout, label);
        view.barFlyout = false;
    }
    ag.quota.windows = {{"Gemini 5h", 8, 0}, {"Gemini Week", 26, 0}, {"Claude Week", 79, 0}};
    checkStrips(L"74%", .74f, 21);
    ag.quota.windows.back().usedPercent = 100. - 20.4;
    checkStrips(L"74%", .74f, 20);
    ag.quota.windows.back().usedPercent = 100. - 20.5;
    checkStrips(L"74%", .74f, 21);
    ag.quota.windows = {{"Gemini Week", 26, 0}, {"Gemini 5h", 94, 0}, {"Claude Week", 80, 0}};
    checkStrips(L"6%", .06f, 20);
    for (int left : {0, 19, 20, 21, 100}) {
        ag.quota.windows = {{"Gemini Week", 0, 0}, {"Claude/GPT 5h", 100. - left, 0}, {"Gemini 5h", 0, 0}};
        checkStrips(L"100%", 1.f, left);
    }
    for (int percent = 0; percent <= 100; ++percent) {
        ag.quota.windows = {{"Claude Week", 100, 0}, {"Gemini 5h", 100. - percent, 0}, {"Gemini Week", 0, 0}};
        for (int order = 0; order < 2; ++order) {
            checkStrips(std::to_wstring(percent) + L"%", percent / 100.f, 0);
            std::ranges::reverse(ag.quota.windows);
        }
    }
    ag.quota.windows = {{"Claude Week", 100, 0}};
    checkStrips(L"!", 0, 0);
    view.barFlyout = true;
    const auto missing = makeLayout(config, view);
    textItem(missing, L"Gemini unavailable");
    textItem(missing, L"0%");
}

void radialLayoutTests() {
#ifdef _WIN32
    {
        const auto graphics = GraphicsContext::acquire();
        requireLayoutTextFit([&](const Item& item) { return graphics->measureText(item).width; });
    }
#elif defined(__APPLE__)
    requireLayoutTextFit(macTextWidth);
#endif
    constexpr std::array positions{0.f, .2f, .42f, .68f, 1.f};
    constexpr std::array<uint32_t, 5> dark{0xf38ba8, 0xfab387, 0xf9e2af, 0xaee4a2, 0x94e3ae};
    constexpr std::array<uint32_t, 5> light{0xc81e40, 0xbd3c18, 0xb45309, 0x27753b, 0x047857};
    for (bool theme : {false, true}) {
        const auto& colors = theme ? light : dark;
        for (size_t i = 0; i < colors.size(); ++i) {
            require(quotaGradient(theme, positions[i]) == colors[i], "specified gradient stop color");
            if (i == 0) continue;
            const auto midpoint = quotaGradient(theme, (positions[i] + positions[i - 1]) / 2);
            for (int shift : {16, 8, 0}) {
                const int channel = (midpoint >> shift) & 255;
                const int sum = ((colors[i - 1] >> shift) & 255) + ((colors[i] >> shift) & 255);
                require(std::abs(2 * channel - sum) <= 1, "continuous interpolation between gradient stops");
            }
        }
#ifdef _WIN32
        renderedInkContrast(theme);
#elif defined(__APPLE__)
        renderedMacArcs(theme);
#endif
    }
}

} // namespace qg::test
