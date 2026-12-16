#pragma once
#include "Surface.h"

namespace qg {

bool trackMouse(HWND window, DWORD flags);

// Native lifetime and paint dispatch shared by the three frameless surfaces.
class PopupHost {
public:
    bool ownsPointWindow(HWND target) const { return window && target == window; }
    bool visible() const noexcept { return showing; }

protected:
    ~PopupHost();
    template<class Popup> static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM) noexcept;
    bool repaint() { return !showing || surface.restoreFrame(window); }
    HWND window{};
    Surface surface;
    bool showing = false;
};

Layout makeTooltipLayout(Surface&, std::wstring_view, bool light, float maxWidth, float maxHeight);

class TooltipWindow : public PopupHost {
public:
    void show(HWND owner, POINT anchor, UINT dpi, bool light, std::wstring_view text,
              TooltipPlacement placement = TooltipPlacement::Pointer, HWND anchorWindow = nullptr);
    void showLayout(HWND owner, POINT anchor, UINT dpi, bool light, const Layout& layout,
                    TooltipPlacement placement, HWND anchorWindow = nullptr, std::optional<RECT> anchorRect = {});
    void hide();

private:
    void showImpl(HWND, POINT, UINT, bool, const Layout*, std::wstring_view, TooltipPlacement, HWND,
                  std::optional<RECT> anchorRect = {});
    friend class PopupHost;
    LRESULT message(UINT, WPARAM, LPARAM);
    std::wstring shownText;
    bool lightTheme = false;
    UINT shownDpi = 0;
    TooltipPlacement shownPlacement = TooltipPlacement::Pointer;
    RECT shownOwner{}, shownWork{};
};

namespace test { void popupMouseActions(); void resetMenuFixture(const std::wstring&, const AccountSpec&); }

Layout makePopupMenuLayout(Surface&, const MenuItems&, bool light, UINT dpi, int active = -1);
RECT placePopupMenuRect(RECT work, POINT anchor, SIZE size, LONG gap, bool tray, const RECT* compactCard = nullptr);
int stepMenuIndex(const MenuItems&, int active, WPARAM key);

class PopupMenuWindow : public PopupHost {
public:
    static constexpr UINT selected = WM_APP + 4;
    void show(HWND owner, POINT anchor, bool tray, bool light, const MenuItems&, std::optional<RECT> card = {});
    void replace(const MenuItems&);
    void hide();

private:
    friend class PopupHost;
    friend void test::popupMouseActions();
    friend void test::resetMenuFixture(const std::wstring&, const AccountSpec&);
    bool repaint() { return !showing || surface.paint(window, layout, dpi, surface.isLayered()); }
    Layout layout;
    MenuItems items{};
    HWND owner{};
    std::optional<RECT> compactCard;
    UINT dpi = 96;
    int active = -1, pressed = -1;
    bool mouseActive = false, tracking = false;

    int hit(LPARAM) const;
    void highlight(int index);
    void choose(int index);
    LRESULT message(UINT, WPARAM, LPARAM);
};

} // namespace qg
