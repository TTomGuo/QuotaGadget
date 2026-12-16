#include "../Preview.h"
#include "../PreviewScenes.h"
#include "ui/Layout.h"
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace qg {
namespace {

void drawPreviewSurface(CGContextRef context, const Layout& layout) {
    // Composite the translucent glass over the same neutral backdrop as the Windows previews.
    const auto color = paletteColor(layout.light ? Ink::LightTaskbar : Ink::DarkTaskbar, layout.light);
    CGContextSetRGBFillColor(context, color.r, color.g, color.b, 1);
    auto rect = CGRectMake(0, 0, layout.width, layout.height);
    auto radius = layout.cornerRadius;
    if (!layout.glass && !layout.items.empty() && layout.items.front().mark == Mark::Box) {
        const auto& pill = layout.items.front();
        rect = CGRectMake(pill.rect.x, pill.rect.y, pill.rect.w, pill.rect.h);
        radius = pill.radius;
    }
    auto path = CGPathCreateWithRoundedRect(rect, radius, radius, nullptr);
    CGContextAddPath(context, path);
    CGPathRelease(path);
    CGContextFillPath(context);
    drawLayout(context, layout);
}

void save(const std::filesystem::path& file, const Layout& base, const Layout* overlay = nullptr, CGPoint offset = {},
          const Layout* controls = nullptr, int dpi = 192) {
    auto frame = CGRectMake(0, 0, base.width, base.height);
    if (controls) frame.size.height += controls->height;
    if (overlay) frame = CGRectUnion(frame, CGRectMake(offset.x, offset.y, overlay->width, overlay->height));
    const CGFloat scale = dpi / 96.0;
    const auto w = static_cast<size_t>(std::ceil(frame.size.width * scale));
    const auto h = static_cast<size_t>(std::ceil(frame.size.height * scale));
    auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    auto context = CGBitmapContextCreate(nullptr, w, h, 8, 0, space, kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (!context) throw std::runtime_error("Could not create Retina bitmap");
    CGContextTranslateCTM(context, 0, h);
    CGContextScaleCTM(context, scale, -scale);
    CGContextTranslateCTM(context, -frame.origin.x, -frame.origin.y);
    drawPreviewSurface(context, base);
    if (controls) {
        CGContextSaveGState(context);
        CGContextTranslateCTM(context, base.width - controls->width, base.height);
        drawPreviewSurface(context, *controls);
        CGContextRestoreGState(context);
    }
    if (overlay) {
        CGContextTranslateCTM(context, offset.x, offset.y);
        drawPreviewSurface(context, *overlay);
    }
    auto image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    if (!image) throw std::runtime_error("Could not snapshot Retina bitmap");
    NSURL* url = [NSURL fileURLWithFileSystemRepresentation:file.c_str() isDirectory:NO relativeToURL:nil];
    auto destination = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
    bool written = false;
    if (destination) {
        NSDictionary* properties = @{(__bridge NSString*)kCGImagePropertyDPIWidth: @(dpi),
                                     (__bridge NSString*)kCGImagePropertyDPIHeight: @(dpi)};
        CGImageDestinationAddImage(destination, image, (__bridge CFDictionaryRef)properties);
        written = CGImageDestinationFinalize(destination);
        CFRelease(destination);
    }
    CGImageRelease(image);
    if (!written) throw std::runtime_error("Could not write preview PNG");
}

} // namespace

std::vector<PreviewPixel> renderCard(const Layout& layout, PreviewPixel backdrop) {
    const int width = std::ceil(2 * layout.width), height = std::ceil(2 * layout.height);
    std::vector<PreviewPixel> pixels(width * height, backdrop);
    auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    auto context = CGBitmapContextCreate(pixels.data(), width, height, 8, width * sizeof(PreviewPixel), space,
        static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(space);
    if (!context) throw std::runtime_error("could not create card opacity test bitmap");
    CGContextTranslateCTM(context, 0, height);
    CGContextScaleCTM(context, 2, -2);
    drawLayout(context, layout);
    CGContextRelease(context);
    return pixels;
}

void testMacRenderer() {
    for (bool light : {false, true}) {
        Builder scene(light);
        scene.out.glass = false;
        scene.out.width = scene.out.height = 32;
        scene.out.viewport = {0, 0, 16, 32};
        scene.clipped = true;
        scene.add(Mark::Codex, {0, 0, 32, 32});
        constexpr size_t width = 64;
        const auto pixels = renderCard(scene.out);
        size_t colored = 0;
        for (size_t y = 0; y < width; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const auto& pixel = pixels[y * width + x];
                if (x >= width / 2 && pixel[3]) throw std::runtime_error("Provider image escaped its viewport");
                if (pixel[3] > 200 && (light ? pixel[0] < 70 : pixel[0] > 170)) ++colored;
            }
        }
        if (colored < 40) throw std::runtime_error("Provider alpha tint missing from Retina rendering");
    }
}

int renderMacPreviews(const char* directory) {
    @autoreleasepool {
        try {
            const std::filesystem::path dir(directory);
            std::filesystem::create_directories(dir);
            AppConfig config;
            View view;
            populatePreviewSample(config, view);
            for (bool light : {false, true}) {
                view.light = light;
                config.theme = light ? "light" : "dark";
                const std::string prefix = config.theme + "-";
                view.face = Face::Gadget;
                save(dir / (prefix + "menubar.png"), makeMenuBarLayout(config, view));
                for (bool compact : {false, true}) {
                    config.compact = compact;
                    view.hoveredRow = -1;
                    const auto card = makeLayout(config, view);
                    save(dir / (prefix + (compact ? "compact.png" : "radial.png")), card);
                    if (!compact) {
                        std::filesystem::copy_file(dir / (prefix + "radial.png"), dir / (prefix + "card.png"),
                                                   std::filesystem::copy_options::overwrite_existing);
                        view.setPointer({Action::Settings, -1, {}});
                        save(dir / (prefix + "radial-hover.png"), makeLayout(config, view));
                        view.setPointer({});
                        continue;
                    }
                    view.hoveredRow = 1;
                    const auto hovered = makeLayout(config, view);
                    const auto tip = makeAccountHoverLayout(config.rows[1], view);
                    const auto owner = CGRectMake(100, 500, hovered.width, hovered.height);
                    const auto slot = detailRegionRect(hovered, 1).value();
                    const auto slotOwner = CGRectMake(CGRectGetMinX(owner) + slot.x, CGRectGetMinY(owner), slot.w, CGRectGetHeight(owner));
                    const auto anchor = macTooltipOrigin(slotOwner, CGRectMake(0, 0, 1000, 800), CGSizeMake(tip.width, tip.height), compact);
                    const CGPoint offset{anchor.x - CGRectGetMinX(owner), CGRectGetMaxY(owner) - anchor.y - tip.height};
                    save(dir / (prefix + "tooltip-compact.png"), hovered, &tip, offset);
                }
                view.hoveredRow = -1;
                view.face = Face::Settings;
                save(dir / (prefix + "settings.png"), makeLayout(config, view));
                save(dir / (prefix + "menu.png"), buildPopupMenuLayout(buildTrayContextMenu(true, true), light, 2.f, 0));
                const auto& codex = config.rows.front();
                save(dir / (prefix + "reset-menu.png"), buildPopupMenuLayout(buildWidgetContextMenu(true, &codex), light, 2.f));
                save(dir / (prefix + "reset-confirm.png"), buildPopupMenuLayout(buildResetConfirmation(codex), light, 2.f));
            }
            renderStressPreviews(
                [&](const std::string& name, const Layout& base, const Layout* top, float x, float y, int dpi) {
                    save(dir / name, base, top, CGPointMake(x, y), nullptr, dpi);
                },
                [](const MenuItems& items, bool light, int) { return buildPopupMenuLayout(items, light, 2.f, 0); });
            return 0;
        } catch (const std::exception& ex) {
            std::fprintf(stderr, "Preview rendering failed: %s\n", ex.what());
            return 1;
        }
    }
}

} // namespace qg
