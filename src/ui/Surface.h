#pragma once
#include "Renderer.h"

namespace qg {

// Both presentation paths call the same renderer, in DIPs with premultiplied alpha.
namespace test { void windowChrome(); }
class Surface {
    friend void test::windowChrome();
    Renderer renderer;
    unsigned generation{};
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<ID2D1RenderTarget> screen;
    ComPtr<ID2D1DCRenderTarget> software;
    HDC memory{};
    HBITMAP bitmap{};
    HGDIOBJ oldBitmap{};
    UINT width{}, height{}, lastDpi{};
    std::optional<Layout> lastLayout;
    bool fixedLayered = false;
    bool layered = false;

    void releaseBuffers();
    void releaseDevice();
    HRESULT connect(HWND hwnd, UINT w, UINT h);
    HRESULT buffers(HWND hwnd, UINT w, UINT h, float dpi);

public:
    explicit Surface(bool forceLayered = false) : fixedLayered(forceLayered), layered(forceLayered) {}
    ~Surface();
    bool retains(const Layout& frame) const { return lastLayout && *lastLayout == frame; }
    bool isLayered() const { return layered; }
    void detachWindow() {
        releaseDevice();
        layered = fixedLayered;
    }
    DWRITE_TEXT_METRICS measureText(const Item& item, float maxWidth) {
        return renderer.measureText(item, maxWidth);
    }
    bool restoreFrame(HWND); // OS exposure of a retained tooltip or hover bar
    bool paint(HWND, const Layout&, UINT dpi, bool commit = false);
};

void applyFramelessChrome(HWND hwnd, bool light);
HWND createFramelessPopup(HWND owner, const wchar_t* name, WNDPROC proc, DWORD style, RECT bounds,
                          void* state);

} // namespace qg
