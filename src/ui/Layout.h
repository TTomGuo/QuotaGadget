#pragma once
#include "core/Config.h"
#include "Reorder.h"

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
    bool canUndoRemove = false;
    bool manualUpdateFeedback = false;
    std::wstring status;
    std::wstring appUpdateStatus;
    bool updatingApp = false, appUpdateAvailable = true;
    ReorderState reorder;
    float spin = 0, scroll = 0, maxHeight = 960, maxWidth = 1920;
    int64_t now = 0;
};
struct Rect {
    float x{}, y{}, w{}, h{};
    bool contains(float px, float py) const;
    bool operator==(const Rect&) const = default;
};
enum class Mark {
    Box,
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
};
struct Region {
    Rect rect;
    Hit hit;
    bool clipped{};
    bool operator==(const Region&) const = default;
};
struct Layout {
    Layout() = default;
    Layout(Layout&&) noexcept = default;
    Layout& operator=(Layout&&) noexcept = default;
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

inline constexpr float normalCardWidth = 184;
Layout makeAccountHoverLayout(const AccountRow& row, const View& view);
Layout makeMenuBarLayout(const AppConfig&, const View&);
inline constexpr float compactControlWidth = 22, compactControlsWidth = 2 * compactControlWidth + 3;
inline constexpr float taskbarRestPadding = 6;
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
std::wstring formatAccountTooltip(const AccountRow&, int64_t now);
std::string_view shortAccountLabel(const std::vector<AccountRow>&, size_t index);
std::wstring formatTraySummary(const std::vector<AccountRow>&, size_t maxChars = 127);
std::wstring quotaWindowLabel(std::string_view name);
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
    void vertical(float clipTop, float contentHeight, const View& view);
};

} // namespace qg
