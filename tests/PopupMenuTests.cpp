#include "Test.h"
#include "ui/Overlays.h"
#include <algorithm>

namespace qg::test {

void popupMouseActions() {
    struct Owner {
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
        HCURSOR cursor = GetCursor();

        ~Owner() {
            SetCursor(cursor);
            if (hwnd) DestroyWindow(hwnd);
        }
    } owner;

    require(owner.hwnd != nullptr, "create popup message recipient");
    PopupMenuWindow menu;
    // Send real HWND messages without taking the foreground away from the user's application.
    const HWND popup = createFramelessPopup(owner.hwnd, L"QuotaGadget.Test.Menu",
                                            PopupMenuWindow::proc<PopupMenuWindow>, 0, {0, 0, 180, 200}, &menu);
    require(popup != nullptr, "create hidden popup for message dispatch");
    menu.owner = owner.hwnd;
    const auto open = [&](bool tray) {
        menu.items = tray ? buildTrayContextMenu(false, false) : buildWidgetContextMenu(false);
        menu.layout = buildPopupMenuLayout(menu.items, false, menu.dpi / 96.f);
        menu.showing = true;
    };
    const auto selection = [&] {
        MSG msg{};
        return PeekMessageW(&msg, owner.hwnd, PopupMenuWindow::selected, PopupMenuWindow::selected, PM_REMOVE)
                   ? static_cast<Action>(msg.wParam)
                   : Action::Surface;
    };
    open(false);
    const auto row = [](int y) { return MAKELPARAM(20, y); };
    const auto refresh = row(20), settings = row(108), divider = row(121), quit = row(178);
    SendMessageW(popup, WM_MOUSEMOVE, 0, settings);
    require(GetCursor() == LoadCursorW(nullptr, IDC_ARROW), "menu action uses arrow during capture");
    SendMessageW(popup, WM_MOUSEMOVE, 0, divider);
    require(GetCursor() == LoadCursorW(nullptr, IDC_ARROW), "menu separator uses arrow during capture");
    SendMessageW(popup, WM_LBUTTONUP, 0, quit);
    SendMessageW(popup, WM_RBUTTONDOWN, MK_RBUTTON, settings);
    SendMessageW(popup, WM_RBUTTONUP, 0, settings);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, refresh);
    SendMessageW(popup, WM_LBUTTONUP, 0, settings);
    SendMessageW(popup, WM_LBUTTONUP, 0, refresh);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, divider);
    SendMessageW(popup, WM_LBUTTONUP, 0, settings);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, settings);
    SendMessageW(popup, WM_MOUSELEAVE, 0, 0);
    SendMessageW(popup, WM_LBUTTONUP, 0, settings);
    require(menu.visible() && selection() == Action::Surface, "cancelled and unpaired releases dispatch nothing");
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, settings);
    SendMessageW(popup, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(owner.hwnd));
    require(!menu.visible(), "capture loss closes the popup");
    open(false);
    SendMessageW(popup, WM_LBUTTONUP, 0, settings);
    require(menu.visible() && selection() == Action::Surface, "reopened popup discards its old press");
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, settings);
    SendMessageW(popup, WM_LBUTTONUP, 0, settings);
    require(!menu.visible() && selection() == Action::Settings, "matching click selects Settings");
    open(true);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, row(147));
    SendMessageW(popup, WM_LBUTTONUP, 0, row(147));
    require(!menu.visible() && selection() == Action::Show,
            "tray context menu dispatches Show for a hidden owner");

    AccountRow account{{ProviderKind::Codex, L"acct_fixture"}, {}};
    account.quota.savedResets = 2;
    account.quota.resetExpiries = {3700};
    const auto checkDisabled = [&](std::wstring_view label, bool busy = false) {
        menu.items = buildWidgetContextMenu(false, &account, busy, false, 1000);
        menu.layout = buildPopupMenuLayout(menu.items, false, menu.dpi / 96.f);
        menu.showing = true;
        require(menu.items[0].label == label && menu.items[0].icon == Mark::Reset &&
                    menu.items[0].action == Action::Surface && menu.items[0].detail == L"exp. 45m" &&
                    menu.items[0].warning && menu.layout.hit(20, 20).index < 0 &&
                    stepMenuIndex(menu.items, -1, VK_HOME) == 2,
                "disabled reset shows its reason and is skipped in navigation");
        SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, row(20));
        SendMessageW(popup, WM_LBUTTONUP, 0, row(20));
        require(menu.visible() && selection() == Action::Surface,
                "clicking a disabled reset leaves the menu open");
        menu.hide();
    };
    checkDisabled(L"Unavailable (2)");
    account.quota.windows = {{"5h", 0, 0}, {"Week", 0, 0}};
    checkDisabled(L"At 100% (2)");
    account.quota.windows.back().usedPercent = 82;
    checkDisabled(L"Refreshing… (2)", true);
    account.quota.error = "Fixture unavailable";
    checkDisabled(L"Unavailable (2)");
    account.quota.error.clear();
    const auto items = buildWidgetContextMenu(false, &account, false, false, 1000);
    const auto layout = buildPopupMenuLayout(items, false, menu.dpi / 96.f);
    require(items.front().label == L"Use Reset (2)" && layout.hit(20, 20).action == Action::UseReset,
            "18% remaining offers a clickable reset");
}

void popupMenuLayout() {
    for (bool light : {false, true}) {
        for (const auto style : {DisplayStyle::Normal, DisplayStyle::Compact, DisplayStyle::Taskbar}) {
            const auto widget = buildWidgetContextMenu(style == DisplayStyle::Compact, nullptr, false,
                                                       style == DisplayStyle::Taskbar);
            auto layout = buildPopupMenuLayout(widget, light, 2.f, 0);
            require(layout.light == light && layout.cornerRadius == 11 && layout.width == 148 &&
                        layout.height == 187,
                    "popup dimensions and theme");
            const auto& highlight = layout.items.front();
            require(highlight.mark == Mark::Box && highlight.radius == 7 && highlight.rect.contains(15, 20) &&
                        highlight.ink == (light ? Ink::Tonal : Ink::Elevated) &&
                        layout.hit(15, 20).action == Action::Refresh,
                    "refresh row has a rounded highlight and hit target");
            if (style == DisplayStyle::Taskbar)
                require(
                    layout.hit(15, 47).action == Action::ModeNormal &&
                        layout.hit(15, 75).action == Action::ModeCompact &&
                        std::ranges::any_of(layout.items, [](const Item& item) { return item.text == L"Float"; }),
                    "bar menu offers Float and Compact rather than a second dock action");
            const auto divider = std::find_if(layout.items.begin(), layout.items.end(),
                                              [](const Item& item) { return item.ink == Ink::Divider; });
            require(divider != layout.items.end() && divider->rect.h == .5f &&
                        layout.hit(15, divider->rect.y).index == -1,
                    "one physical pixel divider has no hit target at 192 DPI");
            size_t next = 1; // The hover highlight precedes the row contents.
            for (const auto& item : widget) {
                if (item.label.empty()) {
                    ++next;
                    continue;
                }
                const auto& icon = layout.items.at(next++);
                const auto& label = layout.items.at(next++);
                require(icon.mark == item.icon && icon.rect.x == 12 && icon.rect.w == 12 && icon.rect.h == 28 &&
                            label.mark == Mark::Text && label.text == item.label && label.rect.x == 30 &&
                            label.rect.h == 28 && label.size == 13.5f && label.rect.y == icon.rect.y,
                        "action rows align a vector icon with a plain 13.5-point label");
                require(icon.ink == Ink::Secondary && label.ink == Ink::Primary && icon.rgb == label.rgb &&
                            (item.destructive ? icon.rgb == (light ? 0xb91c1cu : 0xfca5a5u) : !icon.rgb),
                        "ordinary actions use neutral ink and both parts of Quit share its destructive tint");
            }
            require(next == layout.items.size(), "action rows have one icon and one label each");
        }
    }
}

void popupMenuNavigation() {
    popupMouseActions();
    constexpr RECT work{-1920, 48, 0, 1040};
    constexpr SIZE size{170, 169};
    auto rect = placePopupMenuRect(work, {-12, 1060}, size, 6, true);
    require(rect.left == -170 && rect.top == 871 && rect.right == 0 && rect.bottom == 1040,
            "tray placement clamps above the taskbar and inside the monitor's right edge");
    rect = placePopupMenuRect(work, {-12, 1032}, size, 6, false);
    require(rect.left == -188 && rect.top == 857 && rect.right == -18 && rect.bottom == 1026,
            "widget placement flips left and up by the cursor gap");
    rect = placePopupMenuRect(work, {-1920, 48}, size, 6, false);
    require(rect.left == -1914 && rect.top == 54, "widget placement opens right and down when it fits");
    rect = placePopupMenuRect(work, {-100, 1020}, size, 6, true);
    require(rect.bottom == 1014, "tray placement preserves the gap when it fits");

    const auto items = buildWidgetContextMenu(false);
    require(stepMenuIndex(items, -1, VK_DOWN) == 0 && stepMenuIndex(items, -1, VK_UP) == 6,
            "initial keyboard navigation starts at the nearest end");
    require(stepMenuIndex(items, 3, VK_DOWN) == 5 && stepMenuIndex(items, 5, VK_UP) == 3 &&
                stepMenuIndex(items, 6, VK_DOWN) == 0 && stepMenuIndex(items, 0, VK_UP) == 6,
            "arrows skip the divider and wrap");
    require(stepMenuIndex(items, 5, VK_HOME) == 0 && stepMenuIndex(items, 0, VK_END) == 6,
            "Home and End jump to first and last actions");
    auto gaps = items;
    gaps.front().label.clear();
    gaps.back().label.clear();
    require(stepMenuIndex(gaps, 5, VK_HOME) == 1 && stepMenuIndex(gaps, 1, VK_END) == 5,
            "Home and End ignore separators at either end");
}

} // namespace qg::test
