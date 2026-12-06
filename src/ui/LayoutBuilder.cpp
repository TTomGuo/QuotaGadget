#include "LayoutBuilder.h"
#include <algorithm>

namespace qg {

std::wstring_view View::tooltip(Hit target) const {
    if (target.action != Action::UpdateApp || !manualUpdateFeedback) return target.tip;
    if (appUpdateStatus == L"Up to date") return {};
    return appUpdateStatus;
}

bool View::setPointer(Hit target, Hit down) {
    if (down.action != Action::SetOpacity && (target.action != down.action || target.index != down.index)) down = {};
    const int row = face == Face::Gadget && target.action == Action::Detail ? target.index : -1;
    if (hoveredAction == target.action && hoveredIndex == target.index && hoveredRow == row &&
        pressedAction == down.action && pressedIndex == down.index) return false;
    hoveredAction = target.action;
    hoveredIndex = target.index;
    hoveredRow = row;
    pressedAction = down.action;
    pressedIndex = down.index;
    return true;
}
void View::setFace(Face next) {
    if (face != next) manualUpdateFeedback = false;
    face = next;
    scroll = 0;
    setPointer({});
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
void Builder::region(Rect r, Action action, std::wstring_view tip, int i) {
    out.regions.push_back({r, {action, i, tip}, clipped});
}
void Builder::control(Rect r, Mark m, Action a, const wchar_t* tip, float angle) {
    add(m, r, Ink::Secondary).angle = angle;
    region(r, a, tip);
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
}

} // namespace qg
