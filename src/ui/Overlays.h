#pragma once
#include "Surface.h"

namespace qg {

bool trackMouse(HWND window, DWORD flags);

// Native lifetime and paint dispatch shared by status messages and popup menus.
class PopupHost {
public:
    bool ownsPointWindow(HWND target) const { return window && target == window; }

    bool visible() const noexcept { return showing; }

protected:
    ~PopupHost();
    template <class Popup> static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM) noexcept;

    bool repaint() { return !showing || surface.restoreFrame(window); }

    HWND window{};
    Surface surface;
    bool showing = false;
};

class StatusWindow : public PopupHost {
public:
    void show(HWND owner, HWND target, UINT dpi, bool light, bool compact, std::wstring_view text);
    void hide();

private:
    friend class PopupHost;
    LRESULT message(UINT, WPARAM, LPARAM);
};

namespace test {
void windowChrome();
void popupMouseActions();
void resetMenuFixture(const std::wstring&, const AccountSpec&);
} // namespace test

RECT placePopupMenuRect(RECT work, POINT anchor, SIZE size, LONG gap, bool tray,
                        const RECT* compactCard = nullptr);
int stepMenuIndex(const MenuItems&, int active, WPARAM key);

class PopupMenuWindow : public PopupHost {
public:
    static constexpr UINT selected = WM_APP + 4;
    static constexpr UINT outside = WM_APP + 5;
    void show(HWND owner, POINT anchor, bool tray, bool light, const MenuItems&, std::optional<RECT> card = {});
    void replace(const MenuItems&);
    void hide();

private:
    friend class PopupHost;
    friend void test::windowChrome();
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
