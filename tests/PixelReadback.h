#pragma once
#include "ui/Surface.h"

namespace qg::test {
using Pixel = uint32_t; // Little-endian PBGRA.
using Pixels = std::vector<Pixel>;

// Compare actual Surface presentation buffers to fresh, independent Direct2D targets.
struct PixelProbe {
    explicit PixelProbe(UINT resolution) : dpi(resolution), scale(resolution / 96.f) {}

    const UINT dpi;
    const float scale;
    static Pixels direct(const Layout&, UINT resolution);
    Pixels render(const Layout&);
    void checkLayers();

private:
    struct Window {
        HWND handle;
        Surface surface;
        explicit Window(bool layered);
        ~Window();
        void present(const Layout&, UINT resolution);
    };

    Window dib{true}, gpu{false};
    static Pixels layered(const Surface&);
    void composition(const Surface&, const Layout&, const Pixels&) const;
};

void pixelLegibility();
bool onPrivateDesktop();
void readPresented(HWND, const Layout&, UINT, bool hostLight, const char* fixture, const char* panel);
} // namespace qg::test
