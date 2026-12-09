#include "Test.h"
#include "ui/Layout.h"
#include "Preview.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace qg::test {

namespace {
const Item& textItem(const Layout& layout, std::wstring_view value) {
    auto it = std::ranges::find_if(layout.items,
                           [&](const Item& e) { return e.mark == Mark::Text && e.text == value; });
    if (it == layout.items.end()) throw std::runtime_error("missing Radial text");
    return *it;
}

void checkClaudeGauge(const Layout& layout, float subTop, std::initializer_list<float> fractions) {
    const bool dual = fractions.size() == 2;
    const float subBottom = subTop + (dual ? 38 : 32);
    const Rect gauge{14, subTop + (dual ? 3 : 0), 32, 32};
    auto fraction = fractions.begin();
    int icons = 0;
    for (const auto& item : layout.items) {
        if (item.mark == Mark::Arc && item.rect.w == 38)
            require(item.rect.x + item.rect.w / 2 == gauge.x + gauge.w / 2,
                    "primary and Claude gauges share the same horizontal center");
        if (item.rect.y < subTop || item.rect.y >= subBottom) continue;
        require(item.text != L"Claude", "no standalone Claude label in the sub-row");
        require(item.mark != Mark::Box && item.mark != Mark::Refresh, "no rail, badge or spinner in the Claude sub-row");
        if (item.mark == Mark::Claude) {
            ++icons;
            require(item.rect == Rect{23, gauge.y + 9, 14, 14} && item.clipped,
                    "Claude artwork is centered in the mini-gauge");
        } else if (item.mark == Mark::Arc) {
            const bool top = fraction == fractions.begin();
            require(fraction != fractions.end() && item.rect == gauge && item.size == 3.5f && item.radius == 14.25f &&
                        item.angle == (dual ? (top ? -140 : 190) : -90) &&
                        item.sweep == (dual ? (top ? 100 : -200) : 360) && item.clipped &&
                        std::abs(item.fraction - *fraction) < .0001f,
                    "Claude mini-arcs match the primary arc angles and show their own pool's remaining quota");
            ++fraction;
        }
    }
    require(fraction == fractions.end() && icons == 1, "Claude sub-row has the expected arcs and one icon");
}

Layout arcScene(bool light) {
    AppConfig config;
    config.rows = {{{ProviderKind::Codex, {}}, {}}, {{ProviderKind::Antigravity, {}}, {}},
                   {{ProviderKind::Claude, {}}, {}}, {{ProviderKind::Codex, {}}, {}},
                   {{ProviderKind::Claude, {}}, {}}, {{ProviderKind::Antigravity, {}}, {}}};
    config.rows[0].quota.windows = {{"Week", 0, 0}};
    config.rows[1].quota.windows = {{"Gemini 5h", 58, 0}, {"Gemini Wk", 90, 0}, {"Claude Wk", 16, 0}};
    config.rows[2].quota.windows = {{"5h", 100, 0}, {"Week", 99.95, 0}};
    config.rows[3].quota.windows = {{"5h", 0, 0}, {"Week", 0, 0}};
    config.rows[4].quota.windows = {{"Week", 100, 0}};
    config.rows[5].quota.windows = {{"Gemini Week", 40, 0}};
    View view;
    view.light = light;
    auto scene = makeLayout(config, view);
    scene.glass = false;
    std::erase_if(scene.items, [](const Item& item) { return item.mark != Mark::Arc; });
    require(scene.items.size() == 10, "render full, empty and partial single rings, a mini-ring and three split gauges");
    return scene;
}

using Rgba = std::array<uint8_t, 4>;

Rgba opaque(uint32_t rgb) {
    return {static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb), 255};
}

template<class Sample>
void checkArcPixels(const Layout& scene, Sample sample) {
    const Rgba track = scene.light ? Rgba{2, 3, 5, 31} : Rgba{84, 84, 99, 255}; // Premultiplied.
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
            check(arc, start + sweep * fraction * t, color, "arc start, midpoint and tip must all use the pool health color");
        if (fraction < 1)
            check(arc, start + sweep * (1 + fraction) / 2, track, "unspent arc length exposes the recessed track");
    };
    for (double angle : {-90.0, 0.0, 90.0, 180.0}) {
        check(scene.items[0], angle, opaque(quotaGradient(scene.light, 1.f, true)),
              "full quota paints the active ellipse at every cardinal point");
        check(scene.items[8], angle, track, "zero quota paints the recessed ellipse at every cardinal point");
    }
    active(scene.items[9], -90, 360, .60f);
    check(scene.items[9], -100, track, "the track precedes the 12 o'clock start");
    check(scene.items[9], 116, opaque(quotaGradient(scene.light, .60f, true)),
          "the active arc extends past the bottom toward its 126-degree tip");
    check(scene.items[9], 136, track, "the track follows the 126-degree tip");
    active(scene.items[1], -140, 100, .42f);
    active(scene.items[2], 190, -200, .10f);
    active(scene.items[3], -90, 360, .84f);
    for (double angle : {-140.0, -90.0, -40.0})
        check(scene.items[4], angle, track, "zero quota leaves only the recessed track, including its start");
    active(scene.items[5], 190, -200, .0005f);
    check(scene.items[5], 192, opaque(quotaGradient(scene.light, .0005f, true)),
          "a sub-degree active arc has a visible rounded cap behind its start");
    active(scene.items[6], -140, 100, 1.f);
    active(scene.items[7], 190, -200, 1.f);
    for (size_t top : {1, 4, 6})
        for (double angle : {-155.0, -25.0})
            check(scene.items[top], angle, {}, "both 30-degree breaks between window arcs are transparent");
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

template<class Render>
void checkTogglePillContrast(bool light, Render render) {
    AppConfig config;
    config.alwaysOnTop = config.launchAtStartup = config.autoUpdateApp = true;
    View view;
    view.face = Face::Settings;
    view.light = light;
    constexpr std::array targets{Hit{Action::AlwaysOnTop, -1, {}}, Hit{Action::ToggleStartup, -1, {}},
                                 Hit{Action::AutoUpdateApp, -1, {}}};
    constexpr std::array labels{L"✓ Always on top", L"✓ Launch at login", L"✓ Auto"};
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
    PreviewBitmap image(320, std::max(400.f, arcs.height), 192);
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
    auto sample = [&](int x, int y) {
        const WICRect rect{x, y, 1, 1};
        std::array<BYTE, 4> bgra{};
        require(SUCCEEDED(bitmap->CopyPixels(&rect, 4, 4, bgra.data())), "read rendered alpha and ink");
        return bgra;
    };
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0.f));
    const auto arcsDrawn = renderer.draw(target.Get(), arcs);
    require(SUCCEEDED(target->EndDraw()) && SUCCEEDED(arcsDrawn), "draw Direct2D gauge arcs to the 192-DPI bitmap");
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
        config.compact = compact;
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
            require(std::abs(glass[3] - expectedAlpha) <= 1 && glass[3] > 0 &&
                        sample(0, bottom / 2) == glass && sample(right, bottom / 2) == glass &&
                        sample(right / 2, 0) == glass && sample(right / 2, bottom) == glass,
                    "gadget follows the slider and Settings retains its glass at all four edges");
            if (face == Face::Settings) continue;
            if (opacity == 0 || opacity == 100)
                require(glass[3] == expectedAlpha, "hit-testable transparent glass and fully opaque endpoints");
            require(surface.cards.empty() && std::ranges::none_of(surface.regions, [](const Region& region) {
                        return region.hit.action == Action::ReorderAccount;
                    }), "both gadget modes leave account reordering to Settings");
            for (const auto& item : surface.items) {
                if (item.mark == Mark::Box && item.ink == Ink::Glass)
                    require(item.opacity == static_cast<float>(opacity) / 100, "badge halo fades with the glass");
                if (item.ink == Ink::Divider)
                    require(item.opacity == std::min(1.f, static_cast<float>(opacity) / 50),
                            "row dividers fade below 50 percent");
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
                                                 reinterpret_cast<BYTE*>(glyphs.data()))), "read percentage glyphs");
            auto ink = opaque(quotaGradient(light, 1));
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
    for (int p = 0; p <= 100; ++p)
        require(contrast(glass, quotaGradient(light, static_cast<float>(p) / 100)) >= 4.5,
                "percentage ink meets 4.5:1 on composited preview glass");

    checkTogglePillContrast(light, [&](const Layout& settings, uint32_t backdrop) {
        target->BeginDraw();
        target->Clear(D2D1::ColorF(backdrop));
        const auto drawn = renderer.draw(target.Get(), settings);
        require(SUCCEEDED(target->EndDraw()) && SUCCEEDED(drawn), "draw active Settings pills");
        return [&](int x, int y) {
            const auto bgra = sample(x, y);
            return (uint32_t(bgra[2]) << 16) | (uint32_t(bgra[1]) << 8) | bgra[0];
        };
    });

    view.face = Face::Gadget;
    config.rows.front().quota.windows = {{"5h", 14, 3600}, {"Week", 34, 86400}};
    constexpr int width = static_cast<int>(normalCardWidth * 1.25f), height = 200, stride = width * 4;
    target->SetDpi(120, 120);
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
    drawCard(makeLayout(config, view));
    const auto idlePixels = pixels();
    view.setPointer({Action::Detail, 0});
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
    // Revisit both geometries after several cache flushes.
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
    checkTogglePillContrast(light, [](const Layout& layout, uint32_t backdrop) {
        return [pixels = renderCard(layout, opaque(backdrop)), stride = static_cast<int>(layout.width * 2)](int x, int y) {
            const auto rgba = pixels.at(y * stride + x);
            return (uint32_t(rgba[0]) << 16) | (uint32_t(rgba[1]) << 8) | rgba[2];
        };
    });
}
#endif
template<class Measure>
void requireLayoutTextFit(Measure measure) {
    AppConfig cfg;
    View view;
    view.now = 1000;
    std::string overflow;
    const auto checkedLayout = [&] {
        auto layout = makeLayout(cfg, view);
        for (const auto& item : layout.items) {
            if (item.mark != Mark::Text || item.text.empty()) continue;
            const float width = measure(item);
            if (!(width > 0 && width <= item.rect.w)) {
                overflow += wideToUtf8(item.text) + " measured " + std::to_string(width) +
                            " DIP in a " + std::to_string(item.rect.w) + " DIP box\n";
            }
        }
        return layout;
    };
    for (bool compact : {false, true}) {
        cfg.compact = compact;
        checkedLayout();
    }
    cfg.rows = {{{ProviderKind::Codex, {}}, {}}, {{ProviderKind::Antigravity, {}}, {}},
                {{ProviderKind::Codex, {}}, {}}, {{ProviderKind::Claude, {}}, {}}};
    auto& codex = cfg.rows[0].quota;
    const auto reset = view.now + 6 * 86400 + 23 * 3600;
    codex.windows = {{"5h", 0, reset}, {"Week", 0, reset}};
    codex.savedResets = 12;
    codex.email = cfg.rows[1].quota.email = "first.middle.last@gmail.com";
    auto& ag = cfg.rows[1].quota;
    ag.windows = {{"Gemini 5h", 0, reset}, {"Gemini Week", 0, reset}, {"Claude 5h", 100, reset},
                  {"Claude Week", 0, reset}};
    cfg.rows[2].quota.email = "alex@example.com";
    cfg.rows[3].quota.email = "alex@work.dev";
    cfg.rows[3].quota.error = "Unavailable";
    cfg.compact = false;
    auto normal = checkedLayout();
    const auto& normalValue = textItem(normal, L"100%");
    require(normalValue.rect.x == 76 && normalValue.rect.w == 42 &&
                normalValue.rect.x + normalValue.rect.w < textItem(normal, L"6d23h").rect.x &&
                textItem(normal, L"9+").mono, "normal percentage, countdown and badge fit their columns");

    cfg.compact = true;
    view.hoveredRow = 0;
    const auto compact = checkedLayout();
    const auto& value = textItem(compact, L"100%");
    const auto pill = std::ranges::find_if(compact.items,
                                   [](const Item& i) { return i.mark == Mark::Box && i.ink == Ink::Tonal; });
    const auto nextRing = std::ranges::find_if(compact.items, [&](const Item& i) {
        return i.mark == Mark::Arc && i.rect.x > value.rect.x;
    });
    const auto& r = value.rect;
    const float compactWidth = measure(value);
    if (r.w - compactWidth < 4)
        overflow += "Compact 100% measured " + std::to_string(compactWidth) +
                    " DIP and needs four additional DIPs inside the value box\n";
    require(textItem(compact, L"9+").mono && pill != compact.items.end() && nextRing != compact.items.end() &&
                r.x > pill->rect.x && r.x + r.w < pill->rect.x + pill->rect.w &&
                r.y > pill->rect.y && r.y + r.h < pill->rect.y + pill->rect.h && nextRing->rect.x - (r.x + r.w) >= 6,
            "compact 100% fits its hover pill and clears the next ring");

    cfg.compact = false;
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
            cfg.alwaysOnTop = (toggles & 1) != 0;
            cfg.launchAtStartup = (toggles & 2) != 0;
            cfg.autoUpdateApp = (toggles & 4) != 0;
            const auto toggled = checkedLayout();
            const auto& startup = textItem(toggled, cfg.launchAtStartup ? L"✓ Launch at login" : L"Launch at login");
            require(toggled.hit(startup.rect.x, startup.rect.y + startup.rect.h / 2).action == Action::ToggleStartup,
                    "Launch at login identifies the startup toggle in both themes and states");
            textItem(toggled, cfg.alwaysOnTop ? L"✓ Always on top" : L"Always on top");
            require(std::ranges::any_of(toggled.items, [&](const Item& item) {
                return item.mark == Mark::Text && item.text == (cfg.autoUpdateApp ? L"✓ Auto" : L"Auto") &&
                       toggled.hit(item.rect.x, item.rect.y + item.rect.h / 2).action == Action::AutoUpdateApp;
            }), "footer Auto is distinct from theme Auto in both themes and states");
        }
    }
    const float checkSize = textItem(checkedLayout(), L"Check").size;
    view.appUpdateStatus = L"Move to Applications to update";
    require(textItem(checkedLayout(), L"Check").size == checkSize, "background guidance keeps the idle Check label size");
    view.updatingApp = true;
    textItem(checkedLayout(), L"Check");
    view.manualUpdateFeedback = true;
    textItem(checkedLayout(), L"Checking…");
    view.updatingApp = false;
    for (const auto& [status, label] : {std::pair{L"Up to date", L"✓ Up to date"},
                                       std::pair{L"Updated · Restarting…", L"Updated · Restarting…"},
                                       std::pair{L"Updated · Reopen app", L"✓ Updated"},
                                       std::pair{L"Run installer to update", L"Run installer to update"},
                                       std::pair{L"Move to Applications to update", L"Move to Applications to update"},
                                       std::pair{L"App check failed", L"Retry"}}) {
        view.appUpdateStatus = status;
        textItem(checkedLayout(), label);
    }
    if (!overflow.empty()) throw std::runtime_error(overflow);
}
} // namespace

void radialLayoutTests() {
#ifdef _WIN32
    {
        Renderer renderer;
        requireLayoutTextFit([&](const Item& item) { return renderer.measureText(item).width; });
    }
#elif defined(__APPLE__)
    requireLayoutTextFit(macTextWidth);
#endif
    const int64_t now = 1000;
    AppConfig cfg;
    cfg.rows = {{{ProviderKind::Claude, {}}, {}},
                {{ProviderKind::Codex, {}}, {}},
                {{ProviderKind::Antigravity, {}}, {}},
                {{ProviderKind::Codex, {}}, {}}};
    for (auto& row : cfg.rows) row.quota.fetchedEpoch = now;
    cfg.rows[0].quota.tier = "Max";
    cfg.rows[0].quota.windows = {{"Week", 62, now + 6 * 86400 + 23 * 3600}, {"5h", 14, now + 4 * 3600 + 48 * 60}};
    cfg.rows[1].quota.error = "Sign in to see quota";
    cfg.rows[2].quota.windows = {{"Claude/GPT Week", 12, now + 86400},
                                 {"Gemini Week", 0, now + 42 * 60},
                                 {"Claude/GPT 5h", 99, now + 42},
                                 {"Gemini 5h", 26, now + 90 * 60}};
    cfg.rows[3].quota.email = "second@example.test";
    cfg.rows[3].quota.windows = {{"5h", 100, now + 30}};
    View view;
    view.now = now;
    const auto layout = makeLayout(cfg, view);
    require(layout.width == normalCardWidth && layout.cornerRadius == 16 && layout.cards.empty(),
            "the normal stack has a narrow frameless surface");
    std::vector<Item> arcs, icons, dividers;
    for (const auto& e : layout.items) {
        if (e.mark == Mark::Arc && e.rect.w == 38) arcs.push_back(e);
        if ((e.mark == Mark::Claude || e.mark == Mark::Codex || e.mark == Mark::Antigravity) && e.rect.w == 16)
            icons.push_back(e);
        if (e.ink == Ink::Divider) dividers.push_back(e);
        require(e.mark != Mark::Gear && e.mark != Mark::Refresh && e.mark != Mark::Collapse,
                "radial at rest is chrome-free");
    }
    require(icons.size() == 4 && icons[0].mark == Mark::Claude && icons[1].mark == Mark::Codex &&
                icons[2].mark == Mark::Antigravity && icons[3].mark == Mark::Codex,
            "every configured provider appears in order");
    require(arcs.size() == 5 && arcs[4].angle == -90 && arcs[4].sweep == 360,
            "the single window fills a circle starting at 12 o'clock");
    for (size_t top : {0, 2})
        require(arcs[top].angle == -140 && arcs[top].sweep == 100 &&
                    arcs[top + 1].angle == 190 && arcs[top + 1].sweep == -200,
                "dual windows have centered 100-degree top and 200-degree bottom arcs");
    constexpr std::array<size_t, 5> iconIndices{0, 0, 2, 2, 3};
    for (size_t i = 0; i < arcs.size(); ++i) {
        const auto& arc = arcs[i];
        const auto& icon = icons[iconIndices[i]];
        require(arc.radius == 17 && arc.size == 4 && arc.rect.w == 38 && arc.rect.h == 38 && icon.rect.w == 16 &&
                    icon.rect.h == 16 && icon.rect.x == arc.rect.x + 11 && icon.rect.y == arc.rect.y + 11,
                "centered provider artwork and gauge geometry");
    }
    require(std::abs(arcs[0].fraction - .86f) < .0001f && std::abs(arcs[1].fraction - .38f) < .0001f &&
                std::abs(arcs[2].fraction - .74f) < .0001f && arcs[3].fraction == 1 && arcs[4].fraction == 0,
            "both dual gauges show 5h remaining on top and weekly remaining below");
    require(dividers.size() == 3 &&
                std::ranges::all_of(dividers,
                            [](const Item& i) { return i.mark == Mark::Box && i.rect.h == 1; }),
            "one hairline between adjacent accounts");
    require(textItem(layout, L"Claude").rect.y == 12 && layout.height - arcs.back().rect.y - 38 == 12,
            "normal view has symmetric idle padding");
    const auto labelX = [&](float y, std::wstring_view label) {
        for (const auto& item : layout.items)
            if (item.text == label && item.rect.y == y) return item.rect.x;
        return -1.0f;
    };
    const float agTop = arcs[2].rect.y;
    const float subTop = agTop + 42;
    checkClaudeGauge(layout, subTop, {.01f, .88f});
    require(arcs.back().rect.y == subTop + 38 + 11 + 32, "next ring clears the Claude sub-row, divider, header and email");
    const auto first5h = labelX(textItem(layout, L"86%").rect.y, L"5h");
    require(first5h >= 0 && first5h == labelX(textItem(layout, L"74%").rect.y, L"5h") &&
                first5h == labelX(textItem(layout, L"100%").rect.y, L"Wk") &&
                first5h == labelX(textItem(layout, L"1%").rect.y, L"5h") &&
                first5h == labelX(textItem(layout, L"88%").rect.y, L"Wk"),
            "primary and Claude columns share a grid");
    const auto& longReset = textItem(layout, L"6d23h");
    const auto& week = textItem(layout, L"38%");
    const auto& lastPercent = textItem(layout, L"0%");
    require(longReset.mono && longReset.align == Align::Right && longReset.rect.w >= 35 && week.bold &&
                week.mono && week.rect.y == longReset.rect.y && week.rect.x + week.rect.w < longReset.rect.x &&
                std::ranges::any_of(layout.items,
                    [&](const Item& item) {
                        return item.text == L"<1m" && item.rect.y == lastPercent.rect.y &&
                               item.rect.x == longReset.rect.x;
                    }),
            "right-aligned metrics include full countdowns");
    require(textItem(layout, L"Quota unavailable").ink == Ink::SecondaryText &&
                textItem(layout, L"1%").rect.y == subTop &&
                textItem(layout, L"1%").rect.x == textItem(layout, L"100%").rect.x &&
                textItem(layout, L"88%").rect.y == subTop + 19,
            "provider error and both secondary pool windows");
    require(textItem(layout, L"Max").align == Align::Center &&
                textItem(layout, L"second@example.test").ink == Ink::SecondaryText,
            "Normal shows the tier and email without a hover");
    auto lastTip = layout.hit(27, icons.back().rect.y + 8);
    require(lastTip.action == Action::Detail && lastTip.index == 3, "hit targets the last normal account");
    for (size_t i = 0; i < dividers.size(); ++i) {
        const float split = dividers[i].rect.y + .5f;
        const auto before = layout.hit(27, split - .25f), at = layout.hit(27, split);
        require(before.action == Action::Detail && before.index == static_cast<int>(i) &&
                    at.action == Action::Detail && at.index == static_cast<int>(i + 1),
                "divider midpoint joins adjacent account detail regions without gaps");
    }
    auto sample = cfg.rows[2];
    sample.quota.tier = "Ultra";
    sample.quota.email = "orbit@example.test";
    for (bool light : {false, true}) {
        View state;
        state.light = light;
        state.now = now;
        const auto hover = makeAccountHoverLayout(sample, state);
        const auto& provider = textItem(hover, L"Antigravity");
        const auto& tier = textItem(hover, L"Ultra");
        const auto& email = textItem(hover, L"orbit@example.test");
        require(hover.width == normalCardWidth && hover.glass && hover.glassOpacity == 1.f && hover.cornerRadius == 14 &&
                    provider.bold && provider.rect.x + provider.rect.w <= tier.rect.x - 6 &&
                    tier.bold && tier.align == Align::Center && tier.rgb == (light ? 0x1d4ed8u : 0x93c5fdu) &&
                    email.rect.y == provider.rect.y + 16 && email.ink == Ink::SecondaryText,
                "rich hover shows the provider, tier and email above the gauge");
        require(std::ranges::any_of(hover.items, [&](const Item& item) {
                    return item.mark == Mark::Box && item.rect == tier.rect && item.radius == 7.5f &&
                           item.rgb == (light ? 0x2563ebu : 0x93c5fdu) && item.opacity == (light ? .12f : .16f);
                }), "tier text sits on the provider-tinted pill in both themes");
        require(std::ranges::count(hover.items, Mark::Arc, &Item::mark) == 4 &&
                    std::ranges::count(hover.items, Mark::Claude, &Item::mark) == 1 &&
                    std::ranges::none_of(hover.items, [&](const Item& i) {
                        return i.clipped || i.rect.y + i.rect.h > hover.height || i.text.starts_with(L"Cached");
                    }), "fresh single-account preview fits both pools without clipping or stale text");
        state.now += 1800;
        require(textItem(makeAccountHoverLayout(sample, state), L"Cached · 30m ago").size == 9.5f,
                "stale preview identifies the cache age");
    }
    textItem(makeAccountHoverLayout(cfg.rows[lastTip.index], view), L"second@example.test");
    const auto agTip = makeAccountHoverLayout(cfg.rows[2], view);
    require(textItem(agTip, L"74%").rect.y < textItem(agTip, L"100%").rect.y &&
                textItem(agTip, L"100%").rect.y < textItem(agTip, L"1%").rect.y &&
                textItem(agTip, L"1%").rect.y < textItem(agTip, L"88%").rect.y,
            "account hover groups both Antigravity periods by pool");
    view.hovered = true;
    const auto hovered = makeLayout(cfg, view);
    require(hovered.width == layout.width && hovered.height == layout.height &&
                hovered.items.size() == layout.items.size() && hovered.regions.size() == layout.regions.size(),
            "hover leaves the normal card dimensions and content unchanged");
    require(layout.regions == hovered.regions, "every account hit region is identical during hover");
    require(hovered.hit(96, 8).action == Action::Surface &&
                hovered.togglesOnDoubleClick(27, icons.back().rect.y + 8, view.face) &&
                layout.togglesOnDoubleClick(135, 15, view.face) &&
                !layout.togglesOnDoubleClick(normalCardWidth, 15, view.face),
            "double-click anywhere on the normal body toggles compact mode");
    const Hit agDetail{Action::Detail, 2, {}};
    auto pointerView = view;
    pointerView.setPointer(layout.hit(30, subTop + 19));
    const auto agHovered = makeLayout(cfg, pointerView);
    require(std::ranges::count(agHovered.items, Ink::Tonal, &Item::ink) == 0 &&
                std::ranges::count(agHovered.regions, agDetail, &Region::hit) == 1 &&
                agHovered.hit(30, agTop + 19) == agDetail && agHovered.hit(30, subTop - 2) == agDetail &&
                agHovered.hit(30, subTop + 37.75f) == agDetail && agHovered.regions == layout.regions,
            "Gemini and Claude share one detail region without a hover highlight");
    view.maxHeight = 100;
    view.scroll = 9999;
    const auto scrolled = makeLayout(cfg, view);
    view.hovered = false;
    const auto idleScrolled = makeLayout(cfg, view);
    require(scrolled.height == 100 && scrolled.height == idleScrolled.height &&
                scrolled.scroll == idleScrolled.scroll && scrolled.scroll == scrolled.maxScroll &&
                scrolled.hit(27, 77).index == 3 && idleScrolled.hit(27, 77).index == 3,
            "long account lists keep the same viewport and hits during hover");

    cfg.compact = true;
    view.scroll = 0;
    view.hovered = false;
    view.spin = 72;
    const auto compact = makeLayout(cfg, view);
    require(compact.height == 40 && compact.cornerRadius == 20 && compact.maxScroll == 0 && compact.cards.empty(),
            "compact is a single frameless capsule with no reorder slots");
    std::vector<Item> microArcs, microIcons;
    for (const auto& item : compact.items) {
        if (item.mark == Mark::Arc) microArcs.push_back(item);
        if (item.mark == Mark::Claude || item.mark == Mark::Codex || item.mark == Mark::Antigravity)
            microIcons.push_back(item);
    }
    require(microArcs.size() == arcs.size() && microIcons.size() == icons.size(),
            "Compact shows only the same primary providers and windows as Normal");
    for (size_t i = 0; i < microArcs.size(); ++i) {
        const auto& arc = microArcs[i];
        const auto& icon = microIcons[iconIndices[i]];
        require(arc.rect.w == 26 && arc.rect.h == 26 && arc.size == 2.8f && arc.radius == 11.6f &&
                    arc.angle == arcs[i].angle && arc.sweep == arcs[i].sweep &&
                    arc.fraction == arcs[i].fraction && icon.rect.w == 13 && icon.rect.h == 13 &&
                    icon.rect.x == arc.rect.x + 6.5f && icon.rect.y == arc.rect.y + 6.5f,
                "micro-rings retain their arcs, fractions and centered provider art");
    }
    for (size_t i = 0; i < microIcons.size(); ++i) {
        const auto& icon = microIcons[i];
        const auto itemTip = compact.hit(icon.rect.x + 6, 21);
        require(icon.rect.y == microIcons.front().rect.y && (i == 0 || icon.rect.x > microIcons[i - 1].rect.x) &&
                    itemTip.index == static_cast<int>(i) &&
                    itemTip.index == layout.hit(27, icons[i].rect.y + 8).index,
                "compact items flow horizontally and reuse complete account tooltips");
    }
    const auto& compactWeek = textItem(compact, L"38%");
    const auto& gemini = textItem(compact, L"74%");
    require(gemini.rect.x == microArcs[2].rect.x + 29 && gemini.rect.y == 5 && gemini.rect.w == 36 &&
                gemini.rect.h == 30 && gemini.size == 12 && gemini.bold && gemini.mono && gemini.align == Align::Left &&
                gemini.rgb == quotaGradient(view.light, .74f) &&
                std::ranges::count_if(compact.items, [&](const Item& item) {
                    return item.mark == Mark::Text && item.rect.x == gemini.rect.x;
                }) == 1,
            "Compact Antigravity shows one centered 12-point bold mono Gemini bottleneck percentage");
    require(compactWeek.rect.x == microArcs.front().rect.x + 29 && compactWeek.bold && compactWeek.mono &&
                compactWeek.rgb == week.rgb && textItem(compact, L"0%").rgb == lastPercent.rgb &&
                textItem(compact, L"—").ink == Ink::SecondaryText &&
                std::ranges::none_of(compact.items,
                             [](const Item& item) {
                                 return item.text == L"86%" || item.text == L"100%" || item.text == L"1%" ||
                                        item.text == L"88%" || item.mark == Mark::Gear;
                             }),
            "compact shows the lower primary percentage, a single window, or a dash");
    AppConfig warningCfg;
    warningCfg.compact = true;
    warningCfg.rows = cfg.rows;
    auto& pools = warningCfg.rows[2].quota.windows;
    pools[1].usedPercent = pools[3].usedPercent; // Tied Gemini windows have the same displayed percent and ink.
    pools[0].usedPercent = 79;
    const Rect dot{microArcs[2].rect.x + 20.5f, 6.5f, 6, 6}, halo{dot.x - 1.5f, 5, 9, 9};
    warningCfg.rows[2].quota.savedResets = 2;
    const Rect badge{microArcs[2].rect.x + 15.5f, 23, 12, 12};
    for (int remaining : {1, 20, 21}) {
        pools[2].usedPercent = 100 - remaining;
        const auto pill = makeLayout(warningCfg, view);
        const auto fill = std::ranges::find(pill.items, dot, &Item::rect);
        const auto cutout = std::ranges::find(pill.items, halo, &Item::rect);
        const auto& reset = textItem(pill, L"2");
        const auto& value = textItem(pill, L"74%");
        require(reset.rect == badge && value.rgb == gemini.rgb &&
                    (fill != pill.items.end()) == (remaining <= 20) && (cutout != pill.items.end()) == (remaining <= 20),
                "only low Claude quotas get a top-right warning, without moving the reset badge or recoloring Gemini");
        if (remaining <= 20)
            require(cutout < fill && cutout->ink == Ink::Glass && cutout->radius == 4.5f &&
                        cutout->opacity == pill.glassOpacity && fill->radius == 3 &&
                        fill->rgb == quotaGradient(view.light, remaining / 100.f) &&
                        cutout->rect.y + cutout->rect.h < reset.rect.y && cutout->rect.x + cutout->rect.w <= value.rect.x,
                    "the warning reflects the lowest Claude pool and clears the reset badge and Gemini value");
    }
    pools[0].usedPercent = 99;
    auto clippedView = view;
    constexpr float controlsWidth = 47.0f;
    const Hit refresh{Action::Refresh, -1, L"Refresh"}, taskbarBtn{Action::ModeTaskbar, -1, systemBarLabel()};
    clippedView.maxWidth = halo.x + 4 + controlsWidth;
    const auto clippedDot = makeLayout(warningCfg, clippedView);
    require(std::ranges::none_of(clippedDot.items, [&](const Item& i) { return i.rect == halo || i.rect == dot; }),
            "partially clipped warning is omitted as a unit");
    const auto checkControls = [&](const Layout& pill) {
        const float seam = pill.width - controlsWidth;
        require(pill.viewport.x + pill.viewport.w == seam &&
                    pill.hit(seam, 21) == refresh && pill.hit(seam + 11, 21) == refresh &&
                    pill.hit(seam + 21.75f, 21) == refresh && pill.hit(seam + 22, 21) == taskbarBtn &&
                    pill.hit(seam + 33, 21) == taskbarBtn && pill.hit(seam + 43.75f, 21) == taskbarBtn &&
                    pill.hit(seam + 44, 21).action == Action::Surface &&
                    !pill.togglesOnDoubleClick(seam + 11, 21, view.face) &&
                    !pill.togglesOnDoubleClick(seam + 33, 21, view.face),
                "Compact control hit and tooltip boundaries match the end of the account viewport");
    };
    checkControls(compact);
    require(compact.togglesOnDoubleClick(25, 21, view.face), "the Compact body double-click returns to Normal");
    require(std::ranges::count(compact.items, Mark::Expand, &Item::mark) == 0, "Compact has no separate Expand button");
    for (const auto& [mark, offset] : {std::pair{Mark::Refresh, 47.f}, std::pair{Mark::Taskbar, 25.f}}) {
        const auto button = std::ranges::find_if(compact.items, [=](const Item& item) { return item.mark == mark; });
        const bool refreshMark = mark == Mark::Refresh;
        require(std::ranges::count(compact.items, mark, &Item::mark) == 1 && !button->clipped &&
                    button->ink == Ink::Secondary && button->angle == (refreshMark ? view.spin : 0) &&
                    button->rect == Rect{compact.width - offset, 0, 22, 40},
                "one unclipped, secondary glyph per Compact control; only Refresh rotates");
    }
    require(std::ranges::none_of(compact.items, [](const Item& item) { return item.mark == Mark::Box && !item.clipped; }),
            "Compact controls have no resting highlight");
    for (bool light : {false, true}) {
        for (const auto& [target, offset] : {std::pair{refresh, 46.f}, std::pair{taskbarBtn, 24.f}}) {
            for (const auto down : {Hit{}, target}) {
                auto pointer = view;
                pointer.light = light;
                pointer.setPointer(target, down);
                const auto pill = makeLayout(cfg, pointer);
                const auto highlight = [](const Item& item) { return item.mark == Mark::Box && !item.clipped; };
                const auto pillBox = std::ranges::find_if(pill.items, highlight);
                require(std::ranges::count_if(pill.items, highlight) == 1 &&
                            pillBox->rect == Rect{pill.width - offset, 9, 20, 22} &&
                            pillBox->radius == 7 && pillBox->ink == (light ? Ink::Tonal : Ink::Elevated) &&
                            pillBox->opacity == (target == down ? .65f : 1.f),
                        "only the targeted Compact control paints a light/dark hover or pressed pill");
            }
        }
    }
    const auto menuBar = makeMenuBarLayout(warningCfg, view);
    require(menuBar.width == 10 + 56 * warningCfg.rows.size() && menuBar.height == 22 &&
                !menuBar.glass && !menuBar.cornerRadius && makeMenuBarLayout({}, view).width == 0,
            "menu bar uses one 56-point slot per account or zero width when empty");
    const auto& menuValue = textItem(menuBar, L"74%");
    require(menuValue.bold && menuValue.mono && menuValue.size == 11 && menuValue.rgb == gemini.rgb &&
                std::ranges::any_of(menuBar.items, [](const Item& i) { return i.mark == Mark::Arc && i.rect.w == 18 && i.size == 2.2f; }) &&
                std::ranges::any_of(menuBar.items, [](const Item& i) { return i.mark == Mark::Box && i.rect.w == 4.4f; }) &&
                std::ranges::none_of(menuBar.items, [](const Item& i) { return i.ink == Ink::Glass; }),
            "menu bar preserves quota colors, rings and low-Claude dot without glass halos");
    warningCfg.setDisplayStyle(DisplayStyle::Taskbar);
    for (float maxWidth : {90.f, 117.5f, 127.f, 192.5f, 999.f}) {
        for (float scroll : {-1.f, 17.f, 9999.f}) {
            auto pointer = view;
            pointer.maxWidth = maxWidth;
            pointer.scroll = scroll;
            pointer.hovered = false;
            const auto resting = makeTaskbarLayout(warningCfg, pointer);
            pointer.hovered = true;
            const auto expanded = makeTaskbarLayout(warningCfg, pointer);
            require(resting.width == resting.viewport.x + resting.viewport.w + 6 &&
                        expanded.width == resting.width + 41 && expanded.viewport == resting.viewport &&
                        expanded.maxScroll == resting.maxScroll && expanded.scroll == resting.scroll,
                    "Taskbar hover adds only controls, even when the account viewport is width-capped or scrolled");
        }
    }
    const Hit floatBtn{Action::ModeNormal, -1, L"Float"};
    for (bool overStrip : {false, true}) {
        for (bool light : {false, true}) {
            auto pointer = view;
            pointer.hovered = overStrip;
            pointer.light = light;
            const auto strip = makeTaskbarLayout(warningCfg, pointer);
            require(strip.cornerRadius == 8 && strip.height == 40 && strip.viewport == compact.viewport &&
                        strip.width == compact.width - (overStrip ? 0 : 41) &&
                        strip.glassOpacity == (overStrip ? (light ? .48f : .08f) : 0.f),
                    "Taskbar hover changes the surface and controls width without shifting the accounts");
            const auto& reset = textItem(strip, L"2");
            require(reset.rect == badge && reset.bold && std::ranges::find(strip.items, dot, &Item::rect) != strip.items.end() &&
                        std::ranges::none_of(strip.items, [](const Item& i) { return i.ink == Ink::Glass; }),
                    "Taskbar keeps the reset badge and Claude warning dot without glass halos");
            if (overStrip) {
                pointer.barFlyout = true;
                const auto open = makeTaskbarLayout(warningCfg, pointer);
                const auto glyph = std::ranges::find(strip.items, Mark::Expand, &Item::mark);
                require(open.width == strip.width && strip.hit(strip.width - 36, 21) == refresh &&
                            strip.hit(strip.width - 14, 21) == floatBtn && open.hit(open.width - 14, 21) == floatBtn &&
                            glyph != strip.items.end() && !glyph->clipped &&
                            glyph->rect == Rect{strip.width - 25, 0, 22, 40},
                        "the strip's second slot is Float with a pop-out glyph whether or not the flyout is open");
            } else {
                require(std::ranges::all_of(strip.regions, [](const Region& r) { return r.hit.action == Action::Detail; }),
                        "only accounts have hit regions on the resting taskbar strip");
            }
        }
    }
    auto scrolling = view;
    for (float maxWidth : {90.f, 127.f, 130.f, 192.5f, 999.f}) {
        scrolling.maxWidth = maxWidth;
        for (float scroll : {-1.f, 17.f, 9999.f}) {
            scrolling.scroll = scroll;
            checkControls(makeLayout(cfg, scrolling));
        }
    }
    view.maxWidth = 130;
    view.scroll = 9999;
    const auto hscroll = makeLayout(cfg, view);
    require(hscroll.width == 130 && hscroll.scroll == hscroll.maxScroll && hscroll.hit(50, 21).index == 3 &&
                hscroll.hit(94, 21) == refresh && hscroll.hit(116, 21) == taskbarBtn,
            "overflow scroll keeps the final account and both controls within reach");

    view.maxHeight = 960;
    cfg.rows = {cfg.rows[2]};
    auto& agRow = cfg.rows.front();
    view.scroll = 0;
    constexpr float singleAccountSubTop = 12 + 19 + 38 + 4;
    for (const auto& [name, label] : {std::pair{"Claude 5h", L"5h"}, std::pair{"Claude Wk", L"Wk"},
                                     std::pair{"Claude/GPT", L""}}) {
        for (bool geminiAvailable : {false, true}) {
            cfg.compact = false;
            agRow.quota.windows = {{name, 44, now + 9 * 60}};
            if (geminiAvailable) agRow.quota.windows.push_back({"Gemini", 60, 0});
            auto resetView = view;
            resetView.resetting = agRow.account;
            agRow.quota.savedResets = 2;
            const auto normal = makeLayout(cfg, resetView);
            checkClaudeGauge(normal, singleAccountSubTop, {.56f});
            constexpr float valueY = singleAccountSubTop + 6.5f;
            require(normal.height == singleAccountSubTop + 32 + 12 &&
                        std::ranges::count(normal.items, Mark::Arc, &Item::mark) == (geminiAvailable ? 2 : 1) &&
                        std::ranges::count(normal.items, Mark::Refresh, &Item::mark) == 1 &&
                        textItem(normal, L"2").rect.y < singleAccountSubTop &&
                        textItem(normal, L"56%").rect == Rect{76, valueY, 42, 19} &&
                        textItem(normal, L"9m").rect == Rect{120, valueY, 53, 19},
                    "single Claude window centers its metrics; the primary ring alone gets reset decoration");
            if (*label)
                require(textItem(normal, label).rect == Rect{56, valueY, 18, 19}, "single Claude period is centered");
            else
                require(std::ranges::none_of(normal.items, [&](const Item& item) {
                            return item.mark == Mark::Text && item.rect.x == 56 && item.rect.y == valueY;
                        }), "non-period Claude window has no period label");
            if (!geminiAvailable)
                require(textItem(normal, L"Gemini unavailable").rect.h == 38, "Normal keeps the Gemini unavailable state");
            agRow.quota.savedResets = 0;
            cfg.compact = true;
            const auto pill = makeLayout(cfg, view);
            require(std::ranges::count(pill.items, Mark::Arc, &Item::mark) == (geminiAvailable ? 1 : 0) &&
                        std::ranges::count(pill.items, Mark::Claude, &Item::mark) == 0 &&
                        textItem(pill, geminiAvailable ? L"40%" : L"—").rect.h == 30,
                    "Compact displays the primary Gemini value or a dash, never the Claude gauge");
        }
    }
    const auto checkSingleGemini = [&](std::initializer_list<QuotaWindow> windows, float fraction,
                                       std::wstring_view label) {
        cfg.rows.front().quota.windows = windows;
        for (bool compactMode : {false, true}) {
            cfg.compact = compactMode;
            const auto surface = makeLayout(cfg, view);
            std::vector<Item> gauges;
            for (const auto& item : surface.items)
                if (item.mark == Mark::Arc) gauges.push_back(item);
            require(gauges.size() == (compactMode ? 1u : 2u) && gauges[0].angle == -90 && gauges[0].sweep == 360 &&
                        std::abs(gauges[0].fraction - fraction) < .0001f,
                    "a single Gemini window fills a circle from 12 o'clock in both modes");
            if (compactMode)
                require(textItem(surface, label).rect.h == 30, "a single Gemini window keeps the centered value");
        }
    };
    checkSingleGemini({{"Gemini Weekly", 7, 0}, {"Claude Wk", 97, 0}}, .93f, L"93%");
    checkSingleGemini({{"Claude 5h", 50, 0}, {"Gemini", 60, 0}}, .4f, L"40%");
    checkSingleGemini({{"Claude/GPT", 31, 0}, {"Gemini 5h", 19, 0}, {"Gemini", 56, 0}}, .81f, L"81%");
    agRow.quota.windows = {{"Claude/GPT 5h", 84, 0}, {"Claude Wk", 6, 0}};
    cfg.setDisplayStyle(DisplayStyle::Normal);
    const auto claudeOnly = makeLayout(cfg, view);
    checkClaudeGauge(claudeOnly, singleAccountSubTop, {.16f, .94f});
    require(std::ranges::count(claudeOnly.items, Mark::Arc, &Item::mark) == 2 &&
                textItem(claudeOnly, L"Gemini unavailable").rect.h == 38,
            "Claude-only Antigravity has two mini-arcs and an unavailable Gemini state in Normal");
    const auto checkClaudeOnlyPill = [&](DisplayStyle style) {
        cfg.setDisplayStyle(style);
        const auto pill = makeLayout(cfg, view);
        require(std::ranges::count(pill.items, Mark::Arc, &Item::mark) == 0 && textItem(pill, L"—").rect.h == 30,
                "Claude-only Antigravity has a dash and no quota arc in Compact-style modes");
    };
    checkClaudeOnlyPill(DisplayStyle::Compact);
#ifdef _WIN32
    checkClaudeOnlyPill(DisplayStyle::Taskbar);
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
