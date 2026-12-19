// ui — Define the shared display list, hit regions, semantic colors and menu geometry.
// Layout coordinates are top-left DIPs, mapped to points on macOS. Native measurement belongs to the UI thread.

#pragma once
#include "core/Config.h"
#include "Reorder.h"
#include <algorithm>
#include <memory>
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
inline constexpr Pair syncStale{0xad4c08, 0xfbbf24};       // Stale dot must also clear LightTaskbar.
inline constexpr Pair syncFresh{0x047857, 0x94e3ae};       // 5.26 / 11.62
inline constexpr Pair codexTier{0x166534, 0x86efac};       // 6.84 / 12.54
inline constexpr Pair claudeTier{0x92400e, 0xfcd34d};      // 6.80 / 12.21
inline constexpr Pair antigravityTier{0x1d4ed8, 0x93c5fd}; // 6.43 / 9.76
inline constexpr Pair resetWarning{0x9e4908, 0xfbbf24};    // 5.90 / 10.54, 4.53 on #dcdddf
inline constexpr Pair menuDanger{0xb91c1c, 0xfca5a5};      // 6.20 / 9.27
inline constexpr Pair destructive{0x881616, 0xffc5c5};     // Pressed destructive fill over an elevated row.
inline constexpr Pair toggleOn{0x1a3789, 0xc7ecfe};        // 10.32 / 14.13
inline constexpr Pair updateWarning{0x92400e, 0xfbbf24};   // 6.80 / 10.54
inline constexpr Pair updateSuccess{0x065f46, 0x6ee7b7};   // 7.37 / 11.55

// Use the provider artwork's alpha mask. Keep the gradient under the Antigravity tint.
inline constexpr Pair claudeGlyph{0x893116, 0xffc7a3};
inline constexpr Pair starTint{0x000000, 0xffffff};
inline constexpr float starTintAlpha = .40f;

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
inline constexpr PointerAlpha updateTint{.14f, .20f, .24f};
inline constexpr PointerAlpha themeTint{0, .06f, .14f};
inline constexpr PointerAlpha removeTint{0, .14f, .24f};
inline constexpr PointerAlpha quitTint{0, .12f, .24f};
inline constexpr float lightToggleReduction = .02f;
inline constexpr float disabledAlpha = .45f;
inline constexpr float dimmedQuotaAlpha = .72f;
// A nonzero alpha keeps transparent Win32 pixels in the mouse hit map.
inline constexpr float hitTestAlpha = 1.f / 255.f;

inline constexpr float controlAlpha(bool pressed) {
    return pressed ? .65f : 1.f;
}

inline constexpr float taskbarHoverAlpha(bool light) {
    return light ? .48f : .10f;
}

// Desktop colors show through floating glass. Reserve enough contrast for the entire quota ramp.
inline constexpr float compactHoverAlpha(bool light) {
    return light ? .20f : .5f;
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

// Semantic swatches indexed directly by the palette. Keep the declaration and table in lockstep.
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
// Interpolate packed sRGB per channel after clamping remaining quota to [0, 1]. Light arcs use a separate ramp.
uint32_t quotaGradient(bool light, float fraction, bool arcStroke = false);

// Straight, normalized sRGB and alpha. Each native renderer handles premultiplication at its surface boundary.
struct ColorF {
    float r, g, b, a;

    constexpr ColorF(uint32_t rgb, float alpha = 1)
        : r(((rgb >> 16) & 255) / 255.f), g(((rgb >> 8) & 255) / 255.f), b((rgb & 255) / 255.f), a(alpha) {}
};

ColorF paletteColor(Ink ink, bool light);

// Settings replaces the Gadget content. A docked flyout is still a Gadget.
enum class Face { Gadget, Settings };
// Shared dispatch vocabulary. Surface is the background and the inert menu action. Detail identifies a row.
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
    CancelReset,
    Count // Keep last. The native pixel matrix requires a rendered case for each preceding action.
};

// index is -1 for an unindexed target. tip borrows descriptive text and must outlive every copy of the hit.
struct Hit {
    Action action = Action::Surface;
    int index = -1;
    std::wstring_view tip;

    // Only background and detail presses may begin a window drag or a floating Gadget double-click.
    bool movable() const { return action == Action::Surface || action == Action::Detail; }

    // Press, release and focus compare this identity. A status text change alone cannot change the target.
    bool sameTarget(const Hit& other) const { return action == other.action && index == other.index; }

    bool operator==(const Hit&) const = default;
};

// Transient state for one layout pass. The host owns the clock, capture, focus and scroll limits.
struct View {
    bool barFlyout = false;
    Face face = Face::Gadget;
    bool light = false, signingIn = false, hovered = false;
    Hit hover, press, focus;

    int hoveredRow() const { return face == Face::Gadget && hover.action == Action::Detail ? hover.index : -1; }

    // Return whether paint state changed. Only the opacity slider remains pressed outside its hit rectangle.
    bool setPointer(Hit target, Hit down = {});
    // Borrowed control hints. Hover never expands the full sync detail.
    std::wstring_view tooltip(Hit target) const;
    // Invalidate focus, pointer state and accumulated scroll on a face transition.
    void setFace(Face next);
    ProviderKind signingInProvider = ProviderKind::Codex;
    std::optional<AccountSpec> resetting;
    size_t undoCount = 0;
    bool refreshing = false;
    bool manualUpdateFeedback = false;
    std::wstring status;
    std::wstring appUpdateStatus;
    bool updatingApp = false, appUpdateAvailable = true;
    ReorderState reorder;
    // spin is clockwise degrees. All dimensions and scroll offsets are in DIPs.
    float spin = 0, scroll = 0, maxHeight = 960, maxWidth = 1920;
    float scrollRemainder = 0;
    // Horizontal strips accumulate sub-slot input. Vertical lists move continuously.
    void scrollBy(float delta, bool horizontal, float limit);
    // Unix seconds. Zero means no clock, so dated samples do not age and positive expiries remain active.
    int64_t now = 0;
};

// Top-left DIPs, inclusive left and top, exclusive right and bottom. Adjacent hits cannot share an edge.
struct Rect {
    float x{}, y{}, w{}, h{};
    bool contains(float px, float py) const;
    bool operator==(const Rect&) const = default;
};
// Portable drawing operations. A Hairline occupies one device pixel regardless of DIP scale.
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
// Horizontal text placement within the item bounds. Clipping is independent of alignment.
enum class Align { Left, Center, Right };

// The same choice drives the Settings button, the native dispatchers and the progress label.
struct ProviderControl {
    Action action;
    Mark mark;
    colors::Pair tier;
    const wchar_t *add, *present, *pending;
};

const ProviderControl& providerControl(ProviderKind);
std::optional<ProviderKind> providerForAddAction(Action);

// One ordered drawing command. Text is owned. size is the font size or stroke width in DIPs.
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
    // Arc angles are degrees. fraction is the unrounded remaining share of the sweep in [0, 1].
    float sweep{}, fraction{};
    // Packed override for the foreground, or the unfilled track for an arc.
    std::optional<uint32_t> rgb;
    bool operator==(const Item&) const = default;
};

// An input rectangle may extend beyond its painted control. Clipped regions also require a viewport hit.
struct Region {
    Rect rect;
    Hit hit;
    bool clipped{};
    bool operator==(const Region&) const = default;
};

inline constexpr float settingsWidth = 286;
inline constexpr float checkStrokeWidth = 1.75f;
// Finite measurement constraint for a single line before the host assigns its final column width.
inline constexpr float unboundedTextWidth = 65536;

// A frame owns paint and input geometry in the same local coordinates. Clipped items already include scroll.
struct Layout {
    bool operator==(const Layout&) const = default;
    float width = settingsWidth, height{}, maxScroll{}, scroll{};
    bool light{}, glass = true;
    Ink glassInk = Ink::Glass;
    // An absent override retains the selected glass swatch alpha.
    std::optional<float> glassOpacity;
    float cornerRadius = 16;
    Rect viewport;
    std::vector<Item> items;
    std::vector<Region> regions;
    // Settings slot rectangles stay in model order during drag animation.
    std::vector<Rect> cards;
    // Later regions win overlaps. A miss returns the unindexed Surface target.
    Hit hit(float x, float y) const;
    // The host must additionally exclude docked gestures before toggling the floating mode.
    bool togglesOnDoubleClick(float x, float y, Face face) const;
};

// Select Settings, the Windows taskbar strip, Compact or the Normal card from the host snapshot.
Layout makeLayout(const AppConfig&, const View&);

// Keep native 9.5-point account identities readable beside the provider and tier.
#ifdef __APPLE__
inline constexpr float normalCardWidth = 212;
#else
inline constexpr float normalCardWidth = 204;
#endif
inline constexpr float compactPitch = 52; // Wheel distance per account, independent of digit count.
// Produce the status-item content in logical points. AppKit owns the menu bar background.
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
// The effective strip width can grow on hover within the space reserved by the host.
Layout makeTaskbarLayout(const AppConfig&, const View&);

constexpr const wchar_t* systemBarLabel() {
#ifdef _WIN32
    return L"Taskbar";
#else
    return L"Menu Bar";
#endif
}

// An empty label inserts a separator. Surface rows are inert. detail occupies the trailing measured column.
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

// A derived Codex count. Zero clears both expiry fields. Unknown dates can leave a positive count undated.
struct ActiveSavedResets {
    int count{};
    // Earliest known future expiry in Unix seconds. Unknown clocks retain every positive timestamp.
    std::optional<int64_t> earliestExpiry;
    bool expiringSoon{};
    // Use the same now as the count calculation. An unrepresentable date yields no suffix.
    std::wstring expiryText(int64_t now) const;
};

// Project cached data without mutation. A known clock removes one reset for each elapsed timestamp.
ActiveSavedResets activeSavedResets(const AccountRow&, int64_t now);
// Requires an active reset, a successful sample and at least one displayed percentage below 100.
bool canUseSavedReset(const AccountRow&, const ActiveSavedResets&);
// The optional account is borrowed for construction. A busy account keeps its count but disables redemption.
MenuItems buildWidgetContextMenu(DisplayStyle, const AccountRow* row = nullptr, bool busy = false,
                                 int64_t now = 0);
// Recompute expiry for the confirmation snapshot. The host must revalidate identity before submission.
MenuItems buildResetConfirmation(const AccountRow&, int64_t now);
// The tray has no selected account and therefore never offers a reset.
MenuItems buildTrayContextMenu(bool visible, DisplayStyle);
// Borrow from rows.at(index) or a static provider label. Keep the domain when local parts collide.
std::string_view shortAccountLabel(const std::vector<AccountRow>&, size_t index);
// Bound the shell summary in wchar_t units. Truncate between quota tokens with an ellipsis.
std::wstring formatTraySummary(const std::vector<AccountRow>&, size_t maxChars = 127, int64_t now = 0);
// Failure details have one blank line between accounts. Both hosts fit whole entries between
// this shared heading and footer using their native text metrics.
inline constexpr auto syncFailureTitle = L"Sync failed";
inline constexpr auto syncRetryHint = L"Select Refresh to retry";
// Use the frame clock so aggregate status and per-account ages agree.
std::wstring freshnessDetail(std::span<const AccountRow>, const View&);
// A failed or stale Compact slot opens its own detail. Healthy slots retain their drag/double-click behavior.
std::wstring compactSyncDetail(const AppConfig&, const View&, Hit);
Layout makeSettingsLayout(const AppConfig&, const View&);
// Clamp Settings-local x to the track and round to the nearest whole percent.
int opacityFromSliderDip(float dipX);

// Append in paint order. An Item reference expires on vector reallocation. Region tips remain borrowed.
struct Builder {
    Layout out;
    bool clipped = false;

    explicit Builder(bool light);
    Item& add(Mark mark, Rect rect, Ink ink = Ink::Primary, float radius = 0);
    Item& box(Rect rect, Ink ink, float radius = 0);
    Item& text(Rect rect, std::wstring_view value, float size = 12, Ink ink = Ink::Primary, bool bold = false,
               Align align = Align::Left);
    Item& detailText(Rect rect, std::wstring_view value, float size, bool warning);
    void region(Rect rect, Action action, std::wstring_view tip = {}, int index = -1);
    void control(Rect rect, Mark mark, Action action, const wchar_t* tip, float angle = 0);
    // Resolve the focus target against final translated regions, preserving its clip.
    void focusRing(const View&);
    // Finalize once. Apply the same scroll displacement to paint, input and Settings slots.
    void vertical(float clipTop, float contentHeight, const View& view);
};

// Screen coordinates increase downwards. Keep native integer pixels or fractional points.
template <class T> struct ScreenEdges {
    T left, top, right, bottom;
};

// A native screen position in the same units and orientation as ScreenEdges.
template <class T> struct ScreenPoint {
    T x, y;
};

// Prefer a side for a card and below for a strip. Clamp to the work area even when the popup cannot fit.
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

// Native text bounds returned in layout DIPs before allocation and rounding.
struct TextExtent {
    float width, height;
};

// A synchronous borrowed callback lets tests substitute deterministic font metrics.
using TextMeasureFn = TextExtent (*)(const Item&, float width);

// Keep native text resources alive for one layout, even before a surface has been attached.
class TextMeasurer {
#ifdef _WIN32
    std::shared_ptr<struct GraphicsContext> graphics;
#endif
    TextMeasureFn substitute;
    TextExtent native(const Item&, float width);

public:
    explicit TextMeasurer(TextMeasureFn fn = nullptr) : substitute(fn) {}

    TextExtent operator()(const Item& item, float width = unboundedTextWidth) {
        return substitute ? substitute(item, width) : native(item, width);
    }
};

// scale is positive pixels per DIP. active is a menu index or -1. Preserve one region per source row.
Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active = -1,
                            TextMeasureFn measure = nullptr);
// Omit partial lines. On overflow, keep whole failure entries and summarize the remaining count.
Layout buildStatusLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight,
                         TextMeasureFn measure = nullptr);

} // namespace qg
