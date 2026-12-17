#include "Layout.h"
#include <array>
#include <cmath>

namespace qg {

uint32_t quotaGradient(bool light, float fraction, bool arcStroke) {
    static constexpr std::array positions{0.0f, .20f, .42f, .68f, 1.0f};
    static constexpr std::array<uint32_t, 5> dark{0xf38ba8, 0xfab387, 0xf9e2af, 0xaee4a2, 0x94e3ae};
    static constexpr std::array<uint32_t, 5> lightText{0xc81e40, 0xbd3c18, 0xb45309, 0x27753b, 0x047857};
    static constexpr std::array<uint32_t, 5> lightArc{0xdc264f, 0xee6034, 0xe7970a, 0x72ac41, 0x059669};
    const auto& colors = light ? (arcStroke ? lightArc : lightText) : dark;
    const float t = std::clamp(fraction, 0.0f, 1.0f);
    size_t i = 1;
    while (i + 1 < positions.size() && t > positions[i]) ++i;
    const float blend = (t - positions[i - 1]) / (positions[i] - positions[i - 1]);
    uint32_t rgb = 0;
    for (auto shift : {16, 8, 0}) {
        const float start = static_cast<float>((colors[i - 1] >> shift) & 255);
        const float end = static_cast<float>((colors[i] >> shift) & 255);
        rgb |= static_cast<uint32_t>(std::lround(std::lerp(start, end, blend))) << shift;
    }
    return rgb;
}

ColorF paletteColor(Ink ink, bool light) {
    // Dark and light swatches in Ink order. Secondary text has more contrast on light glass.
    static constexpr ColorF palette[][2] = {
        {{0x16181e, .86f}, {0xfafbfe, .88f}},  // Glass
        {{0x181a20, .96f}, {0xfbfcfe, .97f}},  // MenuGlass
        {{0xf3f5f8},       {0x14171f}},        // Primary
        {{0xffffff, .52f}, {0x0f172a, .54f}},  // Secondary
        {{0xffffff, .52f}, {0x0f172a, .69f}},  // SecondaryText
        {{0x03060b, .36f}, {0x0f172a, .10f}},  // Track
        {{0xffffff, .07f}, {0x0f172a, .07f}},  // Divider
        {{0xffffff, .15f}, {0xffffff, .92f}},  // Elevated
        {{0x38bdf8},       {0x003cff}},        // Accent
        {{0xffffff, .08f}, {0x0f172a, .06f}},  // Tonal
        {{0xffffff},       {0xffffff}},        // White
        {{0x1c1f27},       {0x1c1f27}},        // DarkTaskbar
        {{0xeef2f8},       {0xeef2f8}},        // LightTaskbar
        {{0x14171f},       {0x14171f}},        // DarkInk
        {{0xf8fafc},       {0xf8fafc}},        // LightInk
    };
    const auto index = static_cast<size_t>(ink);
    return index < std::size(palette) ? palette[index][light] : ColorF(0xffffff);
}

std::wstring_view View::tooltip(Hit target) const {
    if (target.action == Action::Status) return status;
    if (target.action != Action::UpdateApp || !manualUpdateFeedback) return target.tip;
    if (appUpdateStatus == L"Up to date") return {};
    return appUpdateStatus;
}

bool View::setPointer(Hit target, Hit down) {
    if (down.action != Action::SetOpacity && !target.sameTarget(down)) down = {};
    if (hoveredAction == target.action && hoveredIndex == target.index &&
        pressedAction == down.action && pressedIndex == down.index) return false;
    hoveredAction = target.action;
    hoveredIndex = target.index;
    pressedAction = down.action;
    pressedIndex = down.index;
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
    if ((scroll == 0 && scrollRemainder < 0) || (scroll == limit && scrollRemainder > 0))
        scrollRemainder = 0;
}

Mark providerMark(ProviderKind p) {
    if (p == ProviderKind::Codex) return Mark::Codex;
    return p == ProviderKind::Claude ? Mark::Claude : Mark::Antigravity;
}
Builder::Builder(bool light) {
    out.light = light;
}
Item& Builder::add(Mark mark, Rect r, Ink ink, float radius) {
    auto& e = out.items.emplace_back();
    e.mark = mark;
    e.rect = r;
    e.ink = ink;
    e.radius = radius;
    e.clipped = clipped;
    return e;
}
void Builder::box(Rect r, Ink ink, float radius) {
    add(Mark::Box, r, ink, radius);
}
Item& Builder::text(Rect r, std::wstring_view value, float size, Ink ink, bool bold, Align align) {
    auto& e = add(Mark::Text, r, ink);
    e.text = value;
    e.size = size;
    e.bold = bold;
    e.align = align;
    return e;
}
Item& Builder::detailText(Rect rect, std::wstring_view value, float size, bool warning) {
    auto& detail = text(rect, value, size, Ink::SecondaryText, warning, Align::Right);
    detail.mono = true;
    if (warning) detail.rgb = out.light ? 0x9e4908 : 0xfbbf24;
    return detail;
}
void Builder::region(Rect r, Action action, std::wstring_view tip, int i) {
    out.regions.push_back({r, {action, i, tip}, clipped});
}
void Builder::control(Rect r, Mark m, Action a, const wchar_t* tip, float angle) {
    add(m, r, Ink::Secondary).angle = angle;
    region(r, a, tip);
}
void Builder::focusRing(const View& v) {
    if (v.focus.action == Action::Surface) return;
    for (const auto& region : out.regions) {
        if (!region.hit.sameTarget(v.focus)) continue;
        auto r = region.rect;
        const float inset = region.hit.action == Action::Detail ? 1.5f : 0.f;
        r = {r.x + inset, r.y + inset, r.w - 2 * inset, r.h - 2 * inset};
        clipped = region.clipped;
        add(Mark::Outline, r, Ink::Accent, inset ? 10.f : 6.f).size = 1.75f;
        return;
    }
}
void Builder::vertical(float clipTop, float contentHeight, const View& v) {
    out.height = std::min(contentHeight, std::max(94.0f, v.maxHeight));
    out.viewport = {0, clipTop, out.width, out.height - clipTop - 4};
    out.maxScroll = contentHeight - out.height;
    out.scroll = std::clamp(v.scroll, 0.0f, out.maxScroll);
    for (auto& e : out.items)
        if (e.clipped) e.rect.y -= out.scroll;
    for (auto& r : out.regions)
        if (r.clipped) r.rect.y -= out.scroll;
    for (auto& c : out.cards) c.y -= out.scroll;
    if (out.maxScroll > 0) {
        clipped = false;
        const float track = out.viewport.h - 8;
        const float h = std::max(12.f, track * track / (track + out.maxScroll));
        const float y = clipTop + 4 + (track - h) * out.scroll / out.maxScroll;
        box({out.width - 5, y, 3, h}, Ink::Secondary, 1.5f);
    }
    focusRing(v);
}

bool Rect::contains(float px, float py) const {
    return px >= x && py >= y && px < x + w && py < y + h;
}

Hit Layout::hit(float x, float y) const {
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        if ((!it->clipped || viewport.contains(x, y)) && it->rect.contains(x, y))
            return it->hit;
    }
    return {};
}

bool Layout::togglesOnDoubleClick(float x, float y, Face face) const {
    if (face != Face::Gadget || !Rect{0, 0, width, height}.contains(x, y)) return false;
    return hit(x, y).movable();
}

Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active,
                            TextMeasureFn measure) {
    constexpr float padding = 5, rowHeight = 28, labelLeft = 30, labelRight = 14;
    constexpr float headerLeft = padding + 8, headerRowHeight = 21;
    constexpr float maxWidth = 440, detailGap = 14;
    Builder menu(light);
    menu.out.regions.reserve(items.size());
    menu.out.items.reserve(1 + 2 * items.size()); // Selection, then typically a glyph and label per row.
    // Reserve the first item for selection so changing it leaves the rest of the layout intact.
    menu.box({}, light ? Ink::Tonal : Ink::Elevated, 7);
    menu.out.glassInk = Ink::MenuGlass;
    menu.out.cornerRadius = 11;
    menu.out.width = 148;
    float y = padding;
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        const auto& item = items[i];
        if (item.label.empty()) {
            menu.region({}, Action::Surface);
            menu.box({headerLeft, std::floor((y + 4) * scale) / scale, 0, 1 / scale}, Ink::Divider);
            y += 9;
            continue;
        }
        const bool header = item.icon == Mark::Box && item.action == Action::Surface;
        const float height = header ? headerRowHeight : rowHeight;
        const float left = header ? headerLeft : labelLeft;
        menu.region({padding, y, 0, height}, item.action, {}, item.action == Action::Surface ? -1 : i);
        const bool accent = item.action == Action::UseReset || item.action == Action::ConfirmReset;
        std::optional<uint32_t> rgb;
        if (item.destructive) rgb = light ? 0xb91c1c : 0xfca5a5;
        else if (accent && light) rgb = 0x1d4ed8;
        if (item.icon != Mark::Box)
            menu.add(item.icon, {padding + 7, y, 12, height}, accent ? Ink::Accent : Ink::Secondary).rgb = rgb;
        const bool title = header && i == 0;
        const Ink labelInk = accent ? Ink::Accent : (item.action == Action::Surface && !title ? Ink::SecondaryText : Ink::Primary);
        auto& label = menu.text({left, y, 0, height}, item.label, header ? 12.0f : 13.5f, labelInk, title);
        label.rgb = rgb;
        float width = std::max(1.f, std::ceil(measure(label, 65536).width));
        if (!item.detail.empty()) {
            const auto labelIndex = menu.out.items.size() - 1;
            auto& detail = menu.detailText({0, y, 0, height}, item.detail, 11, item.warning);
            // Keep a short expiry intact. Split the available space if both columns overflow.
            const float space = maxWidth - left - labelRight - detailGap;
            const float maxDetail = space - std::min(width, space / 2);
            detail.rect.w = std::clamp(std::ceil(measure(detail, 65536).width), 1.f, maxDetail);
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
    for (auto& region : menu.out.regions) region.rect.w = menu.out.width - 2 * padding;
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

Layout buildStatusLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight,
                         TextMeasureFn measure) {
    Layout result;
    result.light = light;
    result.cornerRadius = 9;
    constexpr float inset = 10;
    constexpr float padding = 6;
    float widest = 0;
    for (size_t start = 0; start < text.size();) {
        const auto end = text.find(L'\n', start);
        const auto line = text.substr(start, end == text.npos ? text.npos : end - start);
        auto& item = result.items.emplace_back();
        item.mark = Mark::Text;
        item.ink = start == 0 ? Ink::Primary : Ink::SecondaryText;
        item.bold = start == 0 && end != text.npos;
        item.size = item.bold ? 12.0f : 11.5f;
        item.text = line;
        item.rect.w = measure(item, 65536).width;
        widest = std::max(widest, item.rect.w);
        if (end == text.npos) break;
        start = end + 1;
    }
    result.width = std::min({maxWidth, 320.0f, std::max(44.0f, std::ceil(widest) + 2.0f + inset * 2)});
    const auto width = std::max(1.0f, result.width - inset * 2);
    float y = padding;
    size_t count = 0;
    for (auto& item : result.items) {
        item.wrap = item.rect.w > width;
        const auto height = item.wrap ? std::max(18.0f, std::ceil(measure(item, width).height) + 2) : 18.0f;
        if (y + height + padding > maxHeight) break;
        item.rect = {inset, y, width, height};
        y += height;
        ++count;
    }
    result.items.resize(count);
    result.height = y + padding;
    return result;
}

} // namespace qg
