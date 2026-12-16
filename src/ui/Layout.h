#pragma once
#include "core/Config.h"
#include "Reorder.h"
#include <algorithm>
#include <span>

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
    bool operator==(const Hit&) const = default;
};

struct View {
    bool barFlyout = false;
    Face face = Face::Gadget;
    bool light = false, signingIn = false, hovered = false;
    Action hoveredAction = Action::Surface, pressedAction = Action::Surface;
    int hoveredIndex = -1, pressedIndex = -1, hoveredRow = -1;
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
struct Layout {
    bool operator==(const Layout&) const = default;
    float width = 286, height{}, maxScroll{}, scroll{};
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
Layout makeAccountHoverLayout(const AccountRow& row, const View& view, bool taskbar = false);
Layout makeMenuBarLayout(const AppConfig&, const View&);
// Each hit target includes half the 8 DIP inter-account gap at both ends.
inline constexpr float stripInset = 4;
inline constexpr float taskbarRestPadding = 6 - stripInset;
inline constexpr float compactControlsWidth = taskbarRestPadding + 1 + 5 + 18 + 2 + 18 + 6;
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
    bool operator==(const MenuItem&) const = default;
};
using MenuItems = std::vector<MenuItem>;
bool canUseSavedReset(const AccountRow&);
MenuItems buildWidgetContextMenu(bool compact, const AccountRow* row = nullptr, bool busy = false, bool taskbar = false);
MenuItems buildResetConfirmation(const AccountRow&);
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
    void region(Rect rect, Action action, std::wstring_view tip = {}, int index = -1);
    void control(Rect rect, Mark mark, Action action, const wchar_t* tip, float angle = 0);
    void focusRing(const View&);
    void vertical(float clipTop, float contentHeight, const View& view);
};

enum class TooltipPlacement { SideWing, HorizontalBar, Pointer };

// Screen coordinates increase downwards. Keep native integer pixels or fractional points.
template<class T> struct ScreenEdges { T left, top, right, bottom; };
template<class T> struct ScreenPoint { T x, y; };

template<class T>
ScreenPoint<T> placeTooltipOrigin(ScreenEdges<T> owner, ScreenEdges<T> work, ScreenPoint<T> anchor,
                                  T width, T height, T gap, TooltipPlacement placement) {
    auto x = (owner.left + owner.right - width) / 2;
    const auto maxX = work.right - width, maxY = work.bottom - height;
    const auto below = owner.bottom + gap;
    auto y = below <= maxY ? below : owner.top - gap - height;
    if (placement != TooltipPlacement::HorizontalBar) {
        const bool pointer = placement == TooltipPlacement::Pointer;
        const bool inwardLeft = !pointer && owner.left - work.left > work.right - owner.right;
        x = pointer ? anchor.x : inwardLeft ? owner.right - width : owner.left;
        const auto left = owner.left - gap - width, right = owner.right + gap;
        const bool useLeft = left >= work.left && (inwardLeft || right > maxX);
        if (useLeft || right <= maxX) {
            x = useLeft ? left : right;
            y = pointer ? anchor.y : owner.top;
        }
    }
    return {std::clamp(x, work.left, std::max(work.left, maxX)),
            std::clamp(y, work.top, std::max(work.top, maxY))};
}

inline std::optional<Rect> detailRegionRect(const Layout& layout, int index) {
    for (const auto& region : layout.regions) {
        if (region.hit.action != Action::Detail || region.hit.index != index) continue;
        auto rect = region.rect;
        if (region.clipped) {
            const float left = std::max(rect.x, layout.viewport.x);
            const float right = std::min(rect.x + rect.w, layout.viewport.x + layout.viewport.w);
            if (right <= left) return std::nullopt;
            rect.x = left;
            rect.w = right - left;
        }
        return rect;
    }
    return std::nullopt;
}

struct TextExtent { float width, height; };
TextExtent measureGadgetText(const Item&, float width = 65536);
using TextMeasureFn = TextExtent (*)(const Item&, float width);
Layout buildPopupMenuLayout(std::span<const MenuItem> items, bool light, float scale, int active = -1,
                            TextMeasureFn measure = measureGadgetText);
Layout buildTooltipLayout(std::wstring_view text, bool light, float maxWidth, float maxHeight,
                          TextMeasureFn measure = measureGadgetText);

} // namespace qg
