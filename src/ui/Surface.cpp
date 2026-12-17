// ui — Present a frame through DirectComposition or a layered bitmap and recover lost devices.
// UI thread only. Backing stores use whole physical pixels at the target window's current DPI.

#include "Surface.h"
#include <dwmapi.h>

namespace qg {

void Surface::releaseBuffers() {
    lastLayout.reset();
    renderer.detach();
    screen.Reset();
    software.Reset();
    if (memory) {
        // A selected DIB cannot be deleted. Restore the original bitmap while the DC is still valid.
        if (oldBitmap) SelectObject(memory, oldBitmap);
        if (bitmap) DeleteObject(bitmap);
        DeleteDC(memory);
        memory = nullptr;
        oldBitmap = nullptr;
        bitmap = nullptr;
    }
    width = height = 0;
}

void Surface::releaseDevice() {
    releaseBuffers();
    visual.Reset();
    target.Reset();
    chain.Reset();
}

HRESULT GraphicsContext::initFactory() {
    return factory ? S_OK : D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf());
}

void GraphicsContext::resetDevice() {
    composition.Reset();
    dxFactory.Reset();
    device.Reset();
    ++generation;
}

HRESULT GraphicsContext::initDevice() {
    if (composition) return S_OK;
    // WARP supplies the DXGI surface required for composition without loading a vendor GPU driver.
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(hr)) hr = device.As(&dxgi);
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&dxFactory));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition));
    if (FAILED(hr)) resetDevice();
    return hr;
}

HRESULT Surface::connect(HWND hwnd, UINT w, UINT h) {
    auto& graphics = *renderer.graphics;
    HRESULT hr = graphics.initDevice();
    if (FAILED(hr)) return hr;
    generation = graphics.generation;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = w;
    desc.Height = h;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    hr = graphics.dxFactory->CreateSwapChainForComposition(graphics.device.Get(), &desc, nullptr, &chain);
    if (SUCCEEDED(hr)) hr = graphics.composition->CreateTargetForHwnd(hwnd, TRUE, &target);
    if (SUCCEEDED(hr)) hr = graphics.composition->CreateVisual(&visual);
    if (SUCCEEDED(hr)) hr = visual->SetContent(chain.Get());
    if (SUCCEEDED(hr)) hr = target->SetRoot(visual.Get());
    return hr;
}

HRESULT Surface::buffers(HWND hwnd, UINT w, UINT h, float dpi) {
    if (width == w && height == h && (screen || software)) return S_OK;
    releaseBuffers();
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    props.dpiX = dpi;
    props.dpiY = dpi;
    auto* factory = renderer.graphics->factory.Get();
    HRESULT hr = S_OK;
    if (!layered) {
        hr = chain ? chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0) : connect(hwnd, w, h);
        ComPtr<IDXGISurface> surface;
        if (SUCCEEDED(hr)) hr = chain->GetBuffer(0, IID_PPV_ARGS(&surface));
        if (SUCCEEDED(hr)) hr = factory->CreateDxgiSurfaceRenderTarget(surface.Get(), &props, &screen);
    } else {
        props.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
        hr = factory->CreateDCRenderTarget(&props, &software);
        if (FAILED(hr)) return hr;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(w);
        info.bmiHeader.biHeight = -static_cast<LONG>(h);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        memory = CreateCompatibleDC(nullptr);
        if (!memory) return E_OUTOFMEMORY;
        bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap) return E_OUTOFMEMORY;
        oldBitmap = SelectObject(memory, bitmap);
        if (!oldBitmap) return E_FAIL;
        RECT rect{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
        hr = software->BindDC(memory, &rect);
    }
    if (SUCCEEDED(hr)) {
        width = w;
        height = h;
    }
    return hr;
}

Surface::~Surface() {
    releaseDevice();
}

bool Surface::restoreFrame(HWND hwnd) {
    if (!lastLayout || (!layered && generation == renderer.graphics->generation)) return true;
    // Buffer recreation may discard the snapshot during paint.
    Layout frame = std::move(*lastLayout);
    lastLayout.reset();
    return paint(hwnd, frame, lastDpi, true);
}

bool Surface::paint(HWND hwnd, const Layout& layout, UINT dpi, bool commit) {
    auto& graphics = *renderer.graphics;
    if (FAILED(graphics.initFactory())) return false;
    // A different surface can invalidate the shared device between frames.
    if (chain && generation != graphics.generation) releaseDevice();
    RECT rect{};
    GetClientRect(hwnd, &rect);
    if (rect.right <= 0 || rect.bottom <= 0) return true;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto w = static_cast<UINT>(rect.right), h = static_cast<UINT>(rect.bottom);
        const bool newBuffers = width != w || height != h;
        if (!commit && !newBuffers && dpi == lastDpi && retains(layout)) return true;
        HRESULT hr = buffers(hwnd, w, h, static_cast<float>(dpi));
        if (SUCCEEDED(hr)) {
            ID2D1RenderTarget* rt = layered ? static_cast<ID2D1RenderTarget*>(software.Get()) : screen.Get();
            rt->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(0, 0.0f));
            hr = renderer.draw(rt, layout);
            HRESULT end = rt->EndDraw();
            if (SUCCEEDED(hr)) hr = end;
            if (SUCCEEDED(hr) && !layered) hr = chain->Present(0, 0);
            if (SUCCEEDED(hr) && !layered && (commit || newBuffers)) hr = graphics.composition->Commit();
            if (SUCCEEDED(hr) && layered) {
                POINT origin{};
                SIZE size{rect.right, rect.bottom};
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                if (!UpdateLayeredWindow(hwnd, nullptr, nullptr, &size, memory, &origin, 0, &blend, ULW_ALPHA))
                    hr = E_FAIL;
            }
        }
        if (SUCCEEDED(hr)) {
            lastLayout = layout;
            lastDpi = dpi;
            return true;
        }
        releaseDevice();
        // Device loss invalidates the shared generation. Other composition errors switch only this HWND.
        if (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_REMOVED) {
            if (!layered) graphics.resetDevice();
        } else if (!layered) {
            layered = true;
            LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                              (style & ~static_cast<LONG_PTR>(WS_EX_NOREDIRECTIONBITMAP)) | WS_EX_LAYERED);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
        }
    }
    return false;
}

void applyFramelessChrome(HWND hwnd, bool light) {
    BOOL dark = !light;
    DWORD ncrp = DWMNCRP_DISABLED, corner = DWMWCP_DONOTROUND, backdrop = DWMSBT_NONE;
    COLORREF border = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &ncrp, sizeof(ncrp));
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
}

HWND createFramelessPopup(HWND owner, const wchar_t* name, WNDPROC proc, DWORD style, RECT rect, void* state) {
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = proc;
    type.lpszClassName = name;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(style | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, name, L"", WS_POPUP, rect.left,
                           rect.top, rect.right - rect.left, rect.bottom - rect.top, owner, nullptr,
                           type.hInstance, state);
}

} // namespace qg
