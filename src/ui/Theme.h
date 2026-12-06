#pragma once
#include <cstdint>

namespace qg {

enum class Ink {
    Glass,
    MenuGlass,
    Primary,
    Secondary,
    SecondaryText,
    Track,
    Divider,
    Elevated,
    Accent,
    Tonal,
    White,
    DarkTaskbar,
    LightTaskbar,
    DarkInk,
    LightInk
};
uint32_t quotaGradient(bool light, float fraction, bool arcStroke = false);
struct ColorF {
    float r, g, b, a;
    constexpr ColorF(uint32_t rgb, float alpha = 1) :
        r(((rgb >> 16) & 255) / 255.f), g(((rgb >> 8) & 255) / 255.f), b((rgb & 255) / 255.f), a(alpha) {}
};
ColorF paletteColor(Ink ink, bool light);

} // namespace qg
