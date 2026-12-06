#include "RenderGraphics.h"
#include "platform/Handles.h"
#include <windows.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>

namespace qg {

using Microsoft::WRL::ComPtr;

namespace {
ComPtr<IWICImagingFactory> imaging() {
    ComPtr<IWICImagingFactory> wic;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
    return wic;
}
ComPtr<IWICBitmapSource> png(IWICImagingFactory* wic, int id) {
    const HMODULE module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!resource) throw Failure{HRESULT_FROM_WIN32(GetLastError())};
    auto bytes = static_cast<BYTE*>(LockResource(LoadResource(module, resource)));
    if (!bytes) throw Failure{E_FAIL};
    ComPtr<IWICStream> stream;
    check(wic->CreateStream(&stream));
    check(stream->InitializeFromMemory(bytes, SizeofResource(module, resource)));
    ComPtr<IWICBitmapDecoder> decoder;
    check(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder));
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0, &frame));
    ComPtr<IWICBitmapSource> source;
    check(frame.As(&source));
    return source;
}
ComPtr<IWICBitmapSource> tray(IWICImagingFactory* wic, int id, int size) {
    IconHandle icon(static_cast<HICON>(
        LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR)));
    if (!icon) throw Failure{HRESULT_FROM_WIN32(GetLastError())};
    ComPtr<IWICBitmap> bmp;
    const HRESULT hr = wic->CreateBitmapFromHICON(icon.value, &bmp);
    check(hr);
    ComPtr<IWICBitmapSource> source;
    check(bmp.As(&source));
    return source;
}
} // namespace

struct Renderer::State {
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1StrokeStyle> stroke;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTypography> numbers;
    struct FontKey {
        float size{};
        bool bold{};
        Align align{};
        bool mono{};
        bool operator==(const FontKey&) const = default;
    };
    struct CachedResource {
        FontKey font;
        float width{};
        float height{};
        bool wrap{};
        int iconId{};
        int iconSize{};
        std::wstring text;
        ComPtr<IUnknown> resource;
    };
    const wchar_t* monoFamily = nullptr;
    std::vector<CachedResource> fonts;
    std::vector<CachedResource> texts;
    std::vector<CachedResource> icons;

    void initializeText() {
        if (!write)
            check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(write.GetAddressOf())));
        if (!numbers) {
            check(write->CreateTypography(&numbers));
            check(numbers->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1}));
        }
    }
    void attach(ID2D1RenderTarget* rt) {
        if (target.Get() == rt && brush && stroke && write && numbers) return;
        icons.clear();
        brush.Reset();
        stroke.Reset();
        factory.Reset();
        target = rt;
        rt->GetFactory(&factory);
        check(rt->CreateSolidColorBrush(D2D1::ColorF(0xffffff), &brush));
        auto style = D2D1::StrokeStyleProperties();
        style.startCap = style.endCap = D2D1_CAP_STYLE_ROUND;
        style.lineJoin = D2D1_LINE_JOIN_ROUND;
        check(factory->CreateStrokeStyle(style, nullptr, 0, &stroke));
        initializeText();
        if (!wic) wic = imaging();
    }
    IDWriteTextFormat* textFormat(const FontKey& key) {
        const auto stored =
            std::find_if(fonts.begin(), fonts.end(), [&](const auto& entry) { return entry.font == key; });
        if (stored != fonts.end()) return static_cast<IDWriteTextFormat*>(stored->resource.Get());
        ComPtr<IDWriteTextFormat> font;
        if (key.mono && !monoFamily) {
            ComPtr<IDWriteFontCollection> families;
            check(write->GetSystemFontCollection(&families));
            monoFamily = L"Segoe UI Variable Text";
            for (auto name : {L"Cascadia Mono", L"Consolas"}) {
                UINT32 index{};
                BOOL exists{};
                check(families->FindFamilyName(name, &index, &exists));
                if (exists) {
                    monoFamily = name;
                    break;
                }
            }
        }
        check(write->CreateTextFormat(key.mono ? monoFamily : L"Segoe UI Variable Text", nullptr,
                                      key.bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, key.size, L"en-US",
                                      &font));
        check(font->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        check(font->SetTextAlignment(key.align == Align::Left    ? DWRITE_TEXT_ALIGNMENT_LEADING
                                     : key.align == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                               : DWRITE_TEXT_ALIGNMENT_CENTER));
        check(font->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
        ComPtr<IDWriteInlineObject> ellipsis;
        check(write->CreateEllipsisTrimmingSign(font.Get(), &ellipsis));
        const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        check(font->SetTrimming(&trim, ellipsis.Get()));
        auto& storedFont = fonts.emplace_back();
        storedFont.font = key;
        auto* result = font.Get();
        storedFont.resource = std::move(font);
        return result;
    }
    ComPtr<IDWriteTextLayout> createTextLayout(const Item& e, const FontKey& key, float width, float height) {
        const auto length = static_cast<UINT32>(e.text.size());
        ComPtr<IDWriteTextLayout> layout;
        check(write->CreateTextLayout(e.text.data(), length, textFormat(key), width, height, &layout));
        if (e.wrap) {
            check(layout->SetWordWrapping(DWRITE_WORD_WRAPPING_CHARACTER));
            const DWRITE_TRIMMING trim{};
            check(layout->SetTrimming(&trim, nullptr));
        }
        check(layout->SetTypography(numbers.Get(), {0, length}));
        return layout;
    }
    void label(const Item& e) {
        if (e.text.empty() || e.rect.w <= 0 || e.rect.h <= 0) return;
        const FontKey key{e.size, e.bold, e.align, e.mono};
        const auto stored = std::find_if(texts.begin(), texts.end(), [&](const CachedResource& entry) {
            return entry.font == key && entry.width == e.rect.w && entry.height == e.rect.h &&
                   entry.wrap == e.wrap && entry.text == e.text;
        });
        auto* layout = stored != texts.end() ? static_cast<IDWriteTextLayout*>(stored->resource.Get()) : nullptr;
        if (!layout) {
            if (texts.size() >= 384) texts.clear();
            auto created = createTextLayout(e, key, e.rect.w, e.rect.h);
            layout = created.Get();
            texts.push_back({key, e.rect.w, e.rect.h, e.wrap, 0, 0, e.text, std::move(created)});
        }
        target->DrawTextLayout({e.rect.x, e.rect.y}, layout, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void icon(const Item& e, bool light) {
        int id = e.mark == Mark::Codex         ? 201
                 : e.mark == Mark::Claude      ? 202
                 : e.mark == Mark::Antigravity ? 203
                 : e.mark == Mark::TrayDark    ? 102
                                               : 103;
        float dpiX = 96, dpiY = 96;
        target->GetDpi(&dpiX, &dpiY);
        const int size = std::max(1, static_cast<int>(std::lround(e.rect.w * dpiX / 96)));
        const auto stored = std::find_if(icons.begin(), icons.end(), [&](const auto& entry) {
            return entry.iconId == id && entry.iconSize == size;
        });
        auto* iconBitmap = stored != icons.end() ? static_cast<ID2D1Bitmap*>(stored->resource.Get()) : nullptr;
        if (!iconBitmap) {
            ComPtr<ID2D1Bitmap> created;
            auto source = id >= 201 ? png(wic.Get(), id) : tray(wic.Get(), id, size);
            ComPtr<IWICBitmapScaler> scaler;
            check(wic->CreateBitmapScaler(&scaler));
            check(scaler->Initialize(source.Get(), static_cast<UINT>(size), static_cast<UINT>(size),
                                     WICBitmapInterpolationModeFant));
            ComPtr<IWICFormatConverter> pixels;
            check(wic->CreateFormatConverter(&pixels));
            check(pixels->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0, WICBitmapPaletteTypeCustom));
            check(target->CreateBitmapFromWicBitmap(
                pixels.Get(),
                D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96),
                &created));
            iconBitmap = created.Get();
            auto& storedIcon = icons.emplace_back();
            storedIcon.iconId = id;
            storedIcon.iconSize = size;
            storedIcon.resource = std::move(created);
        }
        const auto r = bounds(e.rect);
        if (e.mark == Mark::Codex) {
            brush->SetColor(d2dColor(Ink::Primary, light));
            auto aa = target->GetAntialiasMode();
            target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
            target->FillOpacityMask(iconBitmap, brush.Get(), D2D1_OPACITY_MASK_CONTENT_GRAPHICS, &r, nullptr);
            target->SetAntialiasMode(aa);
        } else
            target->DrawBitmap(iconBitmap, r, e.opacity);
    }
    void rowShadow(const Item& e, bool light) {
        // A few translucent fills keep the shadow on both Direct2D presentation paths.
        brush->SetColor(D2D1::ColorF(0x000000, light ? .028f : .065f));
        for (float spread : {4.0f, 2.5f, 1.0f}) {
            Rect r{e.rect.x - spread, e.rect.y + 2 - spread, e.rect.w + 2 * spread, e.rect.h + 2 * spread};
            target->FillRoundedRectangle(rounded(r, e.radius + spread), brush.Get());
        }
        // Occlude sibling text while the lifted row crosses it.
        auto base = d2dColor(Ink::Glass, light);
        base.a = 1;
        brush->SetColor(base);
        target->FillRoundedRectangle(rounded(e.rect, e.radius), brush.Get());
    }
    void paint(const Layout& layout) {
        const bool light = layout.light;
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (layout.glass) {
            auto glass = d2dColor(layout.glassInk, light);
            // A nonzero alpha keeps the rounded card hit-testable on both Windows presentation paths.
            if (layout.glassOpacity) glass.a = std::max(1.0f / 255.0f, *layout.glassOpacity);
            brush->SetOpacity(1);
            brush->SetColor(glass);
            target->FillRoundedRectangle(rounded({0, 0, layout.width, layout.height}, layout.cornerRadius),
                                         brush.Get());
        }
        bool clipped = false;
        try {
            for (const auto& e : layout.items) {
                if (e.clipped != clipped) {
                    if (e.clipped)
                        target->PushAxisAlignedClip(bounds(layout.viewport), D2D1_ANTIALIAS_MODE_ALIASED);
                    else
                        target->PopAxisAlignedClip();
                    clipped = e.clipped;
                }
                if (clipped &&
                    (e.rect.y + e.rect.h < layout.viewport.y || e.rect.y > layout.viewport.y + layout.viewport.h ||
                     e.rect.x + e.rect.w < layout.viewport.x || e.rect.x > layout.viewport.x + layout.viewport.w))
                    continue;
                brush->SetColor(e.rgb ? D2D1::ColorF(*e.rgb) : d2dColor(e.ink, light));
                brush->SetOpacity(e.opacity);
                switch (e.mark) {
                case Mark::Text:
                    label(e);
                    break;
                case Mark::Arc:
                    drawArc(target.Get(), factory.Get(), brush.Get(), stroke.Get(), e, light);
                    break;
                case Mark::Box:
                    target->FillRoundedRectangle(rounded(e.rect, e.radius), brush.Get());
                    break;
                case Mark::Shadow:
                    rowShadow(e, light);
                    break;
                case Mark::Codex:
                case Mark::Claude:
                case Mark::Antigravity:
                case Mark::TrayDark:
                case Mark::TrayLight:
                    icon(e, light);
                    break;
                default:
                    drawGlyph(target.Get(), factory.Get(), brush.Get(), stroke.Get(), e);
                    break;
                }
            }
        } catch (...) {
            if (clipped) target->PopAxisAlignedClip();
            throw;
        }
        if (clipped) target->PopAxisAlignedClip();
    }
};

Renderer::Renderer() = default;
Renderer::~Renderer() = default;
void Renderer::detach() {
    state.reset();
}
DWRITE_TEXT_METRICS Renderer::measureText(const Item& item, float width) {
    if (!state) state = std::make_unique<State>();
    state->initializeText();
    const State::FontKey key{item.size, item.bold, item.align, item.mono};
    auto layout = state->createTextLayout(item, key, width, 65536.0f);
    DWRITE_TEXT_METRICS metrics{};
    check(layout->GetMetrics(&metrics));
    return metrics;
}
HRESULT Renderer::draw(ID2D1RenderTarget* rt, const Layout& layout) {
    if (!rt) return E_POINTER;
    try {
        if (!state) state = std::make_unique<State>();
        state->attach(rt);
        state->paint(layout);
        return S_OK;
    } catch (const Failure& error) {
        return error.hr;
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
}

} // namespace qg
