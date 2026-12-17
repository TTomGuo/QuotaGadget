// ui — Bind the shared display list to Direct2D and DirectWrite.
// Only the UI apartment may borrow the shared graphics objects. Geometry and text extents are DIPs.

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

// Release the final client before COM apartment teardown. Constructing a Surface creates no device.
struct GraphicsContext {
    // The shared lookup holds only a weak reference. Ownership resides with live renderers.
    static std::shared_ptr<GraphicsContext> acquire();
    ~GraphicsContext();
    // Factory and WARP device initialization are lazy. Failed device creation invalidates the current generation.
    HRESULT initFactory();
    HRESULT initDevice();
    // Invalidate dependent swap chains across surfaces without discarding independent text resources.
    void resetDevice();

    ComPtr<ID2D1Factory> factory;
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIFactory2> dxFactory;
    ComPtr<IDCompositionDevice> composition;
    unsigned generation{};
    struct Resources;
    std::unique_ptr<Resources> resources;
};

// Retains one target and its device-dependent brushes and bitmaps until a target change or detach.
class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    // The target must come from the shared factory. The caller brackets draw with BeginDraw and EndDraw.
    HRESULT draw(ID2D1RenderTarget*, const Layout&);
    // Uses the same DirectWrite format and layout cache as paint. Width includes trailing spaces when requested.
    DWRITE_TEXT_METRICS measureText(const Item&, float width = unboundedTextWidth);
    // Release target references before resizing a swap chain or deleting a bound DC.
    void detach();

private:
    friend class Surface;
    std::shared_ptr<GraphicsContext> graphics;
    struct State;
    std::unique_ptr<State> state;
};

// Typed HRESULT propagated through drawing helpers and translated back at the draw boundary.
struct Failure {
    HRESULT hr;
};

inline void check(HRESULT hr) {
    if (FAILED(hr)) throw Failure{hr};
}

inline D2D1_RECT_F bounds(Rect rect) {
    return {rect.x, rect.y, rect.x + rect.w, rect.y + rect.h};
}

// Limit both axes to a semicircle at the narrowest edge to avoid inverted corner geometry.
inline D2D1_ROUNDED_RECT rounded(Rect rect, float radius) {
    const float clampedRadius = std::min({radius, rect.w / 2, rect.h / 2});
    return {bounds(rect), clampedRadius, clampedRadius};
}

} // namespace qg
