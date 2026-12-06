#include "Layout.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace qg {

uint32_t quotaGradient(bool light, float fraction, bool arcStroke) {
    static constexpr std::array positions{0.0f, .20f, .42f, .68f, 1.0f};
    static constexpr std::array<uint32_t, 5> dark{0xf38ba8, 0xfab387, 0xf9e2af, 0xaee4a2, 0x94e3ae};
    static constexpr std::array<uint32_t, 5> lightText{0xc81e40, 0xbd3c18, 0xb45309, 0x27753b, 0x047857};
    static constexpr std::array<uint32_t, 5> lightArc{0xdc264f, 0xee6034, 0xe7970a, 0x72ac41, 0x059669};
    const auto& colors = light ? (arcStroke ? lightArc : lightText) : dark;
    const float t = std::clamp(fraction, 0.0f, 1.0f);
    size_t i = 1;
    while (i + 1 < positions.size() && t > positions[i]) ++i;
    const float blend = (t - positions[i - 1]) / (positions[i] - positions[i - 1]);
    uint32_t rgb = 0;
    for (auto shift : {16, 8, 0}) {
        const float start = static_cast<float>((colors[i - 1] >> shift) & 255);
        const float end = static_cast<float>((colors[i] >> shift) & 255);
        rgb |= static_cast<uint32_t>(std::lround(std::lerp(start, end, blend))) << shift;
    }
    return rgb;
}

ColorF paletteColor(Ink ink, bool light) {
    // Dark and light swatches in Ink order. Secondary text has more contrast on light glass.
    static constexpr ColorF palette[][2] = {
        {{0x16181e, .86f}, {0xfafbfe, .88f}},  // Glass
        {{0x181a20, .96f}, {0xfbfcfe, .97f}},  // MenuGlass
        {{0xf3f5f8},       {0x14171f}},        // Primary
        {{0xffffff, .52f}, {0x0f172a, .54f}},  // Secondary
        {{0xffffff, .52f}, {0x0f172a, .69f}},  // SecondaryText
        {{0x03060b, .36f}, {0x0f172a, .10f}},  // Track
        {{0xffffff, .07f}, {0x0f172a, .07f}},  // Divider
        {{0xffffff, .15f}, {0xffffff, .92f}},  // Elevated
        {{0x38bdf8},       {0x003cff}},        // Accent
        {{0xffffff, .08f}, {0x0f172a, .06f}},  // Tonal
        {{0xffffff},       {0xffffff}},        // White
        {{0x1c1f27},       {0x1c1f27}},        // DarkTaskbar
        {{0xeef2f8},       {0xeef2f8}},        // LightTaskbar
        {{0x14171f},       {0x14171f}},        // DarkInk
        {{0xf8fafc},       {0xf8fafc}},        // LightInk
    };
    const auto index = static_cast<size_t>(ink);
    return index < std::size(palette) ? palette[index][light] : ColorF(0xffffff);
}

} // namespace qg
