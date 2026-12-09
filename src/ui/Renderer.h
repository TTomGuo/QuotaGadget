#pragma once
#include "Layout.h"
#include <algorithm>
#include <d2d1.h>
#include <dwrite.h>
#include <memory>

namespace qg {

inline D2D1_COLOR_F d2dColor(Ink ink, bool light) {
    const auto color = paletteColor(ink, light);
    return {color.r, color.g, color.b, color.a};
}

struct GraphicsContext;

class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    // The target must belong to the shared graphics factory.
    HRESULT draw(ID2D1RenderTarget*, const Layout&);
    DWRITE_TEXT_METRICS measureText(const Item&, float width = 65536.0f);
    void detach();

private:
    friend class Surface;
    std::shared_ptr<GraphicsContext> graphics;
    struct State;
    std::unique_ptr<State> state;
};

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

} // namespace qg
