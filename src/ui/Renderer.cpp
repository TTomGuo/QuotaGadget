// ui — Measure and paint retained items with device-aware Direct2D caches.
// UI apartment only. Shapes use DIPs until a physical-pixel hairline or bitmap is required.

#include "Renderer.h"
#include "platform/Handles.h"
#include <wincodec.h>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>

namespace qg {

namespace {
// Keep the provider silhouettes and the star's gradient legible on tinted rows in both palettes.
constexpr colors::Pair claudeGlyph{0x993818, 0xffc7a3};
constexpr float starTint = .40f;

// D2D tessellates in layout coordinates. Translating an origin-centered path
// changes edge coverage at fractional DPI, so placement is part of the geometry key.
struct Shape {
    Mark mark;
    float x, y, radius{}, start{}, sweep{};
    bool operator==(const Shape&) const = default;
};

using Paths = std::vector<std::pair<Shape, ComPtr<ID2D1PathGeometry>>>;

ID2D1PathGeometry* shapePath(ID2D1Factory* factory, Paths& paths, Shape shape) {
    for (const auto& [key, geometry] : paths)
        if (key == shape) return geometry.Get();
    const auto [mark, x, y, radius, start, sweep] = shape;
    ComPtr<ID2D1PathGeometry> path;
    check(factory->CreatePathGeometry(&path));
    ComPtr<ID2D1GeometrySink> sink;
    check(path->Open(&sink));
    auto point = [&](float dx, float dy) { return D2D1::Point2F(x + dx, y + dy); };
    auto begin = [&](float dx, float dy) { sink->BeginFigure(point(dx, dy), D2D1_FIGURE_BEGIN_HOLLOW); };
    auto line = [&](float dx, float dy) { sink->AddLine(point(dx, dy)); };
    auto end = [&] { sink->EndFigure(D2D1_FIGURE_END_OPEN); };
    if (mark == Mark::Arc) {
        const auto polar = [&](float degrees) {
            const float angle = degrees * std::numbers::pi_v<float> / 180;
            return point(radius * std::cos(angle), radius * std::sin(angle));
        };
        sink->BeginFigure(polar(start), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc({polar(start + sweep),
                      {radius, radius},
                      0,
                      sweep > 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                      std::abs(sweep) > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
        end();
    } else if (mark == Mark::Expand) {
        const auto corner = [&](float dx, float dy) {
            sink->AddArc(
                {{x + dx, y + dy}, {1.4f, 1.4f}, 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
        };
        begin(0, -3.6f);
        line(-3.4f, -3.6f);
        corner(-4.8f, -2.2f);
        line(-4.8f, 3.4f);
        corner(-3.4f, 4.8f);
        line(2.2f, 4.8f);
        corner(3.6f, 3.4f);
        line(3.6f, 0);
        end();
        begin(-0.4f, 0.4f);
        line(4.8f, -4.8f);
        end();
        begin(1.4f, -4.8f);
        line(4.8f, -4.8f);
        line(4.8f, -1.4f);
        end();
    } else if (mark == Mark::Refresh) {
        begin(4.8f, -2.7f);
        sink->AddArc(
            {point(4.7f, 3.0f), {5.4f, 5.4f}, 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE});
        end();
        begin(4.9f, -5.9f);
        line(4.9f, -2.1f);
        line(1.1f, -2.1f);
        end();
    } else if (mark == Mark::Show || mark == Mark::Hide) {
        begin(-5.6f, 0);
        sink->AddQuadraticBezier({{x, y - 6.6f}, {x + 5.6f, y}});
        sink->AddQuadraticBezier({{x, y + 6.6f}, {x - 5.6f, y}});
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (mark == Mark::Hide) {
            begin(-4.6f, 4.2f);
            line(4.6f, -4.2f);
            end();
        }
    } else {
        constexpr float pi = std::numbers::pi_v<float>;
        for (int i = 0; i < 32; ++i) {
            const float angle = (static_cast<float>(i) / 4) * pi / 4;
            const float toothRadius = i % 4 == 1 || i % 4 == 2 ? 6.6f : 5.1f;
            const auto vertex = point(std::cos(angle) * toothRadius, std::sin(angle) * toothRadius);
            if (i == 0)
                sink->BeginFigure(vertex, D2D1_FIGURE_BEGIN_HOLLOW);
            else
                sink->AddLine(vertex);
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    check(sink->Close());
    // Keep exact sweep keys without retaining historical quota values indefinitely.
    if (paths.size() >= 256) paths.clear();
    return paths.emplace_back(shape, std::move(path)).second.Get();
}

void drawGlyph(ID2D1RenderTarget* target, ID2D1Factory* factory, Paths& paths, ID2D1SolidColorBrush* brush,
               ID2D1StrokeStyle* stroke, const Item& item) {
    const float x = item.rect.x + item.rect.w / 2, y = item.rect.y + item.rect.h / 2;
    auto line = [&](float x1, float y1, float x2, float y2, float thickness = 1.5f) {
        target->DrawLine({x + x1, y + y1}, {x + x2, y + y2}, brush, thickness, stroke);
    };
    if (item.mark == Mark::Back) {
        line(1.8f, -4.5f, -2.6f, 0);
        line(-2.6f, 0, 1.8f, 4.5f);
    } else if (item.mark == Mark::Close) {
        line(-3, -3, 3, 3);
        line(-3, 3, 3, -3);
    } else if (item.mark == Mark::Check) {
        line(-4.2f, .3f, -1.3f, 3.2f);
        line(-1.3f, 3.2f, 4.4f, -3.0f);
    } else if (item.mark == Mark::Collapse) {
        target->DrawRoundedRectangle(rounded({x - 5.5f, y - 3.0f, 11.0f, 6.0f}, 3.0f), brush, 1.35f, stroke);
        target->FillEllipse({{x - 2.3f, y}, 1.0f, 1.0f}, brush);
        line(0.2f, 0, 3.2f, 0, 1.35f);
    } else if (item.mark == Mark::Taskbar) {
        target->DrawRoundedRectangle(rounded({x - 5.5f, y - 4.2f, 11.0f, 8.4f}, 1.6f), brush, 1.35f, stroke);
        line(-5.1f, 1.3f, 5.1f, 1.3f, 1.25f);
        line(-3.4f, 2.75f, -0.4f, 2.75f, 1.5f);
    } else if (item.mark == Mark::Grip) {
        for (int i = -1; i <= 1; ++i)
            for (float dx : {-2.0f, 2.0f})
                target->FillEllipse({{x + dx, y + static_cast<float>(i) * 4}, 1, 1}, brush);
    } else {
        const auto mark = item.mark == Mark::Reset ? Mark::Refresh : item.mark;
        auto* path = shapePath(factory, paths, {mark, x, y});
        D2D1_MATRIX_3X2_F previous;
        target->GetTransform(&previous);
        const bool transformed = item.angle != 0 || item.mark == Mark::Reset;
        if (transformed) {
            auto transform = D2D1::Matrix3x2F::Rotation(item.angle, {x, y});
            if (item.mark == Mark::Reset) transform = D2D1::Matrix3x2F::Scale(-1, 1, {x, y}) * transform;
            target->SetTransform(transform * previous);
        }
        target->DrawGeometry(path, brush,
                             mark == Mark::Expand      ? 1.35f
                             : item.mark == Mark::Gear ? 1.3f
                                                       : 1.4f,
                             stroke);
        if (mark == Mark::Show || mark == Mark::Hide)
            target->FillEllipse({{x, y}, 1.5f, 1.5f}, brush);
        else if (item.mark == Mark::Gear)
            target->DrawEllipse({{x, y}, 2.2f, 2.2f}, brush, 1.4f);
        if (transformed) target->SetTransform(previous);
    }
}

void drawArc(ID2D1RenderTarget* target, ID2D1Factory* factory, Paths& paths, ID2D1SolidColorBrush* brush,
             ID2D1StrokeStyle* roundCaps, const Item& item, bool light) {
    if (item.sweep == 0 || item.radius <= 0) return;
    const float cx = item.rect.x + item.rect.w / 2, cy = item.rect.y + item.rect.h / 2;
    const auto stroke = [&](float start, float sweep, D2D1_COLOR_F color) {
        brush->SetColor(color);
        // A Direct2D arc with coincident endpoints is empty.
        if (std::abs(sweep) >= 359.99f) {
            target->DrawEllipse({{cx, cy}, item.radius, item.radius}, brush, item.size);
            return;
        }
        auto path = shapePath(factory, paths, {Mark::Arc, cx, cy, item.radius, start, sweep});
        target->DrawGeometry(path, brush, item.size, roundCaps);
    };
    const auto degrees = std::abs(item.sweep);
    const auto active = item.fraction > 0
                            ? std::copysign(std::min(degrees, std::max(.5f, degrees * item.fraction)), item.sweep)
                            : 0;
    if (active != item.sweep)
        stroke(item.angle + active, item.sweep - active,
               light ? D2D1::ColorF(colors::lightArcTrack, static_cast<float>(colors::lightArcTrackAlpha))
                     : D2D1::ColorF(item.rgb.value_or(colors::darkArcTrack)));
    if (active != 0) stroke(item.angle, active, D2D1::ColorF(quotaGradient(light, item.fraction, true)));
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
    return frame;
}

ComPtr<IWICBitmapSource> tray(IWICImagingFactory* wic, int id, int size) {
    IconHandle icon(static_cast<HICON>(
        LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR)));
    if (!icon) throw Failure{HRESULT_FROM_WIN32(GetLastError())};
    ComPtr<IWICBitmap> bmp;
    check(wic->CreateBitmapFromHICON(icon.value, &bmp));
    return bmp;
}
} // namespace

struct GraphicsContext::Resources {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTypography> numbers;
    ComPtr<ID2D1StrokeStyle> stroke;
    Paths paths;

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

    // Keep two entries per bucket so a pair of colliding labels can coexist across paints.
    std::array<std::array<TextEntry, 2>, 192> texts;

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
        if (fonts.size() == 64) fonts.clear();
        return fonts.emplace_back(key, std::move(font)).second.Get();
    }

    ComPtr<IDWriteTextLayout> createTextLayout(const Item& item, const FontKey& key, float width, float height) {
        const auto length = static_cast<UINT32>(item.text.size());
        ComPtr<IDWriteTextLayout> layout;
        check(write->CreateTextLayout(item.text.data(), length, textFormat(key), width, height, &layout));
        if (item.wrap) {
            check(layout->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK));
            const DWRITE_TRIMMING trim{};
            check(layout->SetTrimming(&trim, nullptr));
        }
        check(layout->SetTypography(numbers.Get(), {0, length}));
        return layout;
    }

    IDWriteTextLayout* textLayout(const Item& item, float width, float height) {
        const FontKey key{item.size, item.bold, item.align, item.mono};
        const auto hash = std::hash<std::wstring_view>{}(item.text) ^ std::hash<float>{}(width) ^
                          (std::hash<float>{}(height) << 1);
        auto& bucket = texts[hash % texts.size()];
        for (const auto& slot : bucket)
            if (slot.layout && slot.font == key && slot.width == width && slot.height == height &&
                slot.wrap == item.wrap && slot.text == item.text)
                return slot.layout.Get();
        bucket[1] = std::move(bucket[0]);
        bucket[0] = {key, width, height, item.wrap, item.text, createTextLayout(item, key, width, height)};
        return bucket[0].layout.Get();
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
        check(pixels->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                 WICBitmapPaletteTypeCustom));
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
        check(rt->CreateSolidColorBrush(D2D1::ColorF(colors::white), &brush));
        if (!shared.stroke) {
            auto style = D2D1::StrokeStyleProperties();
            style.startCap = style.endCap = D2D1_CAP_STYLE_ROUND;
            style.lineJoin = D2D1_LINE_JOIN_ROUND;
            check(graphics.factory->CreateStrokeStyle(style, nullptr, 0, &shared.stroke));
        }
        shared.initializeText();
    }

    void label(const Item& item) {
        if (item.text.empty() || item.rect.w <= 0 || item.rect.h <= 0) return;
        target->DrawTextLayout({item.rect.x, item.rect.y},
                               graphics.resources->textLayout(item, item.rect.w, item.rect.h), brush.Get(),
                               D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void icon(const Item& item, bool light) {
        int id = item.mark == Mark::Codex         ? 201
                 : item.mark == Mark::Claude      ? 202
                 : item.mark == Mark::Antigravity ? 203
                 : item.mark == Mark::TrayDark    ? 102
                                                  : 103;
        float dpiX = 96, dpiY = 96;
        target->GetDpi(&dpiX, &dpiY);
        const int size = std::max(1, static_cast<int>(std::lround(item.rect.w * dpiX / 96)));
        const auto stored = std::find_if(icons.begin(), icons.end(),
                                         [&](const Icon& entry) { return entry.id == id && entry.size == size; });
        auto* iconBitmap = stored != icons.end() ? stored->bitmap.Get() : nullptr;
        if (!iconBitmap) {
            ComPtr<ID2D1Bitmap> created;
            check(target->CreateBitmapFromWicBitmap(
                graphics.resources->iconPixels(id, size),
                D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96),
                &created));
            if (icons.size() == 32) icons.clear();
            iconBitmap = icons.emplace_back(id, size, std::move(created)).bitmap.Get();
        }
        const auto rect = bounds(item.rect);
        if (item.mark == Mark::Antigravity || item.mark == Mark::TrayDark || item.mark == Mark::TrayLight)
            target->DrawBitmap(iconBitmap, rect, item.opacity);
        if (item.mark == Mark::Codex || item.mark == Mark::Claude || item.mark == Mark::Antigravity) {
            if (item.mark == Mark::Claude)
                brush->SetColor(D2D1::ColorF(claudeGlyph(light)));
            else if (item.mark == Mark::Antigravity)
                brush->SetColor(D2D1::ColorF(light ? colors::black : colors::white, starTint));
            else
                brush->SetColor(d2dColor(Ink::Primary, light));
            auto aa = target->GetAntialiasMode();
            target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
            target->FillOpacityMask(iconBitmap, brush.Get(), D2D1_OPACITY_MASK_CONTENT_GRAPHICS, &rect, nullptr);
            target->SetAntialiasMode(aa);
        }
    }

    void rowShadow(const Item& item, bool light) {
        // A few translucent fills keep the shadow on both Direct2D presentation paths.
        brush->SetColor(D2D1::ColorF(colors::black, colors::windowsShadowAlpha(light)));
        for (float spread : {4.0f, 2.5f, 1.0f}) {
            Rect rect{item.rect.x - spread, item.rect.y + 2 - spread, item.rect.w + 2 * spread,
                      item.rect.h + 2 * spread};
            target->FillRoundedRectangle(rounded(rect, item.radius + spread), brush.Get());
        }
        // Occlude sibling text while the lifted row crosses it.
        auto base = d2dColor(Ink::Glass, light);
        base.a = 1;
        brush->SetColor(base);
        target->FillRoundedRectangle(rounded(item.rect, item.radius), brush.Get());
    }

    void paint(const Layout& layout) {
        const bool light = layout.light;
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (layout.glass) {
            auto glass = d2dColor(layout.glassInk, light);
            // A nonzero alpha keeps the rounded card hit-testable on both Windows presentation paths.
            if (layout.glassOpacity) glass.a = std::max(colors::hitTestAlpha, *layout.glassOpacity);
            brush->SetOpacity(1);
            brush->SetColor(glass);
            target->FillRoundedRectangle(rounded({0, 0, layout.width, layout.height}, layout.cornerRadius),
                                         brush.Get());
        }
        bool clipped = false;
        try {
            for (const auto& item : layout.items) {
                if (item.clipped != clipped) {
                    if (item.clipped)
                        target->PushAxisAlignedClip(bounds(layout.viewport), D2D1_ANTIALIAS_MODE_ALIASED);
                    else
                        target->PopAxisAlignedClip();
                    clipped = item.clipped;
                }
                if (clipped && (item.rect.y + item.rect.h < layout.viewport.y ||
                                item.rect.y > layout.viewport.y + layout.viewport.h ||
                                item.rect.x + item.rect.w < layout.viewport.x ||
                                item.rect.x > layout.viewport.x + layout.viewport.w))
                    continue;
                brush->SetColor(item.rgb ? D2D1::ColorF(*item.rgb) : d2dColor(item.ink, light));
                brush->SetOpacity(item.opacity);
                switch (item.mark) {
                case Mark::Text:
                    label(item);
                    break;
                case Mark::Arc:
                    drawArc(target.Get(), graphics.factory.Get(), graphics.resources->paths, brush.Get(),
                            graphics.resources->stroke.Get(), item, light);
                    break;
                case Mark::Outline:
                    target->DrawRoundedRectangle(rounded(item.rect, item.radius), brush.Get(), item.size);
                    break;
                case Mark::Hairline: {
                    float dpiX, dpiY;
                    target->GetDpi(&dpiX, &dpiY);
                    const float pixel = 96.f / dpiY;
                    const float y = std::round(item.rect.y / pixel) * pixel;
                    target->FillRectangle({item.rect.x, y, item.rect.x + item.rect.w, y + pixel}, brush.Get());
                    break;
                }
                case Mark::Box:
                    target->FillRoundedRectangle(rounded(item.rect, item.radius), brush.Get());
                    break;
                case Mark::Shadow:
                    rowShadow(item, light);
                    break;
                case Mark::Codex:
                case Mark::Claude:
                case Mark::Antigravity:
                case Mark::TrayDark:
                case Mark::TrayLight:
                    icon(item, light);
                    break;
                default:
                    drawGlyph(target.Get(), graphics.factory.Get(), graphics.resources->paths, brush.Get(),
                              graphics.resources->stroke.Get(), item);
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
    DWRITE_TEXT_METRICS metrics{};
    check(shared.textLayout(item, width, 65536.0f)->GetMetrics(&metrics));
    return metrics;
}

TextExtent measureGadgetText(const Item& item, float width) {
    const auto metrics = Renderer{}.measureText(item, width);
    return {metrics.widthIncludingTrailingWhitespace, metrics.height};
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
