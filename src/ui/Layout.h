#pragma once
#include "core/Config.h"
#include "Reorder.h"
#include <algorithm>
#include <span>

namespace qg {

namespace colors {

// Packed sRGB overrides bypass Ink. Ratios are Light / Dark on the measured
// Normal preview backgrounds #f9fafe / #16191f, before any control tint.
struct Pair {
    uint32_t light, dark;

    constexpr uint32_t operator()(bool isLight) const { return isLight ? light : dark; }
};

inline constexpr Pair syncFailed{0xc81e40, 0xf38ba8};      // 5.42 / 7.60
inline constexpr Pair syncStale{0xb45309, 0xfbbf24};       // 4.81 / 10.54
inline constexpr Pair syncFresh{0x047857, 0x94e3ae};       // 5.26 / 11.62
inline constexpr Pair codexTier{0x166534, 0x86efac};       // 6.84 / 12.54
inline constexpr Pair claudeTier{0x92400e, 0xfcd34d};      // 6.80 / 12.21
inline constexpr Pair antigravityTier{0x1d4ed8, 0x93c5fd}; // 6.43 / 9.76
inline constexpr Pair resetWarning{0x9e4908, 0xfbbf24};    // 5.90 / 10.54, 4.53 on #dcdddf
inline constexpr Pair menuDanger{0xb91c1c, 0xfca5a5};      // 6.20 / 9.27
inline constexpr Pair destructive{0x991b1b, 0xf87171};     // 7.97 / 6.36
inline constexpr Pair toggleOn{0x1a3789, 0xc7ecfe};        // 10.32 / 14.13
inline constexpr Pair updateWarning{0x92400e, 0xfbbf24};   // 6.80 / 10.54
inline constexpr Pair updateSuccess{0x065f46, 0x6ee7b7};   // 7.37 / 11.55

inline constexpr uint32_t lightResetBadge = 0x2563eb; // White on blue 5.17, DarkInk on Dark Accent 8.36.
inline constexpr uint32_t lightMenuAccent = 0x1d4ed8; // 6.52 / 8.11 with Dark Accent on MenuGlass.
inline constexpr uint32_t destructiveFill = 0xef4444;
inline constexpr uint32_t updateWarningFill = 0xf59e0b;
inline constexpr uint32_t updateSuccessFill = 0x10b981;

inline constexpr uint32_t lightArcTrack = 0x0f172a;
inline constexpr double lightArcTrackAlpha = .12;
inline constexpr uint32_t darkArcTrack = 0x545463;
inline constexpr uint32_t darkCardTrack = 0x2e3036;
inline constexpr uint32_t white = 0xffffff;
inline constexpr uint32_t black = 0x000000;

// Pointer states multiply the swatch alpha. A captured press wins over hover.
struct PointerAlpha {
    float idle, hover, pressed;

    constexpr float operator()(bool over, bool down) const { return down ? pressed : over ? hover : idle; }
};

inline constexpr PointerAlpha toggleTint{.16f, .22f, .28f};
inline constexpr PointerAlpha updateTint{.14f, .20f, .30f};
inline constexpr PointerAlpha themeTint{0, .06f, .14f};
inline constexpr PointerAlpha removeTint{0, .14f, .24f};
inline constexpr PointerAlpha quitTint{0, .12f, .24f};
inline constexpr float lightToggleReduction = .02f;
inline constexpr float disabledAlpha = .45f;
inline constexpr float dimmedQuotaAlpha = .72f;
inline constexpr float hitTestAlpha = 1.f / 255.f;

inline constexpr float controlAlpha(bool pressed) {
    return pressed ? .65f : 1.f;
}

inline constexpr float taskbarHoverAlpha(bool light) {
    return light ? .48f : .10f;
}

inline constexpr float windowsShadowAlpha(bool light) {
    return light ? .028f : .065f;
}

inline constexpr double macShadowAlpha(bool light) {
    return light ? .18 : .36;
}

// Round each channel up to 7/8 of its original value. Scaling a packed
// integer would let a borrow or a shifted bit cross a channel boundary.
constexpr uint32_t scaleRgbSevenEighths(uint32_t rgb) {
    const auto scale = [rgb](unsigned shift) {
        const auto channel = (rgb >> shift) & 255u;
        return (channel - channel / 8) << shift;
    };
    return scale(16) | scale(8) | scale(0);
}

} // namespace colors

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

    constexpr ColorF(uint32_t rgb, float alpha = 1)
        : r(((rgb >> 16) & 255) / 255.f), g(((rgb >> 8) & 255) / 255.f), b((rgb & 255) / 255.f), a(alpha) {}
};

ColorF paletteColor(Ink ink, bool light);

enum class Face { Gadget, Settings };
enum class Action {
    Surface,
    Freshness,
    Account,
    Status,
    Disabled,
    Refresh,
    Settings,
    ToggleCompact,
    ToggleFlyout,
    ModeNormal,
    ModeCompact,
    ModeTaskbar,
    Done,
    ReorderAccount,
    Detail,
    Remove,
    UndoRemove,
    AddCodex,
    AddClaude,
    AddAntigravity,
    Cancel,
    AlwaysOnTop,
    ToggleStartup,
    ThemeAuto,
    ThemeDark,
    ThemeLight,
    SetOpacity,
    AutoUpdateApp,
    UpdateApp,
    Hide,
    Show,
    Quit,
    UseReset,
    ConfirmReset,
    CancelReset
};

struct Hit {
    Action action = Action::Surface;
    int index = -1;
    std::wstring_view tip;

    bool movable() const { return action == Action::Surface || action == Action::Detail; }

    bool sameTarget(const Hit& other) const { return action == other.action && index == other.index; }

    bool operator==(const Hit&) const = default;
};

struct View {
    bool barFlyout = false;
    Face face = Face::Gadget;
    bool light = false, signingIn = false, hovered = false;
    Action hoveredAction = Action::Surface, pressedAction = Action::Surface;
    int hoveredIndex = -1, pressedIndex = -1;

    int hoveredRow() const { return face == Face::Gadget && hoveredAction == Action::Detail ? hoveredIndex : -1; }

    bool setPointer(Hit target, Hit down = {});
    std::wstring_view tooltip(Hit target) const;
    void setFace(Face next);
    ProviderKind signingInProvider = ProviderKind::Codex;
    std::optional<AccountSpec> resetting;
    size_t undoCount = 0;
    bool refreshing = false;
    Hit focus{};
    bool manualUpdateFeedback = false;
    std::wstring status;
    std::wstring appUpdateStatus;
    bool updatingApp = false, appUpdateAvailable = true;
    ReorderState reorder;
    float spin = 0, scroll = 0, maxHeight = 960, maxWidth = 1920;
    float scrollRemainder = 0;
    void scrollBy(float delta, bool horizontal, float limit);
    int64_t now = 0;
};

struct Rect {
    float x{}, y{}, w{}, h{};
    bool contains(float px, float py) const;
    bool operator==(const Rect&) const = default;
};
enum class Mark {
    Box,
    Hairline,
    Outline,
    Shadow,
    Text,
    Codex,
    Claude,
    Antigravity,
    Refresh,
    Reset,
    Check,
    Show,
    Hide,
    Gear,
    Collapse,
    Expand,
    Taskbar,
    Close,
    Back,
    Grip,
    TrayDark,
    TrayLight,
    Arc
};
enum class Align { Left, Center, Right };

struct Item {
    Mark mark{};
    Rect rect;
    Ink ink{};
    float radius{}, opacity = 1, size = 12, angle{};
    bool clipped{}, bold{};
    Align align{};
    std::wstring text;
    bool mono{};
    bool wrap{};
    float sweep{}, fraction{};
    std::optional<uint32_t> rgb;
    bool operator==(const Item&) const = default;
};

struct Region {
    Rect rect;
    Hit hit;
    bool clipped{};
    bool operator==(const Region&) const = default;
};

inline constexpr float settingsWidth = 286;
inline constexpr float unboundedTextWidth = 65536;

struct Layout {
    bool operator==(const Layout&) const = default;
    float width = settingsWidth, height{}, maxScroll{}, scroll{};
    bool light{}, glass = true;
    Ink glassInk = Ink::Glass;
    std::optional<float> glassOpacity;
    float cornerRadius = 16;
    Rect viewport;
    std::vector<Item> items;
    std::vector<Region> regions;
    std::vector<Rect> cards;
    Hit hit(float x, float y) const;
    bool togglesOnDoubleClick(float x, float y, Face face) const;
};

Layout makeLayout(const AppConfig&, const View&);

inline constexpr float normalCardWidth = 204;
inline constexpr float compactPitch = 52; // Wheel distance per account, independent of digit count.
Layout makeMenuBarLayout(const AppConfig&, const View&);
// Each hit target includes half the 8 DIP inter-account gap at both ends.
inline constexpr float stripInset = 4;
inline constexpr float stripPadding = 6;
inline constexpr float taskbarRestPadding = stripPadding - stripInset;
inline constexpr float stripDividerWidth = 1;
inline constexpr float stripControlInset = 5;
inline constexpr float stripControlSize = 18;
inline constexpr float stripControlGap = 2;
inline constexpr float compactControlsWidth = taskbarRestPadding + stripDividerWidth + stripControlInset +
                                              2 * stripControlSize + stripControlGap + stripPadding;
Layout makeTaskbarLayout(const AppConfig&, const View&);

constexpr const wchar_t* systemBarLabel() {
#ifdef _WIN32
    return L"Taskbar";
#else
    return L"Menu Bar";
#endif
}

struct MenuItem {
    Action action;
    std::wstring label;
    Mark icon = Mark::Box;
    bool destructive = false;
    std::wstring detail{};
    bool warning = false;
    bool operator==(const MenuItem&) const = default;
};

using MenuItems = std::vector<MenuItem>;

struct ActiveSavedResets {
    int count{};
    std::optional<int64_t> earliestExpiry;
    bool expiringSoon{};
    std::wstring expiryText(int64_t now) const;
};

ActiveSavedResets activeSavedResets(const AccountRow&, int64_t now);
bool canUseSavedReset(const AccountRow&, const ActiveSavedResets&);
MenuItems buildWidgetContextMenu(bool compact, const AccountRow* row = nullptr, bool busy = false,
                                 bool taskbar = false, int64_t now = 0);
MenuItems buildResetConfirmation(const AccountRow&, int64_t now);
MenuItems buildTrayContextMenu(bool visible, bool compact, bool taskbar = false);
std::string_view shortAccountLabel(const std::vector<AccountRow>&, size_t index);
std::wstring formatTraySummary(const std::vector<AccountRow>&, size_t maxChars = 127, int64_t now = 0);
std::wstring freshnessDetail(std::span<const AccountRow>, const View&);
Layout makeSettingsLayout(const AppConfig&, const View&);
int opacityFromSliderDip(float dipX);

Mark providerMark(ProviderKind provider);

struct Builder {
    Layout out;
    bool clipped = false;

    explicit Builder(bool light);
    Item& add(Mark mark, Rect rect, Ink ink = Ink::Primary, float radius = 0);
    void box(Rect rect, Ink ink, float radius = 0);
    Item& text(Rect rect, std::wstring_view value, float size = 12, Ink ink = Ink::Primary, bool bold = false,
               Align align = Align::Left);
    Item& detailText(Rect rect, std::wstring_view value, float size, bool warning);
    void region(Rect rect, Action action, std::wstring_view tip = {}, int index = -1);
    void control(Rect rect, Mark mark, Action action, const wchar_t* tip, float angle = 0);
    void focusRing(const View&);
    void vertical(float clipTop, float contentHeight, const View& view);
};

// Screen coordinates increase downwards. Keep native integer pixels or fractional points.
template <class T> struct ScreenEdges {
    T left, top, right, bottom;
};

template <class T> struct ScreenPoint {
    T x, y;
};

template <class T>
ScreenPoint<T> placeStatusOrigin(ScreenEdges<T> owner, ScreenEdges<T> work, T width, T height, T gap,
                                 bool compact) {
    auto x = (owner.left + owner.right - width) / 2;
    const auto maxX = work.right - width, maxY = work.bottom - height;
    const auto below = owner.bottom + gap;
    auto y = below <= maxY ? below : owner.top - gap - height;
    if (!compact) {
        const bool inwardLeft = owner.left - work.left > work.right - owner.right;
        x = inwardLeft ? owner.right - width : owner.left;
        const auto left = owner.left - gap - width, right = owner.right + gap;
        const bool useLeft = left >= work.left && (inwardLeft || right > maxX);
        if (useLeft || right <= maxX) {
            x = useLeft ? left : right;
            y = owner.top;
        }
    }
    return {std::clamp(x, work.left, std::max(work.left, maxX)),
            std::clamp(y, work.top, std::max(work.top, maxY))};
}

struct TextExtent {
    float width, height;
};

TextExtent measureGadgetText(const Item&, float width = unboundedTextWidth);
using TextMeasureFn = TextExtent (*)(const Item&, float width);
Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active = -1,
                            TextMeasureFn measure = measureGadgetText);
Layout buildStatusLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight,
                         TextMeasureFn measure = measureGadgetText);

} // namespace qg
