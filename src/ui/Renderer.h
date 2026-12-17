#pragma once
#include "Layout.h"
#include <algorithm>
#include <d2d1.h>
#include <dwrite.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <memory>

namespace qg {

inline D2D1_COLOR_F d2dColor(Ink ink, bool light) {
    const auto color = paletteColor(ink, light);
    return {color.r, color.g, color.b, color.a};
}

using Microsoft::WRL::ComPtr;

// All rendering runs on the UI apartment. The last client releases COM resources
// before apartment teardown; constructing a Surface does not create a device.
struct GraphicsContext {
    static std::shared_ptr<GraphicsContext> acquire();
    ~GraphicsContext();
    HRESULT initFactory();
    HRESULT initDevice();
    void resetDevice();

    ComPtr<ID2D1Factory> factory;
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIFactory2> dxFactory;
    ComPtr<IDCompositionDevice> composition;
    unsigned generation{};
    struct Resources;
    std::unique_ptr<Resources> resources;
};

class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    // The target must belong to the shared graphics factory.
    HRESULT draw(ID2D1RenderTarget*, const Layout&);
    DWRITE_TEXT_METRICS measureText(const Item&, float width = unboundedTextWidth);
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

inline D2D1_RECT_F bounds(Rect rect) {
    return {rect.x, rect.y, rect.x + rect.w, rect.y + rect.h};
}

inline D2D1_ROUNDED_RECT rounded(Rect rect, float radius) {
    const float clampedRadius = std::min({radius, rect.w / 2, rect.h / 2});
    return {bounds(rect), clampedRadius, clampedRadius};
}

} // namespace qg
