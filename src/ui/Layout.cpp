// ui — Resolve shared ink, clipping, hit tests and measured popup columns.
// UI-thread layout uses DIPs. The popup scale is physical pixels per DIP for snapping separators.

#include "Layout.h"
#include <cmath>

namespace qg {

namespace colors {

struct Swatch {
    ColorF light, dark;
};

// Indexed by Ink. Ratios use the same Normal swatches as Pair in Layout.h.
// Secondary serves icons and the scroll thumb. SecondaryText also has to work on tinted rows.
constexpr Swatch palette[]{
    {{0xfafbfe, AppConfig::defaultOpacity / 100.f}, {0x16181e, .86f}}, // Glass
    {{0xfbfcfe, .97f}, {0x181a20, .96f}},                              // MenuGlass
    {{0x14171f}, {0xf3f5f8}},                                          // Primary 17.18 / 16.12
    {{0x0f172a, .70f}, {white, .74f}},                                 // Secondary, including elevated controls
    {{0x0f172a, .69f}, {white, .64f}},                                 // SecondaryText 6.30 / 7.75
    {{0x0f172a, .10f}, {0x03060b, .36f}},                              // Track
    {{0x0f172a, .07f}, {white, .07f}},                                 // Divider
    {{white, .92f}, {white, .15f}},                                    // Elevated
    {{0x003cff}, {0x38bdf8}},                                          // Accent 6.51 / 8.22
    {{0x0f172a, .06f}, {white, .08f}},                                 // Tonal
    {{white}, {white}},                                                // White on lightResetBadge 5.17
    {{0x1c1f27}, {0x1c1f27}},                                          // DarkTaskbar
    {{0xeef2f8}, {0xeef2f8}},                                          // LightTaskbar
    {{0x14171f}, {0x14171f}},                                          // DarkInk on Dark Accent 8.36
    {{0xf8fafc}, {0xf8fafc}},                                          // LightInk
};
static_assert(std::size(palette) == static_cast<size_t>(Ink::LightInk) + 1);

struct QuotaStop {
    float position;
    Pair text;
    uint32_t lightArc;

    constexpr uint32_t rgb(bool light, bool arc) const { return light && arc ? lightArc : text(light); }
};

// Dark text and strokes share a ramp. Light strokes can be brighter than text.
// Ratios at each stop are for unscaled text, then scaled Light text.
constexpr QuotaStop quota[]{
    {0, syncFailed, 0xdc264f},              // 5.42 / 7.60, 6.63
    {.20f, {0xbd3c18, 0xfab387}, 0xee6034}, // 5.27 / 9.94, 6.41
    {.42f, {0xb45309, 0xf9e2af}, 0xe7970a}, // 4.81 / 13.85, 5.90
    {.68f, {0x27753b, 0xaee4a2}, 0x72ac41}, // 5.45 / 12.09, 6.58
    {1, syncFresh, 0x059669},               // 5.26 / 11.62, 6.43
};

} // namespace colors

uint32_t quotaGradient(bool light, float fraction, bool arcStroke) {
    const float amount = std::clamp(fraction, 0.0f, 1.0f);
    size_t i = 1;
    while (i + 1 < std::size(colors::quota) && amount > colors::quota[i].position)
        ++i;
    const auto& low = colors::quota[i - 1];
    const auto& high = colors::quota[i];
    const float blend = (amount - low.position) / (high.position - low.position);
    const auto from = low.rgb(light, arcStroke);
    const auto to = high.rgb(light, arcStroke);
    uint32_t rgb = 0;
    for (auto shift : {16, 8, 0}) {
        const float start = static_cast<float>((from >> shift) & 255);
        const float end = static_cast<float>((to >> shift) & 255);
        rgb |= static_cast<uint32_t>(std::lround(std::lerp(start, end, blend))) << shift;
    }
    return rgb;
}

ColorF paletteColor(Ink ink, bool light) {
    const auto index = static_cast<size_t>(ink);
    if (index >= std::size(colors::palette)) return ColorF(colors::white);
    const auto& swatch = colors::palette[index];
    return light ? swatch.light : swatch.dark;
}

std::wstring_view View::tooltip(Hit target) const {
    if (target.action == Action::Status) return status;
    if (target.action != Action::UpdateApp || !manualUpdateFeedback) return target.tip;
    if (appUpdateStatus == L"Up to date") return {};
    return appUpdateStatus;
}

bool View::setPointer(Hit target, Hit down) {
    if (down.action != Action::SetOpacity && !target.sameTarget(down)) down = {};
    if (hover.sameTarget(target) && press.sameTarget(down)) return false;
    // Layouts can be rebuilt while captured. Never retain their borrowed tooltip text.
    hover = {target.action, target.index, {}};
    press = {down.action, down.index, {}};
    return true;
}

void View::setFace(Face next) {
    if (face != next) manualUpdateFeedback = false;
    focus = {};
    face = next;
    scroll = scrollRemainder = 0;
    setPointer({});
}

void View::scrollBy(float delta, bool horizontal, float limit) {
    // Preserve small touchpad deltas while keeping compact rings whole.
    if (horizontal) {
        scrollRemainder += delta;
        delta = std::trunc(scrollRemainder / compactPitch) * compactPitch;
        scrollRemainder -= delta;
    }
    scroll = std::clamp(scroll + delta, 0.f, limit);
    if ((scroll == 0 && scrollRemainder < 0) || (scroll == limit && scrollRemainder > 0)) scrollRemainder = 0;
}

const ProviderControl& providerControl(ProviderKind kind) {
    static constexpr ProviderControl controls[]{
        {Action::AddCodex, Mark::Codex, colors::codexTier, L"+ Codex", nullptr, L"Signing in to Codex…"},
        {Action::AddClaude, Mark::Claude, colors::claudeTier, L"+ Claude", L"✓ Claude", L"Adding Claude…"},
        {Action::AddAntigravity, Mark::Antigravity, colors::antigravityTier, L"+ Antigravity", L"✓ Antigravity",
         L"Adding Antigravity…"}};
    static_assert(std::size(controls) == std::size(providerLabels));
    return controls[providerIndex(kind)];
}

std::optional<ProviderKind> providerForAddAction(Action action) {
    for (const auto& provider : providerLabels)
        if (providerControl(provider.kind).action == action) return provider.kind;
    return {};
}

Builder::Builder(bool light) {
    out.light = light;
}

Item& Builder::add(Mark mark, Rect rect, Ink ink, float radius) {
    auto& item = out.items.emplace_back();
    item.mark = mark;
    item.rect = rect;
    item.ink = ink;
    item.radius = radius;
    item.clipped = clipped;
    return item;
}

Item& Builder::box(Rect rect, Ink ink, float radius) {
    return add(Mark::Box, rect, ink, radius);
}

Item& Builder::text(Rect rect, std::wstring_view value, float size, Ink ink, bool bold, Align align) {
    auto& item = add(Mark::Text, rect, ink);
    item.text = value;
    item.size = size;
    item.bold = bold;
    item.align = align;
    return item;
}

Item& Builder::detailText(Rect rect, std::wstring_view value, float size, bool warning) {
    // A sub-day expiry gets both bold weight and warning ink. Light retains 4.53:1 against #dcdddf.
    auto& detail = text(rect, value, size, Ink::SecondaryText, warning, Align::Right);
    detail.mono = true;
    if (warning) detail.rgb = colors::resetWarning(out.light);
    return detail;
}

void Builder::region(Rect rect, Action action, std::wstring_view tip, int index) {
    out.regions.push_back({rect, {action, index, tip}, clipped});
}

void Builder::control(Rect rect, Mark mark, Action action, const wchar_t* tip, float angle) {
    add(mark, rect, Ink::Secondary).angle = angle;
    region(rect, action, tip);
}

void Builder::focusRing(const View& view) {
    constexpr float detailInset = 1.5f, detailRadius = 10, controlRadius = 6, stroke = 1.75f;
    if (view.focus.action == Action::Surface) return;
    for (const auto& region : out.regions) {
        if (!region.hit.sameTarget(view.focus)) continue;
        auto rect = region.rect;
        const float inset = region.hit.action == Action::Detail ? detailInset : 0.f;
        rect = {rect.x + inset, rect.y + inset, rect.w - 2 * inset, rect.h - 2 * inset};
        clipped = region.clipped;
        add(Mark::Outline, rect, Ink::Accent, inset ? detailRadius : controlRadius).size = stroke;
        return;
    }
}

void Builder::vertical(float clipTop, float contentHeight, const View& view) {
    constexpr float minHeight = 94, bottomInset = 4, trackInset = 4;
    constexpr float minThumb = 12, thumbWidth = 3, thumbRightInset = 2;

    out.height = std::min(contentHeight, std::max(minHeight, view.maxHeight));
    out.viewport = {0, clipTop, out.width, out.height - clipTop - bottomInset};
    out.maxScroll = contentHeight - out.height;
    out.scroll = std::clamp(view.scroll, 0.0f, out.maxScroll);
    for (auto& item : out.items)
        if (item.clipped) item.rect.y -= out.scroll;
    for (auto& region : out.regions)
        if (region.clipped) region.rect.y -= out.scroll;
    for (auto& card : out.cards)
        card.y -= out.scroll;
    if (out.maxScroll > 0) {
        clipped = false;
        const float track = out.viewport.h - 2 * trackInset;
        const float h = std::max(minThumb, track * track / (track + out.maxScroll));
        const float y = clipTop + trackInset + (track - h) * out.scroll / out.maxScroll;
        box({out.width - thumbRightInset - thumbWidth, y, thumbWidth, h}, Ink::Secondary, thumbWidth / 2);
    }
    focusRing(view);
}

bool Rect::contains(float px, float py) const {
    return px >= x && py >= y && px < x + w && py < y + h;
}

Hit Layout::hit(float x, float y) const {
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        if ((!it->clipped || viewport.contains(x, y)) && it->rect.contains(x, y)) return it->hit;
    }
    return {};
}

bool Layout::togglesOnDoubleClick(float x, float y, Face face) const {
    if (face != Face::Gadget || !Rect{0, 0, width, height}.contains(x, y)) return false;
    return hit(x, y).movable();
}

Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active,
                            TextMeasureFn fn) {
    TextMeasurer measure(fn);
    constexpr float padding = 5, rowHeight = 28, labelLeft = 30, labelRight = 14;
    constexpr float headerLeft = padding + 8, headerRowHeight = 21;
    constexpr float minWidth = 148, maxWidth = 440, detailGap = 14;
    constexpr float cornerRadius = 11, selectionRadius = 7, separatorHeight = 9, separatorOffset = 4;
    constexpr float glyphLeft = padding + 7, glyphSize = 12;
    constexpr float headerSize = 12, labelSize = 13.5f, detailSize = 11, minColumn = 1;

    Builder menu(light);
    menu.out.regions.reserve(items.size());
    menu.out.items.reserve(1 + 2 * items.size());
    // Reserve the first item for selection so changing it leaves the rest of the layout intact.
    menu.box({}, light ? Ink::Tonal : Ink::Elevated, selectionRadius);
    menu.out.glassInk = Ink::MenuGlass;
    menu.out.cornerRadius = cornerRadius;
    menu.out.width = minWidth;
    float y = padding;
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        const auto& item = items[i];
        if (item.label.empty()) {
            menu.region({}, Action::Surface);
            menu.box({headerLeft, std::floor((y + separatorOffset) * scale) / scale, 0, 1 / scale}, Ink::Divider);
            y += separatorHeight;
            continue;
        }
        const bool header = item.icon == Mark::Box && item.action == Action::Surface;
        const float height = header ? headerRowHeight : rowHeight;
        const float left = header ? headerLeft : labelLeft;
        menu.region({padding, y, 0, height}, item.action, {}, item.action == Action::Surface ? -1 : i);
        const bool accent = item.action == Action::UseReset || item.action == Action::ConfirmReset;
        std::optional<uint32_t> rgb;
        if (item.destructive)
            rgb = colors::menuDanger(light);
        else if (accent && light)
            rgb = colors::lightMenuAccent;
        if (item.icon != Mark::Box)
            menu.add(item.icon, {glyphLeft, y, glyphSize, height}, accent ? Ink::Accent : Ink::Secondary).rgb =
                rgb;
        const bool title = header && i == 0;
        const Ink labelInk =
            accent ? Ink::Accent : (item.action == Action::Surface && !title ? Ink::SecondaryText : Ink::Primary);
        auto& label =
            menu.text({left, y, 0, height}, item.label, header ? headerSize : labelSize, labelInk, title);
        label.rgb = rgb;
        // Round measured advances outward before partitioning columns so fractional glyphs cannot be clipped.
        float width = std::max(minColumn, std::ceil(measure(label, unboundedTextWidth).width));
        if (!item.detail.empty()) {
            const auto labelIndex = menu.out.items.size() - 1;
            auto& detail = menu.detailText({0, y, 0, height}, item.detail, detailSize, item.warning);
            // Keep a short expiry intact. Split the available space if both columns overflow.
            const float space = maxWidth - left - labelRight - detailGap;
            const float maxDetail = space - std::min(width, space / 2);
            detail.rect.w = std::clamp(std::ceil(measure(detail, unboundedTextWidth).width), minColumn, maxDetail);
            width = std::min(width, space - detail.rect.w);
            menu.out.items[labelIndex].rect.w = width;
            width += detailGap + detail.rect.w;
        }
        const float right = header && item.detail.empty() ? headerLeft : labelRight;
        menu.out.width = std::max(menu.out.width, left + width + right);
        y += height;
    }
    menu.out.width = std::min(menu.out.width, maxWidth);
    menu.out.height = y + padding;
    for (auto& region : menu.out.regions)
        region.rect.w = menu.out.width - 2 * padding;
    for (auto& item : menu.out.items) {
        if (item.mark == Mark::Text && item.align == Align::Right) {
            item.rect.x = menu.out.width - labelRight - item.rect.w;
        } else if (item.mark == Mark::Text && !item.rect.w) {
            const float right = item.rect.x == headerLeft ? headerLeft : labelRight;
            item.rect.w = menu.out.width - item.rect.x - right;
        } else if (item.ink == Ink::Divider) {
            item.rect.w = menu.out.width - 2 * item.rect.x;
        }
    }
    if (active >= 0 && active < static_cast<int>(items.size()) && items[active].action != Action::Surface)
        menu.out.items.front().rect = menu.out.regions[active].rect;
    return std::move(menu.out);
}

Layout buildStatusLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight, TextMeasureFn fn) {
    TextMeasurer measure(fn);
    constexpr float inset = 10, padding = 6, radius = 9;
    constexpr float minWidth = 44, widthCap = 320, minLineWidth = 1, measureSlack = 2;
    constexpr float lineHeight = 18, paragraphGap = 6, titleSize = 12, bodySize = 11.5f;

    Layout result;
    result.light = light;
    result.cornerRadius = radius;
    float widest = 0;
    for (size_t start = 0; start < text.size();) {
        const auto end = text.find(L'\n', start);
        const auto line = text.substr(start, end == text.npos ? text.npos : end - start);
        auto& item = result.items.emplace_back();
        item.mark = Mark::Text;
        item.ink = start == 0 ? Ink::Primary : Ink::SecondaryText;
        item.bold = start == 0 && end != text.npos;
        item.size = item.bold ? titleSize : bodySize;
        item.text = line;
        item.rect.w = measure(item, unboundedTextWidth).width;
        widest = std::max(widest, item.rect.w);
        if (end == text.npos) break;
        start = end + 1;
    }
    result.width =
        std::min({maxWidth, widthCap, std::max(minWidth, std::ceil(widest) + measureSlack + inset * 2)});
    const auto width = std::max(minLineWidth, result.width - inset * 2);
    const auto place = [&](Item& item, float y) {
        item.wrap = item.rect.w > width;
        const auto height = item.text.empty() ? paragraphGap
                            : item.wrap
                                ? std::max(lineHeight, std::ceil(measure(item, width).height) + measureSlack)
                                : lineHeight;
        item.rect = {inset, y, width, height};
        return y + height;
    };
    float y = padding;
    size_t count = 0;
    for (auto& item : result.items) {
        const auto bottom = place(item, y);
        if (bottom + padding > maxHeight) break;
        y = bottom;
        ++count;
    }
    if (count < result.items.size() && result.items.size() > 2 && result.items.front().text == syncFailureTitle &&
        result.items.back().text == syncRetryHint) {
        auto retry = std::move(result.items.back());
        retry.rect.w = measure(retry).width;
        const auto retryHeight = place(retry, 0);
        auto summary = retry;
        size_t end = result.items.size() - 1;
        size_t omitted = 0;
        // Walk back to paragraph boundaries, including any entry displaced by the footer.
        while (end > 1) {
            ++omitted;
            do {
                --end;
            } while (end > 1 && !result.items[end].text.empty());
            if (end > count && end > 1) continue;
            const auto& last = result.items[end - 1].rect;
            summary.text = L"+" + std::to_wstring(omitted) + L" more failed";
            summary.rect.w = measure(summary).width;
            const float bottom = place(summary, last.y + last.h);
            if (bottom + retryHeight + padding <= maxHeight) break;
        }
        if (summary.rect.y + summary.rect.h + retryHeight + padding > maxHeight) {
            // On very short work areas prioritize the count and retry action over the title.
            end = 0;
            summary.rect.y = padding;
        }
        result.items.resize(end);
        y = summary.rect.y;
        if (y + summary.rect.h + retryHeight + padding <= maxHeight) {
            y += summary.rect.h;
            result.items.push_back(std::move(summary));
        }
        if (y + retryHeight + padding <= maxHeight) {
            retry.rect.y = y;
            y += retryHeight;
            result.items.push_back(std::move(retry));
        }
    } else {
        result.items.resize(count);
    }
    result.height = std::min(maxHeight, y + padding);
    return result;
}

} // namespace qg
