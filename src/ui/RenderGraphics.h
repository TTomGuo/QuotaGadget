#pragma once
#include "Renderer.h"
#include <algorithm>

namespace qg {

struct Failure {
    HRESULT hr;
};
inline void check(HRESULT hr) {
    if (FAILED(hr)) throw Failure{hr};
}
inline D2D1_RECT_F bounds(Rect r) {
    return {r.x, r.y, r.x + r.w, r.y + r.h};
}
inline D2D1_ROUNDED_RECT rounded(Rect r, float radius) {
    const float rr = std::min({radius, r.w / 2, r.h / 2});
    return {bounds(r), rr, rr};
}
void drawArc(ID2D1RenderTarget*, ID2D1Factory*, ID2D1SolidColorBrush*, ID2D1StrokeStyle*, const Item&, bool light);
void drawGlyph(ID2D1RenderTarget*, ID2D1Factory*, ID2D1SolidColorBrush*, ID2D1StrokeStyle*, const Item&);

} // namespace qg
