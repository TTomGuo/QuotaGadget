// ui — Own presentation buffers for a single Windows window at a time.
// UI apartment only. Pixel dimensions describe storage. The renderer consumes DIPs and premultiplied alpha.

#pragma once
#include "Renderer.h"

namespace qg {

namespace test {
void windowChrome();
}

// A swap chain and a layered DIB share a renderer. Only a successful paint publishes a retained snapshot.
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
    // Force the layered path for the taskbar, which may reparent into Explorer.
    explicit Surface(bool forceLayered = false) : fixedLayered(forceLayered), layered(forceLayered) {}

    ~Surface();

    // Layout equality alone is insufficient for reuse. paint also checks size, device generation and DPI.
    bool retains(const Layout& frame) const { return lastLayout && *lastLayout == frame; }

    // True for a fixed layered surface or after a composition failure triggered fallback.
    bool isLayered() const { return layered; }

    // Drop all resources tied to the old HWND and reset presentation policy before reattachment.
    void detachWindow() {
        releaseDevice();
        layered = fixedLayered;
    }

    // Repaint a retained layered or invalidated frame after exposure. No snapshot is a successful no-op.
    bool restoreFrame(HWND);
    // A commit bypasses frame reuse and commits the composition tree. One retry permits device recovery.
    bool paint(HWND, const Layout&, UINT dpi, bool commit = false);
};

// The renderer owns the rounded edge and backdrop. Disable competing DWM decorations where supported.
void applyFramelessChrome(HWND hwnd, bool light);
// Return an owned HWND or null. The window procedure borrows state from creation through disconnection.
HWND createFramelessPopup(HWND owner, const wchar_t* name, WNDPROC proc, DWORD style, RECT bounds, void* state);

} // namespace qg
