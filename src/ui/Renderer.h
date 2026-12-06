#pragma once
#include "Layout.h"
#include <d2d1.h>
#include <dwrite.h>
#include <memory>

namespace qg {

inline D2D1_COLOR_F d2dColor(Ink ink, bool light) {
    const auto color = paletteColor(ink, light);
    return {color.r, color.g, color.b, color.a};
}

class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    HRESULT draw(ID2D1RenderTarget*, const Layout&);
    DWRITE_TEXT_METRICS measureText(const Item&, float width = 65536.0f);
    void detach();

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace qg
