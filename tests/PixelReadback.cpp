#include "PixelReadback.h"
#include "Preview.h"
#include "Test.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace qg::test {
namespace {
void draw(ID2D1RenderTarget* target, const Layout& frame) {
    Renderer reference;
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0.f));
    const auto hr = reference.draw(target, frame);
    check(target->EndDraw());
    check(hr);
}

void same(const Pixels& observed, const Pixels& expected, const char* path) {
    require(observed.size() == expected.size(), "buffer dimensions changed");
    if (!std::memcmp(observed.data(), expected.data(), expected.size() * sizeof(Pixel))) return;
    auto diff = std::ranges::mismatch(observed, expected);
    if (diff.in1 == observed.end()) return;
    char message[160]{};
    std::snprintf(message, sizeof(message), "%s pixel %zu: %08x vs %08x", path,
                  static_cast<size_t>(diff.in1 - observed.begin()), *diff.in1, *diff.in2);
    throw std::runtime_error(message);
}

Pixels readTexture(ID3D11Device* device, ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(device->CreateTexture2D(&desc, nullptr, &staging));
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    context->CopyResource(staging.Get(), texture);
    Pixels pixels(size_t(desc.Width) * desc.Height);
    D3D11_MAPPED_SUBRESOURCE map{};
    check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map));
    for (UINT y = 0; y < desc.Height; ++y)
        std::memcpy(pixels.data() + y * desc.Width, static_cast<BYTE*>(map.pData) + y * map.RowPitch,
                    desc.Width * 4);
    context->Unmap(staging.Get(), 0);
    return pixels;
}

} // namespace

Pixels PixelProbe::direct(const Layout& frame, UINT resolution) {
    PreviewBitmap image(frame.width, frame.height, static_cast<float>(resolution));
    draw(image.target.Get(), frame);
    UINT width{}, height{};
    check(image.bitmap->GetSize(&width, &height));
    Pixels result(size_t(width) * height);
    check(
        image.bitmap->CopyPixels(nullptr, width * 4, width * height * 4, reinterpret_cast<BYTE*>(result.data())));
    return result;
}

PixelProbe::Window::Window(bool layered)
    : handle(CreateWindowExW(WS_EX_TOOLWINDOW | (layered ? WS_EX_LAYERED : WS_EX_NOREDIRECTIONBITMAP), L"STATIC",
                             L"", WS_POPUP, -3200, -3200, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr),
                             nullptr)),
      surface(layered) {
    require(handle != nullptr, "create private pixel target");
}

PixelProbe::Window::~Window() {
    surface.detachWindow();
    DestroyWindow(handle);
}

void PixelProbe::Window::present(const Layout& frame, UINT resolution) {
    RECT r{};
    require(GetClientRect(handle, &r), "read pixel target bounds");
    const auto w = static_cast<int>(std::ceil(frame.width * resolution / 96.f));
    const auto h = static_cast<int>(std::ceil(frame.height * resolution / 96.f));
    if (r.right != w || r.bottom != h)
        require(SetWindowPos(handle, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER),
                "size pixel target");
    require(surface.paint(handle, frame, resolution) && surface.retains(frame), "paint changed window surface");
}

// Inspect the backing stores after presentation, without adding readback code to the application.
Pixels PixelProbe::layered(const Surface& surface) {
    DIBSECTION dib{};
    require(surface.isLayered() && GdiFlush() && GetObjectW(surface.bitmap, sizeof(dib), &dib) == sizeof(dib) &&
                dib.dsBm.bmBits && dib.dsBm.bmBitsPixel == 32 &&
                dib.dsBm.bmHeight == static_cast<LONG>(surface.height) &&
                dib.dsBm.bmWidthBytes == static_cast<LONG>(surface.width * 4),
            "top-down layered PBGRA");
    auto* pixels = static_cast<const Pixel*>(dib.dsBm.bmBits);
    return {pixels, pixels + size_t(surface.width) * surface.height};
}

void PixelProbe::composition(const Surface& surface, const Layout& frame, const Pixels& wic) const {
    require(!surface.isLayered() && surface.chain, "DirectComposition silently fell back");
    auto graphics = GraphicsContext::acquire();
    DXGI_SWAP_CHAIN_DESC1 spec{};
    check(surface.chain->GetDesc1(&spec));
    require(spec.AlphaMode == DXGI_ALPHA_MODE_PREMULTIPLIED && spec.Format == DXGI_FORMAT_B8G8R8A8_UNORM &&
                spec.SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL && spec.BufferCount == 2,
            "unexpected DXGI presentation format");
    // After Present the previous back buffer is the read-only second buffer in this flip chain.
    ComPtr<ID3D11Texture2D> presented;
    check(surface.chain->GetBuffer(1, IID_PPV_ARGS(&presented)));
    D3D11_TEXTURE2D_DESC desc{};
    presented->GetDesc(&desc);
    desc.MiscFlags = 0;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> texture;
    check(graphics->device->CreateTexture2D(&desc, nullptr, &texture));
    ComPtr<IDXGISurface> dxgi;
    check(texture.As(&dxgi));
    ComPtr<ID2D1RenderTarget> target;
    check(graphics->factory->CreateDxgiSurfaceRenderTarget(
        dxgi.Get(),
        D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                     D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                     static_cast<float>(dpi), static_cast<float>(dpi)),
        &target));
    draw(target.Get(), frame);
    const auto result = readTexture(graphics->device.Get(), presented.Get());
    same(result, readTexture(graphics->device.Get(), texture.Get()), "presented DXGI vs direct DXGI");
    same(result, wic, "presented DXGI vs WIC");
}

Pixels PixelProbe::render(const Layout& frame) {
    dib.present(frame, dpi);
    auto actual = layered(dib.surface);
    same(actual, direct(frame, dpi), "layered vs WIC");
    for (auto p : actual) {
        const auto alpha = p >> 24;
        if ((p & 255) > alpha || ((p >> 8) & 255) > alpha || ((p >> 16) & 255) > alpha)
            throw std::runtime_error("invalid premultiplied alpha");
    }
    gpu.present(frame, dpi);
    composition(gpu.surface, frame, actual);
    return actual;
}

// Independent of Renderer::draw. A common clipping, order or alpha bug could otherwise affect all three targets.
void PixelProbe::checkLayers() {
    Builder scene(false);
    auto& frame = scene.out;
    frame.width = frame.height = 16;
    frame.glass = false;
    frame.viewport = {4, 4, 8, 8};
    scene.add(Mark::Box, {0, 0, 8, 16}).rgb = 0xff0000;
    scene.clipped = true;
    auto& top = scene.add(Mark::Box, {0, 0, 16, 16});
    top.rgb = 0x00ff00;
    top.opacity = .5f;
    scene.clipped = false;
    scene.add(Mark::Box, {12, 0, 4, 4}).rgb = 0x0000ff;
    auto pixels = render(frame);
    const auto at = [&](UINT x, UINT y) { return pixels[(y * dpi / 96) * (16 * dpi / 96) + x * dpi / 96]; };
    require(at(1, 1) == 0xffff0000 && at(13, 13) == 0 && at(13, 1) == 0xff0000ff,
            "clip leakage or unbalanced clip");
    const Pixel blend = at(6, 6), premultiplied = at(10, 6);
    const auto channel = [](Pixel p, unsigned shift) { return static_cast<int>((p >> shift) & 255); };
    const int alpha = channel(premultiplied, 24);
    require((alpha == 127 || alpha == 128) && channel(premultiplied, 8) == alpha && !(premultiplied & 0xff00ff) &&
                channel(blend, 24) == 255 && channel(blend, 16) == 255 - alpha && channel(blend, 8) == alpha,
            "incorrect source-over order or premultiplication");
    pixels.front() ^= 1;
    rejects([&] { same(pixels, direct(frame, dpi), "corrupt channel"); }, "parity accepted a one-bit change");
}

} // namespace qg::test
