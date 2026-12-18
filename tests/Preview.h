#pragma once
#ifdef _WIN32
#include "ui/Renderer.h"
#include <wincodec.h>
#include <wrl/client.h>
#else
#include "mac/RendererMac.h"
#include <array>
#endif

namespace qg {
#ifdef _WIN32
struct PreviewBitmap {
    std::shared_ptr<GraphicsContext> graphics = GraphicsContext::acquire();
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
    PreviewBitmap(float width, float height, float dpi);
    void save(const std::wstring& path, float dpi);
};

int checkExplorerIcon(const wchar_t* executable, const wchar_t* output);
void saveCapturePng(const std::wstring& path, UINT width, UINT height, UINT dpi, void* bgrx);
int renderAllPreviews(const std::wstring& directory);
#else
using PreviewPixel = std::array<uint8_t, 4>;
std::vector<PreviewPixel> renderCard(const Layout&, PreviewPixel backdrop = {});
int renderMacPreviews(const char* directory);
void testMacRenderer();
#endif
} // namespace qg
