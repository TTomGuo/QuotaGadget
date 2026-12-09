#include "OverlayLayout.h"
#include <cmath>

namespace qg {

Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active,
                            TextMeasureFn measure, void* context) {
    constexpr float padding = 5, rowHeight = 28, labelLeft = 30, labelRight = 14;
    constexpr float headerLeft = padding + 8, headerRowHeight = 21;
    Builder menu(light);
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
        if (item.destructive) rgb = light ? 0xdc2626 : 0xfca5a5;
        else if (accent && light) rgb = 0x2563eb;
        if (item.icon != Mark::Box)
            menu.add(item.icon, {padding + 7, y, 12, height}, accent ? Ink::Accent : Ink::Secondary).rgb = rgb;
        const bool title = header && i == 0;
        const Ink labelInk = accent ? Ink::Accent : (item.action == Action::Surface && !title ? Ink::SecondaryText : Ink::Primary);
        auto& label = menu.text({left, y, 0, height}, item.label, header ? 12.0f : 13.5f, labelInk, title);
        label.rgb = rgb;
        const float width = std::ceil(measure(label, 65536, context).width);
        menu.out.width = std::max(menu.out.width, left + width + (header ? headerLeft : labelRight));
        y += height;
    }
    menu.out.width = std::min(menu.out.width, 440.0f);
    menu.out.height = y + padding;
    for (auto& region : menu.out.regions) region.rect.w = menu.out.width - 2 * padding;
    for (auto& item : menu.out.items) {
        if (item.mark == Mark::Text) {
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

Layout buildTooltipLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight,
                          TextMeasureFn measure, void* context) {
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
        item.rect.w = measure(item, 65536, context).width;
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
        const auto height = item.wrap ? std::max(18.0f, std::ceil(measure(item, width, context).height) + 2) : 18.0f;
        if (y + height + padding > maxHeight) break;
        item.rect = {inset, y, width, height};
        y += height;
        ++count;
    }
    result.items.resize(count);
    result.height = y + padding;
    return result;
}

Layout makeHoverBarLayout(bool light, bool below, bool compact, float spin, Action hoveredAction, Action pressedAction, bool barFlyout) {
    Builder bar(light);
    bar.out.width = hoverBarWidth;
    bar.out.height = hoverBarHeight;
    bar.out.glass = false;
    const float y = below ? 4.0f : 0.0f;
    bar.box({0, y, hoverBarWidth, 22}, Ink::Glass, 11);

    float x = 5;
    const auto control = [&](Mark mark, Action action, const wchar_t* label, float angle = 0) {
        if (hoveredAction == action)
            bar.add(Mark::Box, {x + 1, y + 2, 20, 18}, light ? Ink::Tonal : Ink::Elevated, 7).opacity =
                pressedAction == action ? .65f : 1.f;
        bar.control({x, y, 22, 22}, mark, action, label, angle);
        x += 22;
    };
    control(Mark::Refresh, Action::Refresh, L"Refresh", spin);
    control(compact ? Mark::Expand : Mark::Collapse, compact ? Action::ModeNormal : Action::ModeCompact, compact ? L"Expand" : L"Compact");
    if (barFlyout) control(Mark::Expand, Action::ModeNormal, L"Float");
    else control(Mark::Taskbar, Action::ModeTaskbar, systemBarLabel());
    control(Mark::Gear, Action::Settings, L"Settings");
    return std::move(bar.out);
}

} // namespace qg
