#include "Preview.h"
#include "PreviewScenes.h"
#include "platform/AppInstall.h"
#include "platform/FileSystem.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace qg {

using Microsoft::WRL::ComPtr;

namespace {
ComPtr<IWICImagingFactory> imaging() {
    ComPtr<IWICImagingFactory> wic;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
    return wic;
}
void writePng(IWICImagingFactory* wic, IWICBitmap* bitmap, const std::wstring& path, float dpi) {
    ComPtr<IWICStream> stream;
    check(wic->CreateStream(&stream));
    check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;
    check(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    check(encoder->CreateNewFrame(&frame, nullptr));
    check(frame->Initialize(nullptr));
    UINT w = 0, h = 0;
    check(bitmap->GetSize(&w, &h));
    check(frame->SetSize(w, h));
    check(frame->SetResolution(dpi, dpi));
    auto format = GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&format));
    check(frame->WriteSource(bitmap, nullptr));
    check(frame->Commit());
    check(encoder->Commit());
}
} // namespace

PreviewBitmap::PreviewBitmap(float width, float height, float dpi) try : wic(imaging()) {
    check(graphics->initFactory());
    const auto scale = dpi / 96;
    check(wic->CreateBitmap(static_cast<UINT>(std::ceil(width * scale)), static_cast<UINT>(std::ceil(height * scale)),
                            GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap));
    check(bitmap->SetResolution(dpi, dpi));
    check(graphics->factory->CreateWicBitmapRenderTarget(
        bitmap.Get(),
        D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                     D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                     dpi, dpi),
        &target));
} catch (Failure) {
    throw std::runtime_error("Could not create offscreen Direct2D bitmap");
}
void PreviewBitmap::save(const std::wstring& path, float dpi) {
    target.Reset();
    writePng(wic.Get(), bitmap.Get(), path, dpi);
}

namespace {
void savePreviewPng(Renderer& renderer, const Layout& layout, const std::wstring& path,
                    const Layout* popup = nullptr, D2D1_POINT_2F offset = {}, float dpi = 192) {
    const float x = std::min(0.0f, offset.x), y = std::min(0.0f, offset.y);
    const float width = std::max(layout.width, popup ? offset.x + popup->width : 0) - x;
    const float height = std::max(layout.height, popup ? offset.y + popup->height : 0) - y;
    PreviewBitmap image(width, height, dpi);
    auto& target = image.target;
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0));
    // Composite the glass over a neutral desktop while keeping the corners transparent.
    ComPtr<ID2D1SolidColorBrush> backdrop;
    check(target->CreateSolidColorBrush(
        d2dColor(layout.light ? Ink::LightTaskbar : Ink::DarkTaskbar, layout.light), &backdrop));
    target->SetTransform(D2D1::Matrix3x2F::Translation(-x, -y));
    target->FillRoundedRectangle(rounded({0, 0, layout.width, layout.height}, layout.cornerRadius), backdrop.Get());
    auto hr = renderer.draw(target.Get(), layout);
    if (SUCCEEDED(hr) && popup) {
        target->SetTransform(D2D1::Matrix3x2F::Translation(offset.x - x, offset.y - y));
        const auto shape = popup->glass
                               ? rounded({0, 0, popup->width, popup->height}, popup->cornerRadius)
                               : rounded(popup->items.front().rect, popup->items.front().radius);
        target->FillRoundedRectangle(shape, backdrop.Get());
        hr = renderer.draw(target.Get(), *popup);
    }
    check(target->EndDraw());
    check(hr);
    renderer.detach();
    image.save(path, dpi);
}

void saveOpacityShowcase(Renderer& renderer, const std::wstring& path) {
    AppConfig config;
    View view;
    populatePreviewSample(config, view);
    config.theme = "dark";
    view.face = Face::Settings;
    const auto settings = makeLayout(config, view);
    view.face = Face::Gadget;
    const auto cardHeight = makeLayout(config, view).height;
    constexpr float dpi = 192, margin = 24, column = normalCardWidth + margin, caption = 28;
    const float row = cardHeight + caption + 12;
    const float settingsX = margin + 2 * column;
    const float width = settingsX + settings.width + margin;
    const float height = 2 * margin + std::max(2 * row - 12, settings.height);
    PreviewBitmap image(width, height, dpi);
    auto& target = image.target;
    target->BeginDraw();
    // A continuous desktop gradient makes the boundary of each translucent card visible.
    const D2D1_GRADIENT_STOP stops[]{{0, D2D1::ColorF(0x254862)}, {.5f, D2D1::ColorF(0x356a78)},
                                     {1, D2D1::ColorF(0x493c65)}};
    ComPtr<ID2D1GradientStopCollection> colors;
    check(target->CreateGradientStopCollection(stops, ARRAYSIZE(stops), &colors));
    ComPtr<ID2D1LinearGradientBrush> sky;
    check(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {width, height}),
                                             colors.Get(), &sky));
    target->FillRectangle({0, 0, width, height}, sky.Get());
    ComPtr<ID2D1SolidColorBrush> ridge;
    check(target->CreateSolidColorBrush(D2D1::ColorF(0x91b5ad, .22f), &ridge));
    target->FillEllipse(D2D1::Ellipse({-110, height}, width * .82f, height * .73f), ridge.Get());
    ridge->SetColor(D2D1::ColorF(0x132d4c, .35f));
    target->FillEllipse(D2D1::Ellipse({width, height + 70}, width * .95f, height * .57f), ridge.Get());

    int i = 0;
    for (int opacity : {0, 45, 88, 100}) {
        config.opacity = opacity;
        const float x = margin + (i % 2) * column;
        const float y = margin + (i / 2) * row;
        Layout label;
        label.glass = false;
        Item& text = label.items.emplace_back();
        text.mark = Mark::Text;
        text.rect = {0, 0, column, caption};
        text.ink = Ink::White;
        text.bold = true;
        text.size = 15;
        text.text = std::to_wstring(opacity) + (opacity == 88 ? L"% · Default" : L"%");
        target->SetTransform(D2D1::Matrix3x2F::Translation(x, y));
        check(renderer.draw(target.Get(), label));
        target->SetTransform(D2D1::Matrix3x2F::Translation(x, y + caption));
        check(renderer.draw(target.Get(), makeLayout(config, view)));
        ++i;
    }
    target->SetTransform(D2D1::Matrix3x2F::Translation(settingsX, (height - settings.height) / 2));
    check(renderer.draw(target.Get(), settings));
    check(target->EndDraw());
    renderer.detach();
    image.save(path, dpi);
}

void saveTooltipPreview(Renderer& renderer, const AppConfig& config, View view,
                        const std::wstring& path) {
    view.hoveredRow = 1;
    const auto card = makeLayout(config, view);
    const auto popup = makeAccountHoverLayout(config.rows[1], view);
    const auto pixels = [](float dip) { return static_cast<LONG>(std::ceil(dip * 2)); };
    const LONG x = 200, y = 200;
    const auto slot = detailRegionRect(card, 1).value();
    const ScreenEdges<LONG> owner{x + pixels(slot.x), y, x + pixels(slot.x + slot.w), y + pixels(card.height)};
    const auto origin = placeTooltipOrigin(owner, {0, 0, 2000, 1600}, {}, pixels(popup.width), pixels(popup.height),
                                           pixels(8), TooltipPlacement::HorizontalBar);
    savePreviewPng(renderer, card, path, &popup, {(origin.x - x) / 2.0f, (origin.y - y) / 2.0f});
}
} // namespace

int checkExplorerIcon(const wchar_t* executable, const wchar_t* output) {
    constexpr UINT side = 256;
    try {
        const auto executablePath = normalizeFullPath(executable);
        ComPtr<IShellItemImageFactory> item;
        check(SHCreateItemFromParsingName(executablePath.c_str(), nullptr, IID_PPV_ARGS(&item)));
        UniqueHandle<HBITMAP, DeleteObject> image;
        check(item->GetImage({side, side}, SIIGBF_ICONONLY, &image.value));
        auto wic = imaging();
        ComPtr<IWICBitmap> bitmap;
        check(wic->CreateBitmapFromHBITMAP(image.value, nullptr, WICBitmapUsePremultipliedAlpha, &bitmap));
        const auto outputPath = normalizeFullPath(output);
        createDirectories(parentPath(outputPath));
        writePng(wic.Get(), bitmap.Get(), outputPath, 96);
        UINT width{}, height{};
        check(bitmap->GetSize(&width, &height));
        if (width != side || height != side) {
            std::fprintf(stderr, "FAIL Explorer returned %u x %u instead of 256 x 256\n", width, height);
            return 1;
        }
        std::vector<BYTE> pixels(side * side * 4);
        check(bitmap->CopyPixels(nullptr, side * 4, static_cast<UINT>(pixels.size()), pixels.data()));
        const auto pixel = [&](UINT x, UINT y) { return &pixels[(y * side + x) * 4]; };
        const auto blueArc = [](const BYTE* p) { return p[3] >= 240 && p[0] > p[2] + 80; };
        const auto* jewel = pixel(128, 128);
        // The Shell's gray fallback frame can span 256 px around a tiny centered icon.
        // Check the opaque tile on each axis and the blue arc well outside that center.
        if (pixel(32, 128)[3] < 240 || pixel(224, 128)[3] < 240 ||
            pixel(128, 32)[3] < 240 || pixel(128, 224)[3] < 240 ||
            !blueArc(pixel(40, 128)) || !blueArc(pixel(128, 40)) ||
            jewel[0] < 220 || jewel[1] < 220 || jewel[2] < 220 || jewel[3] < 240) {
            std::fputs("FAIL Explorer 256 px icon lacks the full-size tile, blue gauge or white jewel\n", stderr);
            return 1;
        }
        std::puts("PASS Explorer 256 px icon with full-size tile, blue gauge and white jewel");
        return 0;
    } catch (Failure failure) {
        std::fprintf(stderr, "FAIL Explorer icon extraction or PNG export (HRESULT 0x%08lX)\n",
                     static_cast<unsigned long>(failure.hr));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL Explorer icon extraction or PNG export (%s)\n", error.what());
    }
    return 1;
}

static Layout makeIconSheetLayout() {
    Layout sheet;
    sheet.width = 336;
    sheet.height = 196;
    sheet.cornerRadius = 12;
    for (int theme = 0; theme < 2; ++theme) {
        const float top = theme == 0 ? 0.0f : 98.0f;
        Item bg;
        bg.mark = Mark::Box;
        bg.rect = {4, top + 4, 328, 90};
        bg.radius = 8;
        bg.ink = theme ? Ink::LightTaskbar : Ink::DarkTaskbar;
        sheet.items.push_back(bg);
        const Ink ink = theme ? Ink::DarkInk : Ink::LightInk;
        Item heading;
        heading.mark = Mark::Text;
        heading.rect = {12, top + 3, 300, 18};
        heading.ink = ink;
        heading.size = 10;
        heading.bold = true;
        heading.text = theme ? L"Light taskbar" : L"Dark taskbar";
        sheet.items.push_back(heading);
        const int sizes[] = {48, 32, 24, 16};
        const float centers[] = {48, 128, 208, 288};
        for (int j = 0; j < 4; ++j) {
            const float side = static_cast<float>(sizes[j]) / 2;
            Item icon;
            icon.mark = theme ? Mark::TrayLight : Mark::TrayDark;
            icon.rect = {centers[j] - side / 2, top + 47 - side / 2, side, side};
            sheet.items.push_back(icon);
            Item size;
            size.mark = Mark::Text;
            size.rect = {centers[j] - 26, top + 69, 52, 18};
            size.ink = ink;
            size.size = 9;
            size.align = Align::Center;
            size.text = std::to_wstring(sizes[j]) + L" px";
            sheet.items.push_back(std::move(size));
        }
    }
    return sheet;
}

int renderAllPreviews(const std::wstring& directory) {
    try {
        createDirectories(directory);
        Renderer renderer;
        View view;
        AppConfig config;
        populatePreviewSample(config, view);
        for (bool light : {false, true}) {
            view.light = light;
            const std::wstring prefix = light ? L"light-" : L"dark-";
            view.face = Face::Gadget;
            for (bool compact : {false, true}) {
                config.compact = compact;
                auto name = prefix + (compact ? L"compact.png" : L"radial.png");
                const auto card = makeLayout(config, view);
                savePreviewPng(renderer, card, joinPath(directory, name));
                if (!compact) {
                    if (!CopyFileW(joinPath(directory, name).c_str(),
                                   joinPath(directory, prefix + L"card.png").c_str(), FALSE)) return 1;
                    view.setPointer({Action::Settings, -1, {}});
                    savePreviewPng(renderer, makeLayout(config, view), joinPath(directory, prefix + L"radial-hover.png"));
                    view.setPointer({});
                } else {
                    saveTooltipPreview(renderer, config, view, joinPath(directory, prefix + L"tooltip-compact.png"));
                }
            }
            const auto capture = [&](std::wstring_view name, const AppConfig& sample, const View& state) {
                savePreviewPng(renderer, makeLayout(sample, state),
                               joinPath(directory, prefix + L"192-" + std::wstring(name) + L".png"));
            };
            AppConfig sample;
            sample.rows = config.rows;
            auto state = view;
            for (bool compact : {false, true}) {
                sample.compact = compact;
                const std::wstring mode = compact ? L"compact-" : L"normal-";
                capture(mode + L"fresh", sample, state);
                for (auto& row : sample.rows) {
                    row.quota.fetchedEpoch = state.now - 30;
                    row.quota.error = "Offline. Could not reach the quota service.";
                }
                capture(mode + L"failed-30s", sample, state);
                if (compact) savePreviewPng(renderer, makeAccountHoverLayout(sample.rows.back(), state),
                    joinPath(directory, prefix + L"192-detail-failed.png"));
                for (auto& row : sample.rows) {
                    row.quota.fetchedEpoch = state.now - 901;
                    row.quota.error.clear();
                }
                capture(mode + L"stale-901s", sample, state);
                sample.rows = config.rows;
                state.focus = {Action::Detail, 2, {}};
                capture(mode + L"focus", sample, state);
                state.focus = {};
            }
            sample.setDisplayStyle(DisplayStyle::Taskbar);
            capture(L"taskbar-rest", sample, state);
            sample.rows.back().quota.error = "Offline";
            capture(L"taskbar-failed", sample, state);
            sample.rows.back().quota.error.clear();
            sample.rows.back().quota.fetchedEpoch -= 901;
            capture(L"taskbar-stale", sample, state);
            sample.rows = config.rows;
            state.hovered = true;
            state.setPointer({Action::Detail, 2, {}});
            capture(L"taskbar-hover", sample, state);
            savePreviewPng(renderer, makeAccountHoverLayout(sample.rows.back(), state, true),
                           joinPath(directory, prefix + L"192-detail-antigravity.png"));
            state = view;
            savePreviewPng(renderer, makeMenuBarLayout(sample, state),
                           joinPath(directory, prefix + L"192-menu-bar.png"));
            auto& windows = sample.rows.back().quota.windows;
            windows = {{"Gemini Week", 26, 0}, {"Claude Week", 79, 0}};
            capture(L"taskbar-claude-21", sample, state);
            windows = {{"Claude Week", 94, 0}};
            capture(L"taskbar-missing-gemini", sample, state);
            state.barFlyout = true;
            windows = {{"Claude 5h", 83, state.now + 3120}, {"Claude Week", 94, state.now + 342000}};
            capture(L"flyout-missing-gemini", sample, state);
            sample.rows = config.rows;
            capture(L"flyout", sample, state);
            state.setFace(Face::Settings);
            sample.theme = light ? "light" : "dark";
            capture(L"settings-idle", sample, state);
            sample.rows.pop_back();
            state.undoCount = 1;
            state.status = L"Removed orbit.";
            state.manualUpdateFeedback = true;
            state.appUpdateStatus = L"Up to date";
            capture(L"settings-undo-success", sample, state);
            const Hit update{Action::UpdateApp, -1, {}};
            state.setPointer(update);
            capture(L"settings-success-hover", sample, state);
            state.setPointer(update, update);
            capture(L"settings-success-pressed", sample, state);
            state.setPointer({});
            state.focus = {Action::SetOpacity, -1, {}};
            capture(L"settings-focus", sample, state);
            config.theme = light ? "light" : "dark";
            view.face = Face::Settings;
            savePreviewPng(renderer, makeLayout(config, view), joinPath(directory, prefix + L"settings.png"));
            savePreviewPng(renderer, buildPopupMenuLayout(buildWidgetContextMenu(config.compact), light, 2.f, 0),
                           joinPath(directory, prefix + L"menu.png"));
            const auto& codex = config.rows.front();
            savePreviewPng(renderer, buildPopupMenuLayout(buildWidgetContextMenu(config.compact, &codex), light, 2.f),
                           joinPath(directory, prefix + L"reset-menu.png"));
            savePreviewPng(renderer, buildPopupMenuLayout(buildResetConfirmation(codex), light, 2.f),
                           joinPath(directory, prefix + L"reset-confirm.png"));
        }
        savePreviewPng(renderer, makeIconSheetLayout(), joinPath(directory, L"icon-b1-sheet.png"));
        saveOpacityShowcase(renderer, joinPath(directory, L"opacity-showcase.png"));
        renderStressPreviews(
            [&](const std::string& name, const Layout& base, const Layout* top, float x, float y, int dpi) {
                savePreviewPng(renderer, base, joinPath(directory, utf8ToWide(name)), top, {x, y},
                               static_cast<float>(dpi));
            },
            [](const MenuItems& items, bool light, int dpi) {
                return buildPopupMenuLayout(items, light, dpi / 96.f, 0);
            });
        return 0;
    } catch (...) {
        return 1;
    }
}

} // namespace qg

namespace qg::test {
int smokeRelaunch(const std::wstring& path) {
    auto child = launchReplacement(path);
    if (!child) {
        std::fprintf(stderr, "Relaunch failed to start (Win32 error %lu)\n", GetLastError());
        return 1;
    }
    const auto wait = WaitForSingleObject(child.value, 2000);
    if (wait == WAIT_OBJECT_0) {
        DWORD code{};
        GetExitCodeProcess(child.value, &code);
        std::fprintf(stderr, "Relaunched app exited before 2 seconds (exit %lu)\n", code);
        return 1;
    }
    if (!TerminateProcess(child.value, 0) || WaitForSingleObject(child.value, 5000) != WAIT_OBJECT_0 ||
        wait != WAIT_TIMEOUT) {
        std::fputs("Could not observe and clean up the relaunched app\n", stderr);
        return 1;
    }
    std::puts("PASS relaunched app stayed running for 2 seconds");
    return 0;
}
} // namespace qg::test
