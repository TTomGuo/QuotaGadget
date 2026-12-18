// mac — Render the shared display list with Core Graphics and measure it with Core Text.
// Main thread. The drawing context is already flipped to top-left points and scaled for its backing store.

#include "RendererMac.h"
#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <type_traits>

namespace qg {
namespace {

template <class T> auto owned(T value) {
    return std::unique_ptr<std::remove_pointer_t<T>, decltype(&CFRelease)>(value, &CFRelease);
}

CGRect bounds(Rect rect) {
    return CGRectMake(rect.x, rect.y, rect.w, rect.h);
}

void fillRounded(CGContextRef context, CGRect rect, CGFloat radius) {
    if (CGRectIsEmpty(rect)) return;
    if (radius == 0) {
        CGContextFillRect(context, rect);
        return;
    }
    radius = std::min({radius, rect.size.width / 2, rect.size.height / 2});
    auto path = owned(CGPathCreateWithRoundedRect(rect, radius, radius, nullptr));
    CGContextAddPath(context, path.get());
    CGContextFillPath(context);
}

void ink(CGContextRef context, Ink color, bool light, std::optional<float> alpha = {}) {
    const auto swatch = paletteColor(color, light);
    CGContextSetRGBFillColor(context, swatch.r, swatch.g, swatch.b, alpha.value_or(swatch.a));
    CGContextSetRGBStrokeColor(context, swatch.r, swatch.g, swatch.b, alpha.value_or(swatch.a));
}

void rgb(CGContextRef context, uint32_t color, CGFloat alpha = 1) {
    const CGFloat red = ((color >> 16) & 255) / 255.0, green = ((color >> 8) & 255) / 255.0,
                  blue = (color & 255) / 255.0;
    CGContextSetRGBFillColor(context, red, green, blue, alpha);
    CGContextSetRGBStrokeColor(context, red, green, blue, alpha);
}

NSAttributedString* attributed(const Item& item) {
    NSString* text = [[NSString alloc] initWithBytes:item.text.data()
                                              length:item.text.size() * sizeof(wchar_t)
                                            encoding:NSUTF32LittleEndianStringEncoding];
    const auto weight = item.bold ? NSFontWeightSemibold : NSFontWeightRegular;
    NSFont* font = item.mono ? [NSFont monospacedSystemFontOfSize:item.size weight:weight]
                             : [NSFont monospacedDigitSystemFontOfSize:item.size weight:weight];
    NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
    paragraph.lineBreakMode = !item.wrap                                   ? NSLineBreakByClipping
                              : item.text.find(L' ') != std::wstring::npos ? NSLineBreakByWordWrapping
                                                                           : NSLineBreakByCharWrapping;
    paragraph.alignment = item.align == Align::Center  ? NSTextAlignmentCenter
                          : item.align == Align::Right ? NSTextAlignmentRight
                                                       : NSTextAlignmentLeft;
    return
        [[NSAttributedString alloc] initWithString:text ?: @""
                                        attributes:@{
                                            NSFontAttributeName : font,
                                            NSParagraphStyleAttributeName : paragraph,
                                            (__bridge NSString*)kCTForegroundColorFromContextAttributeName : @YES
                                        }];
}

CGSize frameSize(CTFramesetterRef framesetter, CGFloat width) {
    return CTFramesetterSuggestFrameSizeWithConstraints(framesetter, CFRangeMake(0, 0), nullptr,
                                                        CGSizeMake(width, CGFLOAT_MAX), nullptr);
}

void drawText(CGContextRef context, const Item& item) {
    if (item.text.empty() || item.rect.w <= 0 || item.rect.h <= 0) return;
    auto text = attributed(item);
    auto string = (__bridge CFAttributedStringRef)text;
    CGContextClipToRect(context, bounds(item.rect));
    CGContextTranslateCTM(context, item.rect.x, item.rect.y + item.rect.h);
    CGContextScaleCTM(context, 1, -1);
    CGContextSetTextMatrix(context, CGAffineTransformIdentity);
    if (item.wrap) {
        auto setter = owned(CTFramesetterCreateWithAttributedString(string));
        const auto height = std::ceil(frameSize(setter.get(), item.rect.w).height) + 1;
        auto path =
            owned(CGPathCreateWithRect(CGRectMake(0, (item.rect.h - height) / 2, item.rect.w, height), nullptr));
        auto frame = owned(CTFramesetterCreateFrame(setter.get(), CFRangeMake(0, 0), path.get(), nullptr));
        CTFrameDraw(frame.get(), context);
        return;
    }
    auto line = owned(CTLineCreateWithAttributedString(string));
    if (CTLineGetTypographicBounds(line.get(), nullptr, nullptr, nullptr) > item.rect.w) {
        NSAttributedString* token = [[NSAttributedString alloc] initWithString:@"…"
                                                                    attributes:[text attributesAtIndex:0
                                                                                        effectiveRange:nullptr]];
        auto ellipsis = owned(CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)token));
        line.reset(CTLineCreateTruncatedLine(line.get(), item.rect.w, kCTLineTruncationEnd, ellipsis.get()));
        if (!line) return;
    }
    CGFloat ascent, descent;
    CTLineGetTypographicBounds(line.get(), &ascent, &descent, nullptr);
    const CGFloat align = item.align == Align::Left ? 0 : item.align == Align::Right ? 1 : .5;
    const auto x = CTLineGetPenOffsetForFlush(line.get(), align, item.rect.w);
    CGContextSetTextPosition(context, x, (item.rect.h - ascent + descent) / 2);
    CTLineDraw(line.get(), context);
}

NSArray* loadIcons() {
    NSMutableArray* icons = [NSMutableArray array];
    NSBundle* bundle = NSBundle.mainBundle;
    for (NSString* name in @[ @"Codex", @"Claude", @"Antigravity" ]) {
        NSURL* url = [bundle URLForResource:name withExtension:@"png"];
        if (!url && ![bundle.bundlePath.pathExtension isEqualToString:@"app"]) {
            // The command-line preview target runs from the source tree.
            NSString* file =
                [@"resources/Assets" stringByAppendingPathComponent:[name stringByAppendingPathExtension:@"png"]];
            url = [NSURL fileURLWithPath:file];
        }
        auto source = owned(url ? CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr) : nullptr);
        CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source.get(), 0, nullptr) : nullptr;
        if (!image) throw std::runtime_error("Could not load a bundled provider PNG");
        [icons addObject:CFBridgingRelease(image)];
    }
    return [icons copy];
}

void drawIcon(CGContextRef context, const Item& item, bool light) {
    static NSArray* const images = loadIcons();
    auto image = (__bridge CGImageRef)images[item.mark == Mark::Codex ? 0 : item.mark == Mark::Claude ? 1 : 2];
    auto rect = bounds(item.rect);
    CGContextTranslateCTM(context, rect.origin.x, CGRectGetMaxY(rect));
    CGContextScaleCTM(context, 1, -1);
    rect.origin = CGPointZero;
    CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
    // Match Direct2D's two passes for the star. The source-in mask must never touch the row below it.
    if (item.mark == Mark::Antigravity) CGContextDrawImage(context, rect, image);
    CGContextBeginTransparencyLayerWithRect(context, rect, nullptr);
    CGContextDrawImage(context, rect, image);
    CGContextSetBlendMode(context, kCGBlendModeSourceIn);
    if (item.mark == Mark::Claude)
        rgb(context, colors::claudeGlyph(light));
    else if (item.mark == Mark::Antigravity)
        rgb(context, colors::starTint(light), colors::starTintAlpha);
    CGContextFillRect(context, rect);
    CGContextEndTransparencyLayer(context);
}

void drawGlyph(CGContextRef context, const Item& item) {
    const auto rect = bounds(item.rect);
    CGContextTranslateCTM(context, CGRectGetMidX(rect), CGRectGetMidY(rect));
    CGContextRotateCTM(context, item.angle * std::numbers::pi / 180);
    CGContextSetLineCap(context, kCGLineCapRound);
    CGContextSetLineJoin(context, kCGLineJoinRound);
    CGContextSetLineWidth(context, 1.5);
    switch (item.mark) {
    case Mark::Back:
        CGContextMoveToPoint(context, 1.8, -4.5);
        CGContextAddLineToPoint(context, -2.6, 0);
        CGContextAddLineToPoint(context, 1.8, 4.5);
        break;
    case Mark::Close:
        CGContextMoveToPoint(context, -3, -3);
        CGContextAddLineToPoint(context, 3, 3);
        CGContextMoveToPoint(context, -3, 3);
        CGContextAddLineToPoint(context, 3, -3);
        break;
    case Mark::Check:
        CGContextSetLineWidth(context, checkStrokeWidth);
        CGContextMoveToPoint(context, -4.2, .3);
        CGContextAddLineToPoint(context, -1.3, 3.2);
        CGContextAddLineToPoint(context, 4.4, -3.0);
        break;
    case Mark::Collapse: {
        CGContextSetLineWidth(context, 1.35);
        CGContextFillEllipseInRect(context, CGRectMake(-3.3, -1, 2, 2));
        auto path = owned(CGPathCreateWithRoundedRect(CGRectMake(-5.5, -3, 11, 6), 3, 3, nullptr));
        CGContextAddPath(context, path.get());
        CGContextMoveToPoint(context, 0.2, 0);
        CGContextAddLineToPoint(context, 3.2, 0);
        break;
    }
    case Mark::Expand:
        CGContextSetLineWidth(context, 1.35);
        CGContextMoveToPoint(context, 0, -3.6);
        CGContextAddArcToPoint(context, -4.8, -3.6, -4.8, 4.8, 1.4);
        CGContextAddArcToPoint(context, -4.8, 4.8, 3.6, 4.8, 1.4);
        CGContextAddArcToPoint(context, 3.6, 4.8, 3.6, 0, 1.4);
        CGContextAddLineToPoint(context, 3.6, 0);
        CGContextMoveToPoint(context, -0.4, 0.4);
        CGContextAddLineToPoint(context, 4.8, -4.8);
        CGContextMoveToPoint(context, 1.4, -4.8);
        CGContextAddLineToPoint(context, 4.8, -4.8);
        CGContextAddLineToPoint(context, 4.8, -1.4);
        break;
    case Mark::Taskbar: {
        auto path = owned(CGPathCreateWithRoundedRect(CGRectMake(-5.5, -4.5, 11, 9), 1.5, 1.5, nullptr));
        CGContextAddPath(context, path.get());
        CGContextMoveToPoint(context, -5, -1.5);
        CGContextAddLineToPoint(context, 5, -1.5);
        break;
    }
    case Mark::Grip:
        for (auto x : {-2, 2})
            for (auto y : {-4, 0, 4})
                CGContextFillEllipseInRect(
                    context, CGRectMake(x - item.radius, y - item.radius, 2 * item.radius, 2 * item.radius));
        return;
    case Mark::Refresh:
    case Mark::Reset:
        if (item.mark == Mark::Reset) CGContextScaleCTM(context, -1, 1);
        CGContextAddArc(context, 0, 0, 5.4, .55, 2 * std::numbers::pi - .52, false);
        CGContextMoveToPoint(context, 4.9, -5.9);
        CGContextAddLineToPoint(context, 4.9, -2.1);
        CGContextAddLineToPoint(context, 1.1, -2.1);
        break;
    case Mark::Show:
    case Mark::Hide:
        CGContextFillEllipseInRect(context, CGRectMake(-1.5, -1.5, 3, 3));
        CGContextMoveToPoint(context, -5.6, 0);
        CGContextAddQuadCurveToPoint(context, 0, -6.6, 5.6, 0);
        CGContextAddQuadCurveToPoint(context, 0, 6.6, -5.6, 0);
        CGContextClosePath(context);
        if (item.mark == Mark::Hide) {
            CGContextMoveToPoint(context, -4.6, 4.2);
            CGContextAddLineToPoint(context, 4.6, -4.2);
        }
        break;
    case Mark::Gear:
        for (int i = 0; i < 32; ++i) {
            const auto angle = i * std::numbers::pi / 16;
            const auto radius = (i % 4 == 1 || i % 4 == 2) ? 6.6 : 5.1;
            if (i == 0)
                CGContextMoveToPoint(context, radius, 0);
            else
                CGContextAddLineToPoint(context, radius * std::cos(angle), radius * std::sin(angle));
        }
        CGContextClosePath(context);
        CGContextAddEllipseInRect(context, CGRectMake(-2.2, -2.2, 4.4, 4.4));
        break;
    default:
        return;
    }
    CGContextStrokePath(context);
}

void drawArc(CGContextRef context, const Item& item, bool light) {
    const auto rect = bounds(item.rect);
    const auto start = item.angle * std::numbers::pi / 180, sweep = item.sweep * std::numbers::pi / 180;
    if (sweep == 0 || item.radius <= 0) return;
    CGContextTranslateCTM(context, CGRectGetMidX(rect), CGRectGetMidY(rect));
    CGContextSetLineWidth(context, item.size);
    CGContextSetLineCap(context, kCGLineCapRound);
    if (light)
        rgb(context, colors::lightArcTrack, colors::lightArcTrackAlpha);
    else
        rgb(context, item.rgb.value_or(colors::darkArcTrack));
    auto stroke = [&](double from, double to) {
        if (std::abs(item.sweep * (to - from)) >= 359.99f)
            CGContextAddEllipseInRect(context,
                                      CGRectMake(-item.radius, -item.radius, 2 * item.radius, 2 * item.radius));
        else
            CGContextAddArc(context, 0, 0, item.radius, start + sweep * from, start + sweep * to, sweep < 0);
        CGContextStrokePath(context);
    };
    const float active =
        item.fraction > 0 ? std::min(1.f, std::max(item.fraction, .5f / std::abs(item.sweep))) : 0;
    if (active < 1) stroke(active, 1);
    if (active > 0) {
        rgb(context, quotaGradient(light, item.fraction, true));
        stroke(0, active);
    }
}

} // namespace

TextExtent TextMeasurer::native(const Item& item, float width) {
    auto text = attributed(item);
    auto setter = owned(CTFramesetterCreateWithAttributedString((__bridge CFAttributedStringRef)text));
    const auto size = frameSize(setter.get(), width);
    return {static_cast<float>(size.width), static_cast<float>(size.height)};
}

float macTextWidth(const Item& item) {
    auto text = attributed(item);
    auto line = owned(CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)text));
    return static_cast<float>(CTLineGetTypographicBounds(line.get(), nullptr, nullptr, nullptr));
}

CGPoint macStatusOrigin(CGRect owner, CGRect visibleFrame, CGSize size, bool compact) {
    // Mirror screen edges into the shared downward axis. Convert the returned top edge back to a bottom origin.
    const auto edges = [](CGRect rect) -> ScreenEdges<CGFloat> {
        return {CGRectGetMinX(rect), -CGRectGetMaxY(rect), CGRectGetMaxX(rect), -CGRectGetMinY(rect)};
    };
    const auto origin =
        placeStatusOrigin(edges(owner), edges(visibleFrame), size.width, size.height, 8.0, compact);
    return {origin.x, -origin.y - size.height};
}

NSImage* renderMenuBarImage(const Layout& strip) {
    auto space = owned(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    auto bitmap = owned(CGBitmapContextCreate(nullptr, strip.width * 2, strip.height * 2, 8, 0, space.get(),
                                              kCGImageAlphaPremultipliedLast));
    if (!bitmap) return nil;
    CGContextTranslateCTM(bitmap.get(), 0, strip.height * 2);
    CGContextScaleCTM(bitmap.get(), 2, -2);
    drawLayout(bitmap.get(), strip);
    auto snapshot = owned(CGBitmapContextCreateImage(bitmap.get()));
    NSImage* image = [[NSImage alloc] initWithCGImage:snapshot.get() size:NSMakeSize(strip.width, strip.height)];
    [image setTemplate:NO];
    return image;
}

void drawLayout(CGContextRef context, const Layout& layout) {
    CGContextSaveGState(context);
    if (layout.glass) {
        ink(context, layout.glassInk, layout.light, layout.glassOpacity);
        fillRounded(context, CGRectMake(0, 0, layout.width, layout.height), layout.cornerRadius);
    }
    for (const auto& item : layout.items) {
        if (item.clipped && !CGRectIntersectsRect(bounds(item.rect), bounds(layout.viewport))) continue;
        CGContextSaveGState(context);
        if (item.clipped) CGContextClipToRect(context, bounds(layout.viewport));
        CGContextSetAlpha(context, item.opacity);
        if (item.rgb)
            rgb(context, *item.rgb);
        else
            ink(context, item.ink, layout.light);
        switch (item.mark) {
        case Mark::Outline: {
            auto path = owned(CGPathCreateWithRoundedRect(bounds(item.rect), item.radius, item.radius, nullptr));
            CGContextSetLineWidth(context, item.size);
            CGContextAddPath(context, path.get());
            CGContextStrokePath(context);
            break;
        }
        case Mark::Hairline: {
            const auto origin = CGContextConvertPointToDeviceSpace(context, CGPointMake(item.rect.x, item.rect.y));
            const auto point =
                CGContextConvertPointToUserSpace(context, CGPointMake(origin.x, std::round(origin.y)));
            const auto pixel = CGContextConvertSizeToUserSpace(context, CGSizeMake(0, 1));
            CGContextFillRect(context, CGRectMake(item.rect.x, point.y, item.rect.w, std::abs(pixel.height)));
            break;
        }
        case Mark::Box:
            fillRounded(context, bounds(item.rect), item.radius);
            break;
        case Mark::Shadow: {
            auto shadow = owned(CGColorCreateGenericRGB(0, 0, 0, colors::macShadowAlpha(layout.light)));
            CGContextSetShadowWithColor(context, CGSizeMake(0, 2), 4, shadow.get());
            ink(context, Ink::Glass, layout.light, 1.f);
            fillRounded(context, bounds(item.rect), item.radius);
            break;
        }
        case Mark::Arc:
            drawArc(context, item, layout.light);
            break;
        case Mark::Text:
            drawText(context, item);
            break;
        case Mark::Codex:
        case Mark::Claude:
        case Mark::Antigravity:
            drawIcon(context, item, layout.light);
            break;
        default:
            drawGlyph(context, item);
            break;
        }
        CGContextRestoreGState(context);
    }
    CGContextRestoreGState(context);
}

} // namespace qg
