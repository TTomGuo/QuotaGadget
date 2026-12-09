#pragma once
#include <d2d1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <memory>
#include <wrl/client.h>

namespace qg {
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
} // namespace qg
