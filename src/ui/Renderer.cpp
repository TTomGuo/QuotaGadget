#include "Renderer.h"
#include "GraphicsContext.h"
#include "platform/Handles.h"
#include <wincodec.h>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>

namespace qg {

namespace {
// D2D tessellates in layout coordinates. Translating an origin-centered path
// changes edge coverage at fractional DPI, so cache by glyph AND placement.
struct GlyphPath {
    Mark mark;
    float x, y;
    ComPtr<ID2D1PathGeometry> path;
};
using GlyphPaths = std::vector<GlyphPath>;

ID2D1PathGeometry* glyphPath(ID2D1Factory* factory, GlyphPaths& paths, Mark mark, float x, float y) {
    for (auto& entry : paths)
        if (entry.mark == mark && entry.x == x && entry.y == y) return entry.path.Get();
    ComPtr<ID2D1PathGeometry> path;
    check(factory->CreatePathGeometry(&path));
    ComPtr<ID2D1GeometrySink> sink;
    check(path->Open(&sink));
    const bool arrow = mark == Mark::Refresh;
    const bool eye = mark == Mark::Show || mark == Mark::Hide;
    const bool popOut = mark == Mark::Expand;
    if (popOut) {
        const auto corner = [&](float dx, float dy) {
            sink->AddArc({{x + dx, y + dy}, {1.4f, 1.4f}, 0,
                          D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
        };
        sink->BeginFigure({x, y - 3.6f}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine({x - 3.4f, y - 3.6f});
        corner(-4.8f, -2.2f);
        sink->AddLine({x - 4.8f, y + 3.4f});
        corner(-3.4f, 4.8f);
        sink->AddLine({x + 2.2f, y + 4.8f});
        corner(3.6f, 3.4f);
        sink->AddLine({x + 3.6f, y});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->BeginFigure({x - 0.4f, y + 0.4f}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine({x + 4.8f, y - 4.8f});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->BeginFigure({x + 1.4f, y - 4.8f}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine({x + 4.8f, y - 4.8f});
        sink->AddLine({x + 4.8f, y - 1.4f});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    } else if (arrow) {
        sink->BeginFigure({x + 4.8f, y - 2.7f}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc({{x + 4.7f, y + 3.0f},
                      {5.4f, 5.4f},
                      0,
                      D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                      D2D1_ARC_SIZE_LARGE});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->BeginFigure({x + 4.9f, y - 5.9f}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine({x + 4.9f, y - 2.1f});
        sink->AddLine({x + 1.1f, y - 2.1f});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    } else if (eye) {
        sink->BeginFigure({x - 5.6f, y}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddQuadraticBezier({{x, y - 6.6f}, {x + 5.6f, y}});
        sink->AddQuadraticBezier({{x, y + 6.6f}, {x - 5.6f, y}});
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (mark == Mark::Hide) {
            sink->BeginFigure({x - 4.6f, y + 4.2f}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine({x + 4.6f, y - 4.2f});
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
        }
    } else {
        constexpr float pi = std::numbers::pi_v<float>;
        for (int tooth = 0; tooth < 8; ++tooth) {
            for (int step = 0; step < 4; ++step) {
                const float angle = (static_cast<float>(tooth) + static_cast<float>(step) / 4) * pi / 4;
                float radius = (step == 1 || step == 2) ? 6.6f : 5.1f;
                D2D1_POINT_2F point{x + std::cos(angle) * radius, y + std::sin(angle) * radius};
                if (tooth == 0 && step == 0)
                    sink->BeginFigure(point, D2D1_FIGURE_BEGIN_HOLLOW);
                else
                    sink->AddLine(point);
            }
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    check(sink->Close());
    if (paths.size() == 64) paths.clear();
    return paths.emplace_back(mark, x, y, std::move(path)).path.Get();
}
void drawGlyph(ID2D1RenderTarget* target, ID2D1Factory* factory, GlyphPaths& paths, ID2D1SolidColorBrush* brush,
               ID2D1StrokeStyle* stroke, const Item& e) {
    const float x = e.rect.x + e.rect.w / 2, y = e.rect.y + e.rect.h / 2;
    auto line = [&](float x1, float y1, float x2, float y2, float thickness = 1.5f) {
        target->DrawLine({x + x1, y + y1}, {x + x2, y + y2}, brush, thickness, stroke);
    };
    if (e.mark == Mark::Back) {
        line(1.8f, -4.5f, -2.6f, 0);
        line(-2.6f, 0, 1.8f, 4.5f);
    } else if (e.mark == Mark::Close) {
        line(-3, -3, 3, 3);
        line(-3, 3, 3, -3);
    } else if (e.mark == Mark::Check) {
        line(-4.2f, .3f, -1.3f, 3.2f);
        line(-1.3f, 3.2f, 4.4f, -3.0f);
    } else if (e.mark == Mark::Collapse) {
        target->DrawRoundedRectangle(rounded({x - 5.5f, y - 3.0f, 11.0f, 6.0f}, 3.0f), brush, 1.35f, stroke);
        target->FillEllipse({{x - 2.3f, y}, 1.0f, 1.0f}, brush);
        line(0.2f, 0, 3.2f, 0, 1.35f);
    } else if (e.mark == Mark::Taskbar) {
        target->DrawRoundedRectangle(rounded({x - 5.5f, y - 4.2f, 11.0f, 8.4f}, 1.6f), brush, 1.35f, stroke);
        line(-5.1f, 1.3f, 5.1f, 1.3f, 1.25f);
        line(-3.4f, 2.75f, -0.4f, 2.75f, 1.5f);
    } else if (e.mark == Mark::Grip) {
        for (int i = -1; i <= 1; ++i)
            for (float dx : {-2.0f, 2.0f})
                target->FillEllipse({{x + dx, y + static_cast<float>(i) * 4}, 1, 1}, brush);
    } else {
        const auto mark = e.mark == Mark::Reset ? Mark::Refresh : e.mark;
        auto* path = glyphPath(factory, paths, mark, x, y);
        D2D1_MATRIX_3X2_F previous;
        target->GetTransform(&previous);
        const bool transformed = e.angle != 0 || e.mark == Mark::Reset;
        if (transformed) {
            auto transform = D2D1::Matrix3x2F::Rotation(e.angle, {x, y});
            if (e.mark == Mark::Reset)
                transform = D2D1::Matrix3x2F::Scale(-1, 1, {x, y}) * transform;
            target->SetTransform(transform * previous);
        }
        target->DrawGeometry(path, brush, mark == Mark::Expand ? 1.35f : e.mark == Mark::Gear ? 1.3f : 1.4f, stroke);
        if (mark == Mark::Show || mark == Mark::Hide)
            target->FillEllipse({{x, y}, 1.5f, 1.5f}, brush);
        else if (e.mark == Mark::Gear)
            target->DrawEllipse({{x, y}, 2.2f, 2.2f}, brush, 1.4f);
        if (transformed) target->SetTransform(previous);
    }
}
void drawArc(ID2D1RenderTarget* target, ID2D1Factory* factory, ID2D1SolidColorBrush* brush,
             ID2D1StrokeStyle* roundCaps, const Item& e, bool light) {
    if (e.sweep == 0 || e.radius <= 0) return;
    const float cx = e.rect.x + e.rect.w / 2, cy = e.rect.y + e.rect.h / 2;
    const auto point = [&](float degrees) {
        const auto angle = degrees * std::numbers::pi_v<float> / 180;
        return D2D1::Point2F(cx + e.radius * std::cos(angle), cy + e.radius * std::sin(angle));
    };
    const auto stroke = [&](float start, float sweep, D2D1_COLOR_F color) {
        brush->SetColor(color);
        // A Direct2D arc with coincident endpoints is empty.
        if (std::abs(sweep) >= 359.99f) {
            target->DrawEllipse({{cx, cy}, e.radius, e.radius}, brush, e.size);
            return;
        }
        ComPtr<ID2D1PathGeometry> path;
        check(factory->CreatePathGeometry(&path));
        ComPtr<ID2D1GeometrySink> sink;
        check(path->Open(&sink));
        sink->BeginFigure(point(start), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc({point(start + sweep), {e.radius, e.radius}, 0,
                      sweep > 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                      std::abs(sweep) > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        check(sink->Close());
        target->DrawGeometry(path.Get(), brush, e.size, roundCaps);
    };
    const auto degrees = std::abs(e.sweep);
    const auto active = e.fraction > 0 ? std::copysign(std::min(degrees, std::max(.5f, degrees * e.fraction)), e.sweep) : 0;
    if (active != e.sweep)
        stroke(e.angle + active, e.sweep - active, light ? D2D1::ColorF(0x0f172a, .12f) : D2D1::ColorF(0x545463));
    if (active != 0) stroke(e.angle, active, D2D1::ColorF(quotaGradient(light, e.fraction, true)));
}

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

struct GraphicsContext::Resources {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTypography> numbers;
    ComPtr<ID2D1StrokeStyle> stroke;
    GlyphPaths glyphs;
    struct FontKey {
        float size{};
        bool bold{};
        Align align{};
        bool mono{};
        bool operator==(const FontKey&) const = default;
    };
    const wchar_t* monoFamily = nullptr;
    std::vector<std::pair<FontKey, ComPtr<IDWriteTextFormat>>> fonts;
    struct TextEntry {
        FontKey font;
        float width{}, height{};
        bool wrap{};
        std::wstring text;
        ComPtr<IDWriteTextLayout> layout;
    };
    // Direct-mapped and bounded. Collisions replace a layout, never return the wrong one.
    std::array<TextEntry, 384> texts;
    struct Pixels {
        int id, size;
        ComPtr<IWICBitmap> bitmap;
    };
    std::vector<Pixels> icons;

    void initializeText() {
        if (!write)
            check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(write.GetAddressOf())));
        if (!numbers) {
            check(write->CreateTypography(&numbers));
            check(numbers->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1}));
        }
    }
    IDWriteTextFormat* textFormat(const FontKey& key) {
        const auto stored =
            std::find_if(fonts.begin(), fonts.end(), [&](const auto& entry) { return entry.first == key; });
        if (stored != fonts.end()) return stored->second.Get();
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
        return fonts.emplace_back(key, std::move(font)).second.Get();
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
    IDWriteTextLayout* textLayout(const Item& e) {
        const FontKey key{e.size, e.bold, e.align, e.mono};
        const auto hash = std::hash<std::wstring_view>{}(e.text) ^ std::hash<float>{}(e.rect.w);
        auto& slot = texts[hash % texts.size()];
        if (!slot.layout || slot.font != key || slot.width != e.rect.w || slot.height != e.rect.h ||
            slot.wrap != e.wrap || slot.text != e.text) {
            slot = {key, e.rect.w, e.rect.h, e.wrap, e.text, createTextLayout(e, key, e.rect.w, e.rect.h)};
        }
        return slot.layout.Get();
    }
    IWICBitmap* iconPixels(int id, int size) {
        for (auto& entry : icons)
            if (entry.id == id && entry.size == size) return entry.bitmap.Get();
        if (!wic) wic = imaging();
        auto source = id >= 201 ? png(wic.Get(), id) : tray(wic.Get(), id, size);
        ComPtr<IWICBitmapScaler> scaler;
        check(wic->CreateBitmapScaler(&scaler));
        check(scaler->Initialize(source.Get(), static_cast<UINT>(size), static_cast<UINT>(size),
                                 WICBitmapInterpolationModeFant));
        ComPtr<IWICFormatConverter> pixels;
        check(wic->CreateFormatConverter(&pixels));
        check(pixels->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                 0, WICBitmapPaletteTypeCustom));
        ComPtr<IWICBitmap> bitmap;
        check(wic->CreateBitmapFromSource(pixels.Get(), WICBitmapCacheOnLoad, &bitmap));
        if (icons.size() == 32) icons.clear();
        return icons.emplace_back(id, size, std::move(bitmap)).bitmap.Get();
    }
};

std::shared_ptr<GraphicsContext> GraphicsContext::acquire() {
    static std::weak_ptr<GraphicsContext> current;
    auto context = current.lock();
    if (!context) {
        context = std::make_shared<GraphicsContext>();
        context->resources = std::make_unique<Resources>();
        current = context;
    }
    return context;
}
GraphicsContext::~GraphicsContext() = default;

struct Renderer::State {
    GraphicsContext& graphics;
    explicit State(GraphicsContext& context) : graphics(context) {}
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    struct Icon {
        int id, size;
        ComPtr<ID2D1Bitmap> bitmap;
    };
    std::vector<Icon> icons;
    void attach(ID2D1RenderTarget* rt) {
        auto& shared = *graphics.resources;
        if (target.Get() == rt && brush && shared.stroke && shared.numbers) return;
        ComPtr<ID2D1Factory> factory;
        rt->GetFactory(&factory);
        if (factory.Get() != graphics.factory.Get()) throw Failure{D2DERR_WRONG_FACTORY};
        icons.clear();
        target = rt;
        check(rt->CreateSolidColorBrush(D2D1::ColorF(0xffffff), &brush));
        if (!shared.stroke) {
            auto style = D2D1::StrokeStyleProperties();
            style.startCap = style.endCap = D2D1_CAP_STYLE_ROUND;
            style.lineJoin = D2D1_LINE_JOIN_ROUND;
            check(graphics.factory->CreateStrokeStyle(style, nullptr, 0, &shared.stroke));
        }
        shared.initializeText();
    }
    void label(const Item& e) {
        if (e.text.empty() || e.rect.w <= 0 || e.rect.h <= 0) return;
        target->DrawTextLayout({e.rect.x, e.rect.y}, graphics.resources->textLayout(e), brush.Get(),
                               D2D1_DRAW_TEXT_OPTIONS_CLIP);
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
        const auto stored = std::find_if(icons.begin(), icons.end(), [&](const Icon& entry) {
            return entry.id == id && entry.size == size;
        });
        auto* iconBitmap = stored != icons.end() ? stored->bitmap.Get() : nullptr;
        if (!iconBitmap) {
            ComPtr<ID2D1Bitmap> created;
            check(target->CreateBitmapFromWicBitmap(graphics.resources->iconPixels(id, size),
                D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96),
                &created));
            iconBitmap = icons.emplace_back(id, size, std::move(created)).bitmap.Get();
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
                    drawArc(target.Get(), graphics.factory.Get(), brush.Get(), graphics.resources->stroke.Get(), e, light);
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
                    drawGlyph(target.Get(), graphics.factory.Get(), graphics.resources->glyphs, brush.Get(),
                              graphics.resources->stroke.Get(), e);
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

Renderer::Renderer() : graphics(GraphicsContext::acquire()) {}
Renderer::~Renderer() = default;
void Renderer::detach() {
    state.reset();
}
DWRITE_TEXT_METRICS Renderer::measureText(const Item& item, float width) {
    auto& shared = *graphics->resources;
    shared.initializeText();
    const GraphicsContext::Resources::FontKey key{item.size, item.bold, item.align, item.mono};
    auto layout = shared.createTextLayout(item, key, width, 65536.0f);
    DWRITE_TEXT_METRICS metrics{};
    check(layout->GetMetrics(&metrics));
    return metrics;
}
HRESULT Renderer::draw(ID2D1RenderTarget* rt, const Layout& layout) {
    if (!rt) return E_POINTER;
    try {
        if (!state) state = std::make_unique<State>(*graphics);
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
