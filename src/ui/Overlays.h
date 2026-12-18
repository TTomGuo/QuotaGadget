// ui — Own the nonactivating status banner and interactive quick menu.
// UI thread only. Native anchors, work areas and popup bounds are screen pixels.

#pragma once
#include "Surface.h"

namespace qg {

namespace test {
void routedTaskbarInput();
}

// Arm or cancel hover/leave reporting for a borrowed HWND. A failed request cannot establish tracking.
bool trackMouse(HWND window, DWORD flags);

// GWLP_USERDATA borrows the derived object. The base destructor disconnects dispatch before HWND teardown.
class PopupHost {
    friend void test::windowChrome();
    friend void test::routedTaskbarInput();

public:
    bool ownsPointWindow(HWND target) const { return window && target == window; }

    bool contains(POINT point) const {
        RECT bounds{};
        return showing && IsWindowVisible(window) && GetWindowRect(window, &bounds) && PtInRect(&bounds, point);
    }

    bool visible() const noexcept { return showing; }

protected:
    ~PopupHost();
    // The registered procedure type must match the complete object passed through lpCreateParams.
    template <class Popup> static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM) noexcept;

    bool repaint() { return !showing || surface.paint(window, layout, dpi, surface.isLayered()); }

    HWND window{};
    Surface surface;
    Layout layout;
    UINT dpi = 96;
    bool showing = false;
};

// Click-through, nonactivating feedback. Its owner manages lifetime and the target supplies placement.
class StatusWindow : public PopupHost {
public:
    // Borrow text during layout. Use target DPI for dimensions and clamp to its monitor work area.
    void show(HWND owner, HWND target, UINT targetDpi, bool light, bool compact, std::wstring_view text);
    void refreshTheme(bool light);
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

// All arguments use screen pixels. A compact card supplies exclusion bounds above or below the strip.
RECT placePopupMenuRect(RECT work, POINT anchor, SIZE size, LONG gap, bool tray,
                        const RECT* compactCard = nullptr);
// Wrap among actionable rows. Return -1 when the menu contains only headers or separators.
int stepMenuIndex(const MenuItems&, int active, WPARAM key);

// Owns a copy of the menu model and holds mouse capture only while its popup is active.
class PopupMenuWindow : public PopupHost {
public:
    // selected carries an Action in WPARAM. outside carries a mouse message and screen point,
    // or zero and the next HWND for deactivation.
    static constexpr UINT selected = WM_APP + 4;
    static constexpr UINT outside = WM_APP + 5;
    // Synchronous. The owner returns the outside listener session, or zero if unavailable.
    static constexpr UINT visibilityChanged = WM_APP + 8;
    // Use the anchor monitor DPI. Activation may lag presentation.
    void show(HWND owner, POINT anchor, bool tray, bool light, const MenuItems&, std::optional<RECT> card = {});
    // Swap in confirmation rows while the menu remains visible. Clear the old press and selection.
    void replace(const MenuItems&);
    void refreshTheme(bool light);
    void hide();

private:
    friend class PopupHost;
    friend void test::windowChrome();
    friend void test::popupMouseActions();
    friend void test::resetMenuFixture(const std::wstring&, const AccountSpec&);

    MenuItems items{};
    HWND owner{};
    std::optional<RECT> compactCard;
    // -1 means no actionable row. Mouse and keyboard focus share the active index.
    int active = -1, pressed = -1;
    bool mouseActive = false, tracking = false;
    UINT escapeHotkey = 0;

    int hit(LPARAM) const;
    void releaseEscape();
    void endSession();
    void highlight(int index);
    void choose(int index);
    LRESULT message(UINT, WPARAM, LPARAM);
};

} // namespace qg
