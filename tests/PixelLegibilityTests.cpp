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
constexpr Pixel desktop(bool light) {
    return light ? 0xeef2f8u : 0x1c1f27u;
}

int channel(Pixel p, unsigned shift) {
    return (p >> shift) & 255;
}

int distance(Pixel a, Pixel b) {
    return std::max({std::abs(channel(a, 0) - channel(b, 0)), std::abs(channel(a, 8) - channel(b, 8)),
                     std::abs(channel(a, 16) - channel(b, 16))});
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

std::string describe(const Item& item) {
    constexpr std::array marks{"Box",    "Hairline",    "Outline",  "Shadow",    "Text",    "Codex",
                               "Claude", "Antigravity", "Refresh",  "Reset",     "Check",   "Show",
                               "Hide",   "Gear",        "Collapse", "Expand",    "Taskbar", "Close",
                               "Back",   "Grip",        "TrayDark", "TrayLight", "Arc"};
    static_assert(marks.size() == static_cast<size_t>(Mark::Arc) + 1);
    const auto r = item.rect;
    char box[128]{};
    std::snprintf(box, sizeof(box), "mark=%s rect=(%.2f,%.2f %.2fx%.2f) DIP",
                  marks.at(static_cast<size_t>(item.mark)), r.x, r.y, r.w, r.h);
    return box + (item.text.empty() ? std::string{} : " label=" + wideToUtf8(item.text));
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

    std::string failure(const Item& item) const {
        return (visible < 8 ? "insufficient ink " : "low contrast ") + describe(item) +
               " visible=" + std::to_string(visible) + " core=" + std::to_string(core.front()) + ":1";
    }

    void verify(bool enabled, const Item& item) const {
        if (!legible(enabled)) throw std::runtime_error(failure(item));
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
Pixels withoutInk(const Layout& frame, UINT resolution) {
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

std::array<InkSample, 2> sample(const Layout& frame, size_t index, const Pixels& actual, const Pixels& empty,
                                UINT resolution) {
    const auto& item = frame.items[index];
    const auto isolated = isolateOverlap(frame, index, resolution);
    const auto& background = isolated.empty() ? empty : isolated;
    std::array<InkSample, 2> result{};
    const auto scale = resolution / 96.f;
    eachPixel(item.rect, static_cast<UINT>(std::ceil(frame.width * scale)),
              static_cast<UINT>(std::ceil(frame.height * scale)), resolution, [&](size_t i) {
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

struct QuotaCell {
    int account;
    Rect box; // DIPs relative to the account's Detail region.
    std::wstring text;
};

// Decide what must be visible from the unscrolled fixture, before the display list exists.
// The strip summarizes the primary pool. Full cards have separate period, value and timer columns.
std::vector<QuotaCell> expectedQuota(Panel panel, const AppConfig& config, const View& view) {
    std::vector<QuotaCell> cells;
    if (panel == Panel::Settings) return cells;
    const bool summary = panel == Panel::Compact || panel == Panel::Strip;
    for (size_t i = 0; i < config.rows.size(); ++i) {
        const auto& row = config.rows[i];
        const auto& quota = row.quota;
        const bool dual = row.account.provider == ProviderKind::Antigravity;
        const auto add = [&](Rect box, std::wstring text) {
            require(!text.empty(), "empty quota expectation");
            cells.push_back({static_cast<int>(i), box, std::move(text)});
        };
        bool hasNested = false;
        for (bool nested : {false, true}) {
            if (nested && (!dual || summary)) break;
            const auto pool = dual ? (nested ? "Claude" : "Gemini") : "";
            std::array<const QuotaWindow*, 2> periods{};
            for (const auto& window : quota.windows) {
                if (quotaPool(window.name) != pool) continue;
                const auto period = quotaPeriod(window.name);
                require(period != QuotaPeriod::Other, "unmapped fixture period");
                auto& slot = periods[period == QuotaPeriod::FiveHour ? 0 : 1];
                require(!slot, "duplicate fixture period");
                slot = &window;
            }
            const float top = nested ? 73.f : 26.f;
            if (!periods[0] && !periods[1]) {
                if (nested) continue;
                const bool loading = quota.windows.empty() && !quota.fetchedEpoch && quota.error.empty();
                if (summary)
                    add({28, 0, 14, 30}, loading ? L"…" : L"!");
                else
                    add({51, top, 137, 32}, loading                 ? L"Loading…"
                                            : quota.windows.empty() ? utf8ToWide(quota.error)
                                                                    : L"Gemini unavailable");
                continue;
            }
            if (nested) hasNested = true;
            const auto left = [](const QuotaWindow* window) {
                return window ? static_cast<int>(std::lround(100 - window->usedPercent)) : 101;
            };
            if (summary) {
                const int percent = std::min(left(periods[0]), left(periods[1]));
                const float width = percent == 100 ? 27.f : percent >= 10 ? 20.f : 14.f;
                add({28, 0, width, 30}, std::to_wstring(percent) + L"%");
                continue;
            }
            for (size_t p = 0; p < periods.size(); ++p) {
                const auto* window = periods[p];
                if (!window) continue;
                const float y = top + (periods[1 - p] ? (p ? 16 : 0) : 8);
                add({51, y, 18, 16}, p ? L"Wk" : L"5h");
                add({70, y, 34, 16}, std::to_wstring(left(window)) + L"%");
                if (window->resetEpoch > 0) add({124, y, 64, 16}, formatCountdown(window->resetEpoch, view.now));
            }
        }
        if (!summary && !quota.windows.empty() && !quota.error.empty()) {
            const float y = 62 + (activeSavedResets(row, view.now).count ? 20.f : 0.f) + (hasNested ? 47.f : 0.f);
            const float height = quota.error == "Open Antigravity Desktop to refresh" ? 32.f : 16.f;
            add({51, y, 137, height}, utf8ToWide(quota.error));
        }
    }
    return cells;
}

// Bind each required cell to exactly one foreground item. The per-item pixel pass then isolates and
// measures its own box, even when another account has the same percentage or reset time.
void requireQuota(const Layout& frame, std::span<const QuotaCell> cells) {
    for (const auto& cell : cells) {
        const Hit hit{Action::Detail, cell.account, {}};
        const auto region =
            std::ranges::find_if(frame.regions, [&](const Region& r) { return r.hit.sameTarget(hit); });
        require(region != frame.regions.end(), "missing account region");
        auto box = cell.box;
        box.x += region->rect.x;
        box.y += region->rect.y;
        const auto matches = [&](const Item& item) {
            return item.mark == Mark::Text && item.rect == box && item.text == cell.text &&
                   box.x >= frame.viewport.x && box.x + box.w <= frame.viewport.x + frame.viewport.w &&
                   box.y >= frame.viewport.y && box.y + box.h <= frame.viewport.y + frame.viewport.h &&
                   owner(frame, item).sameTarget(hit) && foreground(item);
        };
        if (std::ranges::count_if(frame.items, matches) != 1)
            throw std::runtime_error("missing or misplaced quota " + wideToUtf8(cell.text) +
                                     " account=" + std::to_string(cell.account) +
                                     " column=" + std::to_string(box.x) + " row=" + std::to_string(box.y));
    }
}

void quotaMutations() {
    AppConfig config;
    View view;
    populatePreviewSample(config, view);
    const auto cells = expectedQuota(Panel::Normal, config, view);
    auto frame = makeLayout(config, view);
    require(cells.size() == 24, "four pools with two complete periods each");
    requireQuota(frame, cells);
    const auto at = [&](std::wstring_view text) { return std::ranges::find(frame.items, text, &Item::text); };
    const auto standalone = at(L"38%");
    require(standalone != frame.items.end() && owner(frame, *standalone).index == 1, "standalone Claude value");
    auto missing = frame;
    missing.items.erase(missing.items.begin() + (standalone - frame.items.begin()));
    rejects([&] { requireQuota(missing, cells); }, "other row text masked a missing quota");
    const auto gemini = at(L"74%"), nested = at(L"6%");
    require(gemini != frame.items.end() && nested != frame.items.end(), "both Antigravity weekly values");
    std::swap(gemini->text, nested->text);
    rejects([&] { requireQuota(frame, cells); }, "swapped primary and nested values were accepted");
}

struct Matrix {
    explicit Matrix(UINT resolution) : probe(resolution) {}

    PixelProbe probe;
    bool app{}, stripLight{};
    std::array<bool, static_cast<size_t>(Action::Count)> tested{};
    std::array<unsigned, names.size()> frames{};
    unsigned ink{}, disabled{}, pairs{}, mutations{}, quotaChecks{}, syncStates{}, trims{};
    std::array<double, 2> minimum{21, 21};
    std::array<double, 2> syncMinimum{21, 21};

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

    Pixels verify(Panel panel, const Layout& frame, std::span<const QuotaCell> cells = {}) try {
        const bool strip = panel == Panel::Strip;
        require(frame.light == (strip ? stripLight : app), "palette owner changed");
        require(!cells.empty() ||
                    std::ranges::none_of(frame.regions,
                                         [](const Region& r) { return r.hit.action == Action::Detail; }),
                "account frame without fixture expectations");
        requireQuota(frame, cells);
        quotaChecks += static_cast<unsigned>(cells.size());
        controls(panel, frame);
        auto actual = probe.render(frame);
        const auto empty = withoutInk(frame, probe.dpi);
        unsigned checked = 0;
        for (size_t i = 0; i < frame.items.size(); ++i) {
            const auto& item = frame.items[i];
            if (!foreground(item)) continue;
            const bool enabled = !inactive(frame, item);
            // The app paints one transparent frame, then DWM composites it over the desktop.
            // Only the taskbar must be rerendered when the desktop changes independently.
            const auto results = sample(frame, i, actual, empty, probe.dpi);
            for (bool host : {false, true}) {
                if (strip && stripLight != host) continue;
                if (!results[host].legible(enabled))
                    throw std::runtime_error((host ? "on Light " : "on Dark ") + results[host].failure(item));
                if (enabled) minimum[host] = std::min(minimum[host], results[host].core.front());
                if (item.mark == Mark::Text &&
                    ((owner(frame, item).action == Action::Freshness && item.rgb) ||
                     (item.clipped && item.rect.x == 55 && item.rect.w == 137 && item.size == 10.5f)))
                    syncMinimum[host] = std::min(syncMinimum[host], results[host].core.front());
            }
            if (!enabled) ++disabled;
            ++checked;
        }
        require(checked != 0, "blank panel");
        ink += checked;
        ++frames.at(static_cast<size_t>(panel));
        return actual;
    } catch (const std::exception& e) {

        throw std::runtime_error(std::to_string(probe.dpi) + " DPI " + names.at(static_cast<size_t>(panel)) +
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
        const auto empty = withoutInk(frame, probe.dpi);
        const auto results = sample(frame, i, blank, empty, probe.dpi);
        for (auto result : results)
            rejects([&] { result.verify(true, *it); }, "an erased foreground passed because of a focus ring");
        auto faded = frame;
        faded.items[i].opacity = .3f;
        const auto faint = probe.render(faded);
        for (auto result : sample(frame, i, faint, empty, probe.dpi)) {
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
        const auto dpi = probe.dpi;
        const auto scale = probe.scale;
        const auto a = PixelProbe::direct(enabled, dpi), b = PixelProbe::direct(off, dpi),
                   empty = withoutInk(enabled, dpi);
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

    // Only sample flat fill clear of the dot and caption. A change in text color cannot pass for a pill.
    void syncDecoration(const Layout& frame, Rect r, const Pixels& actual, const Pixels& rest, const Pixels& hover,
                        bool pressed, bool focused) {
        const auto width = static_cast<UINT>(std::ceil(frame.width * probe.scale));
        const auto height = static_cast<UINT>(std::ceil(frame.height * probe.scale));
        for (bool host : {false, true}) {
            const auto changed = [&](Rect area, const Pixels& control, int threshold) {
                require(actual.size() == control.size(), "missing sync control render");
                unsigned visible = 0, total = 0;
                eachPixel(area, width, height, probe.dpi, [&](size_t i) {
                    ++total;
                    if (distance(composite(actual[i], desktop(host)), composite(control[i], desktop(host))) >=
                        threshold)
                        ++visible;
                });
                return total && visible * 4 >= total * 3;
            };
            const Rect fill{r.x + r.w - 16, r.y + 6, 10, r.h - 12};
            require(changed(fill, rest, 3), "sync pill fill missing from rendered header");
            if (pressed) require(changed(fill, hover, 1), "sync press fill identical to hover");
            if (focused) {
                // The hovered control has the same fill. Isolate the four straight portions of the outline.
                for (const auto x : {r.x, r.x + r.w})
                    require(changed({x - 1, r.y + 7, 2, r.h - 14}, hover, 32), "sync focus side missing");
                for (const auto y : {r.y, r.y + r.h})
                    require(changed({r.x + 8, y - 1, r.w - 16, 2}, hover, 32), "sync focus edge missing");
            }
        }
        ++syncStates;
    }

    void endEllipsis(const Layout& frame, const Item& caption) {
        // Build two untrimmed controls with the longest prefix that fits before a literal ellipsis.
        auto control = frame;
        auto& label = control.items.at(&caption - frame.items.data());
        TextMeasurer measure;
        label.text = L"…";
        for (auto ch : caption.text) {
            label.text.insert(label.text.end() - 1, ch);
            if (measure(label).width > label.rect.w) {
                label.text.erase(label.text.end() - 2);
                break;
            }
        }
        const auto expected = PixelProbe::direct(control, probe.dpi);
        label.text.pop_back();
        const auto bare = PixelProbe::direct(control, probe.dpi);
        const auto actual = probe.render(frame);
        const auto r = caption.rect;
        for (bool host : {false, true}) {
            unsigned dots = 0;
            eachPixel({r.x + r.w - 22, r.y, 22, r.h}, static_cast<UINT>(std::ceil(frame.width * probe.scale)),
                      static_cast<UINT>(std::ceil(frame.height * probe.scale)), probe.dpi, [&](size_t i) {
                          if (distance(composite(expected[i], desktop(host)), composite(bare[i], desktop(host))) >=
                              32)
                              ++dots;
                          require(actual[i] == expected[i], "trimmed error missing rendered end ellipsis");
                      });
            require(dots >= 3, "literal ellipsis has no visible pixels");
        }
        ++trims;
    }

    Layout sweep(Panel panel, const AppConfig& config, const View& base, std::initializer_list<Action> only = {}) {
        const auto cells = expectedQuota(panel, config, base);
        auto idle = makeLayout(config, base);
        const auto rest = verify(panel, idle, cells);
        Pixels hover;
        const auto stateFrame = [&](const View& state) {
            const auto frame = makeLayout(config, state);
            require(frame.regions == idle.regions, "interaction changed target geometry");
            require(std::ranges::count_if(frame.items, foreground) ==
                        std::ranges::count_if(idle.items, foreground),
                    "interaction lost a label or glyph");
            auto actual = verify(panel, frame, cells);
            if (state.hover.action == Action::Freshness || state.focus.action == Action::Freshness) {
                const auto& sync = target(frame, Action::Freshness);
                if (std::ranges::any_of(idle.items, [&](const Item& item) {
                        return dot(item) && owner(idle, item).action == Action::Freshness;
                    })) {
                    const bool pressed = state.press.action == Action::Freshness;
                    const bool focused = state.focus.action == Action::Freshness;
                    require(std::ranges::any_of(frame.items,
                                                [&](const Item& item) {
                                                    return item.mark == Mark::Box && item.rect == sync.rect &&
                                                           item.radius == 5 &&
                                                           item.opacity == colors::controlAlpha(pressed);
                                                }),
                            "warning hover, press or focus lost its header tint");
                    syncDecoration(frame, sync.rect, actual, rest, hover, pressed, focused);
                    if (!pressed && !focused) hover = std::move(actual);
                }
            }
            return frame;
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
            stateFrame(state);
            state.setPointer(hit, hit);
            stateFrame(state);
            // Keyboard reordering is Alt+Arrow on Account. The grip itself is pointer-only.
            if (hit.action == Action::ReorderAccount) continue;
            state = base;
            state.focus = hit;
            const auto focused = stateFrame(state);
            require(std::ranges::count(focused.items, Mark::Outline, &Item::mark) == 1, "missing focus outline");
            if (panel == Panel::Normal && hit.action == Action::Refresh && !mutations)
                eraseFocused(focused, Mark::Refresh, hit.action);
            if (panel == Panel::Settings && hit.action == Action::Quit)
                eraseFocused(focused, Mark::Text, hit.action);
        }
        return idle;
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
        const auto show = [&](const View& state) {
            const auto cells = expectedQuota(panel, config, state);
            auto frame = makeLayout(config, state);
            verify(panel, frame, cells);
            return frame;
        };
        const auto base = strip ? show(view) : sweep(panel, config, view);
        const auto detail = target(base, Action::Detail).rect;
        const auto point = base.hit(detail.x + detail.w / 2, detail.y + detail.h / 2);
        require(point.movable() && point.index == 0 &&
                    base.hit(strip ? base.width - 1 : 1, 15).action == Action::Surface,
                "background and account gestures must stay reachable");
        tested[static_cast<size_t>(Action::Surface)] = true;
        if (strip) {
            require(base.glassOpacity == 0 && std::ranges::count_if(base.items, dot) == 1,
                    "resting strip with Claude warning");
            auto keyboard = view;
            keyboard.focus = point;
            const auto focused = show(keyboard);
            target(focused, Action::Refresh);
            require(std::ranges::count(focused.items, Mark::Outline, &Item::mark) == 1,
                    "keyboard alone must expand and focus the strip");
            view.hovered = true;
        }
        const auto expanded = strip ? sweep(panel, config, view) : base;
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
            const auto warning = show(view);
            const auto& expiry = label(warning, activeSavedResets(row, view.now).expiryText(view.now));
            require(expiry.bold && expiry.rgb == colors::resetWarning(app), "sub-day countdown missing amber");
        }
        view.refreshing = true;
        view.spin = 72;
        view.resetting = row.account;
        show(view);
        view.refreshing = false;
        view.spin = 0;
        view.resetting.reset();
        const auto saved = row.quota;
        for (int left : {0, 1, 20, 21, 42, 99, 100}) {
            for (auto& window : row.quota.windows)
                window.usedPercent = 100 - left;
            auto hovered = view;
            hovered.setPointer({Action::Detail, 0, {}});
            auto frame = show(hovered);
            label(frame, std::to_wstring(left) + L"%");
        }
        for (int variant = 0; variant < 4; ++variant) {
            row.quota = saved;
            if (variant == 0) row.quota.fetchedEpoch = view.now - 901;
            if (variant == 1) row.quota.error = "Request timed out";
            if (variant >= 2) row.quota = {};
            if (variant == 2) row.quota.error = "Network error — check connection";
            const auto frame = sweep(panel, config, view);
            if (variant == 2) label(frame, strip || compact ? L"!" : L"Network error — check connection");
            if (!strip && !compact)
                label(frame, variant == 0 ? L"Stale · 15m" : variant == 3 ? L"Loading…" : L"Sync failed");
            if (variant < 3)
                require(std::ranges::count_if(frame.items, dot) == (strip || compact || variant ? 2 : 1),
                        "sync dot missing");
            if (strip) {
                auto rest = view;
                rest.hovered = false;
                show(rest);
            }
        }
        row.quota = saved;
        if (!strip && !compact) {
            auto& nested = config.rows.back().quota;
            nested.error = "Open Antigravity Desktop to refresh";
            const auto longReason = "Request timed out " + std::string(160, 'W');
            for (bool cached : {true, false}) {
                if (!cached) row.quota = {};
                row.quota.error = longReason;
                const auto frame = sweep(panel, config, view, {Action::Freshness, Action::Detail});
                const auto& caption = label(frame, utf8ToWide(longReason));
                const auto& wrapped = label(frame, utf8ToWide(nested.error));
                TextMeasurer measure;
                require(!caption.wrap && measure(caption).width > caption.rect.w && wrapped.wrap &&
                            measure(wrapped, wrapped.rect.w).height <= wrapped.rect.h &&
                            wrapped.rect.y + wrapped.rect.h <= frame.viewport.y + frame.viewport.h,
                        "long failure uses native end trimming, two lines fit under the nested pool");
                endEllipsis(frame, caption);
                const auto& sync = target(frame, Action::Freshness);
                require(sync.hit.tip == L"Show sync details", "sync hint");
                verify(Panel::Banner, buildStatusLayout(sync.hit.tip, app, 320, 100));
            }
            row.quota = saved;
            row.quota.error = "Request timed out";
            verify(Panel::Banner, buildStatusLayout(freshnessDetail(config.rows, view), app, 320, 600));
            row.quota = saved;
            nested.error.clear();
        }
        auto& pools = config.rows.back().quota.windows;
        pools = {{"Gemini Week", 26, 0}, {"Claude Week", 79, 0}};
        const auto noWarning = show(view);
        require(std::ranges::none_of(noWarning.items, dot), "Claude dot persisted above 20 percent");
        pools = {{"Claude Week", 94, 0}};
        const auto missingGemini = show(view);
        label(missingGemini, strip || compact ? L"!" : L"Gemini unavailable");
        config.rows.clear();
        show(view);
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
            const auto base = buildPopupMenuLayout(items, app, probe.scale);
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
                const auto active = buildPopupMenuLayout(items, app, probe.scale, i);
                if (item.action == Action::Surface)
                    require(active == base, "disabled or read-only row highlighted");
                else
                    require(active.items.front().rect == active.regions[i].rect, "menu highlight misplaced");
                verify(Panel::Menu, active);
            }
            return base;
        };
        menu(buildTrayContextMenu(false, DisplayStyle::Compact));
        menu(buildTrayContextMenu(true, DisplayStyle::Taskbar));
        const auto enabled = menu(buildWidgetContextMenu(DisplayStyle::Normal, &row, false, view.now));
        menu(buildResetConfirmation(row, view.now));
        for (int reason = 0; reason < 3; ++reason) {
            if (reason == 1) row.quota.error = "Offline";
            if (reason == 2) {
                row.quota.error.clear();
                for (auto& window : row.quota.windows)
                    window.usedPercent = 0;
            }
            const auto items = buildWidgetContextMenu(DisplayStyle::Normal, &row, reason == 0, view.now);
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
        row.quota.error = "Request timed out";
        std::vector<AccountRow> failures(12, row);
        for (size_t i = 0; i < failures.size(); ++i)
            failures[i].quota.email = "person" + std::to_string(i) + "@example.test";
        const auto bounded = buildStatusLayout(freshnessDetail(failures, view), app, 1280, 540);
        label(bounded, L"+4 more failed");
        label(bounded, L"Select Refresh to retry");
        verify(Panel::Banner, bounded);
    }

    // Fractional scaling changes coverage of the nested 9-DIP mark, grip dots and slider rim.
    void fractionalDpi(bool light) {
        app = light;
        AppConfig config;
        View view;
        populatePreviewSample(config, view);
        view.light = light;
        const auto cells = expectedQuota(Panel::Normal, config, view);
        verify(Panel::Normal, makeLayout(config, view), cells);
        view.face = Face::Settings;
        verify(Panel::Settings, makeLayout(config, view));
        config.rows.resize(1);
        verify(Panel::Settings, makeLayout(config, view));
        view.setPointer({Action::SetOpacity, -1, {}});
        verify(Panel::Settings, makeLayout(config, view));
        std::printf("Pixel samples %u DPI %s Normal + Settings, minimum on Light %.3f, on Dark %.3f\n", probe.dpi,
                    app ? "Light" : "Dark", minimum[1], minimum[0]);
    }

    void run(bool light) {
        app = light;
        probe.checkLayers();
        gadget(Panel::Strip);
        const auto stripInk = ink;
        const auto stripCells = quotaChecks;
        const auto stripFrames = frames.front();
        const auto stripActions = tested;
        tested.fill(false);
        quotaChecks = ink = frames.front() = 0;
        stripLight = true;
        gadget(Panel::Strip);
        require(ink == stripInk && quotaChecks == stripCells && frames.front() == stripFrames &&
                    tested == stripActions,
                "strip coverage changed with system theme");
        gadget(Panel::Flyout);
        gadget(Panel::Normal);
        gadget(Panel::Compact);
        settings();
        overlays();
        require(syncStates >= 30 && trims >= 4, "missing sync states or caption trimming pixel checks");
        for (size_t i = 0; i < tested.size(); ++i)
            if (!tested[i]) throw std::runtime_error("untested Action " + std::to_string(i));
        for (bool host : {false, true}) {
            std::printf("Pixel matrix %u DPI %s on %s: %zu actions, %u ink (%u disabled), %u quota cells, %u peer "
                        "comparisons, %u "
                        "erasures + fades, %u sync states, %u ellipses, minimum %.3f, sync text %.3f",
                        probe.dpi, app ? "Light" : "Dark", host ? "Light" : "Dark", tested.size(), ink, disabled,
                        quotaChecks, pairs, mutations, syncStates, trims, minimum[host], syncMinimum[host]);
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
        const Item& item;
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
        auto& glyph = glyphs.emplace_back(Glyph{item, !Matrix::inactive(frame, item), {}});
        eachPixel(item.rect, w, h, resolution, [&](size_t i) {
            const auto k = (i / w) * stride + i % w;
            const auto backdrop = composite(background[k], host);
            if (distance(composite(pixels[k], host), backdrop) >= 40) glyph.points.emplace_back(i, backdrop);
        });
        if (glyph.points.empty()) throw std::runtime_error("no visible WIC ink " + describe(item));
    }
    require(!glyphs.empty(), "empty live reference");
    const auto* read = static_cast<const Pixel*>(capture.data);

    struct Assessment {
        double mean;
        std::string failure;

        bool matches() const { return failure.empty(); }
    };

    const auto assess = [&](Pixel base, bool screen = false) -> Assessment {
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
            const bool mismatch = 10 * matched < 9 * glyph.points.size();
            if (mismatch || (screen && !measured.legible(glyph.enabled))) {
                auto reason =
                    mismatch ? "WIC pixel mismatch " + describe(glyph.item) : measured.failure(glyph.item);
                reason += " matched=" + std::to_string(matched) + "/" + std::to_string(glyph.points.size());
                return {mean, std::move(reason)};
            }
        }
        return {mean, mean <= 1 ? "" : "mean pixel error exceeds 1"};
    };
    UpdateWindow(window);
    check(DwmFlush());
    std::memset(capture.data, 0, size_t(w) * h * 4);
    require(!assess(0).matches() && !assess(host, true).matches(), "blank live image passed the readback oracle");
    const bool printed = PrintWindow(window, capture.memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT) != FALSE;
    auto print = assess(0);
    if (!print.matches()) {
        auto opaque = assess(host);
        if (opaque.matches() || opaque.mean < print.mean) print = std::move(opaque);
    }
    save(L"print");
    for (int attempt = 0; attempt < 4; ++attempt) {
        check(DwmFlush());
        require(onPrivateDesktop() &&
                    BitBlt(capture.memory, 0, 0, client.right, client.bottom, capture.screen, origin.x, origin.y,
                           SRCCOPY | CAPTUREBLT) &&
                    onPrivateDesktop(),
                "read visible compositor pixels");
        const auto screen = assess(host, true);
        if (screen.matches() || attempt == 3) {
            save(L"desktop");
            std::printf("%s %s %s %s on %s %ux%u PrintWindow=%s (%.2f), desktop=%.2f\n",
                        screen.matches() && printed && print.matches() ? "PASS" : "FAIL", fixture, panel,
                        frame.light ? "Light" : "Dark", hostLight ? "Light" : "Dark", w, h,
                        printed && print.matches() ? "match"
                        : printed                  ? "unusable"
                                                   : "unsupported",
                        print.mean, screen.mean);
            require(printed, "PrintWindow failed");
            if (!print.matches() || !screen.matches())
                throw std::runtime_error(
                    std::to_string(resolution) + " DPI " +
                    (!print.matches() ? "PrintWindow " + print.failure : "desktop " + screen.failure));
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
        quotaMutations();
        for (UINT dpi : {96u, 192u})
            for (bool app : {true, false})
                Matrix{dpi}.run(app);
        for (UINT dpi : {120u, 144u})
            for (bool app : {true, false})
                Matrix{dpi}.fractionalDpi(app);
    } catch (const Failure& error) {
        char message[64]{};
        std::snprintf(message, sizeof(message), "pixel readback HRESULT %08lx", error.hr);
        throw std::runtime_error(message);
    }
}
} // namespace qg::test
