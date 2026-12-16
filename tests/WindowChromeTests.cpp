#include "ui/GadgetWindow.h"
#include "ProviderFixtures.h"
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <objbase.h>
#include <stdexcept>

namespace qg::test {

void windowChrome() {
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM for native surfaces");
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    struct Popup {
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"STATIC", L"", WS_POPUP, -3200,
                                    -3200, 128, 128, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~Popup() {
            if (hwnd) DestroyWindow(hwnd);
        }
    } popup;
    require(popup.hwnd && !IsWindowVisible(popup.hwnd), "create hidden popup for the DWM test");
    for (bool light : {false, true}) {
        applyFramelessChrome(popup.hwnd, light);
        require((GetWindowLongPtrW(popup.hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0,
                "chrome preserves the DirectComposition no-redirection style");
        BOOL enabled = TRUE;
        require(
            SUCCEEDED(DwmGetWindowAttribute(popup.hwnd, DWMWA_NCRENDERING_ENABLED, &enabled, sizeof(enabled))) &&
                enabled == FALSE,
            "DWM non-client rendering is disabled");
    }

    {
        Popup peer;
        Surface main, secondary;
        auto frame = makeLayout({}, {});
        require(main.paint(popup.hwnd, frame, 96) && secondary.paint(peer.hwnd, frame, 96), "paint sibling surfaces");
        if (!main.isLayered() && !secondary.isLayered()) {
            auto shared = GraphicsContext::acquire();
            shared->resetDevice();
            require(main.paint(popup.hwnd, frame, 96) && shared->device && !main.isLayered() &&
                        secondary.paint(peer.hwnd, frame, 96) && !secondary.isLayered() &&
                        secondary.generation == shared->generation,
                    "both unchanged surfaces reattach to the replacement composition device");
        }
    }
    {
        Popup peer;
        SetWindowLongPtrW(peer.hwnd, GWL_EXSTYLE, WS_EX_TOOLWINDOW | WS_EX_LAYERED);
        Surface layered(true);
        auto frame = makeLayout({}, {});
        require(layered.paint(peer.hwnd, frame, 96), "prime the layered frame");
        const auto red = RGB(255, 0, 0);
        const auto markBuffer = [&] {
            require(SetPixel(layered.memory, 0, 0, red) == red, "mark transparent corner of layered DIB");
            GdiFlush();
        };
        markBuffer();
        require(layered.paint(peer.hwnd, frame, 96) && GetPixel(layered.memory, 0, 0) == red,
                "unchanged frame leaves the layered DIB untouched");
        require(layered.paint(peer.hwnd, frame, 96, true) && GetPixel(layered.memory, 0, 0) != red,
                "explicit commit redraws even an unchanged frame");
        markBuffer();
        frame.items.front().opacity = 0.5f;
        require(layered.paint(peer.hwnd, frame, 96) && GetPixel(layered.memory, 0, 0) != red,
                "a changed item redraws the layered DIB");
        markBuffer();
        require(layered.paint(peer.hwnd, frame, 144) && GetPixel(layered.memory, 0, 0) != red,
                "a DPI change redraws the layered DIB");
        layered.detachWindow();
        require(!layered.lastLayout && layered.paint(peer.hwnd, frame, 144), "detach invalidates the previous frame");
    }

    TooltipWindow tooltip;
    {
        Popup transientOwner;
        require(transientOwner.hwnd != nullptr, "create temporary tooltip owner");
        tooltip.show(transientOwner.hwnd, {0, 0}, 96, false, L"Fixture");
        require(tooltip.visible(), "tooltip shown before its owner closes");
    }
    require(!tooltip.visible(), "owner destruction clears native popup state");
    const UINT dpi = GetDpiForWindow(popup.hwnd);
    const auto popupFor = [&](const PopupHost& host) {
        HWND candidate = GetWindow(popup.hwnd, GW_HWNDPREV);
        while (candidate && !host.ownsPointWindow(candidate)) candidate = GetWindow(candidate, GW_HWNDPREV);
        return candidate;
    };
    {
        Layout frame;
        frame.height = 40;
        for (auto width : {140, 180, 140}) {
            frame.width = static_cast<float>(width);
            tooltip.showLayout(popup.hwnd, {}, 96, false, frame, TooltipPlacement::Pointer);
            RECT rect{};
            require(GetWindowRect(popupFor(tooltip), &rect) && rect.right - rect.left == width,
                    "rich tooltip tracks layout changes at a fixed anchor");
        }
        tooltip.show(popup.hwnd, {}, 96, false, L"Tip");
        RECT rect{};
        require(GetWindowRect(popupFor(tooltip), &rect) && rect.right - rect.left < 140, "text replaces rich content");
        tooltip.showLayout(popup.hwnd, {}, 96, false, frame, TooltipPlacement::Pointer);
        require(GetWindowRect(popupFor(tooltip), &rect) && rect.right - rect.left == 140, "rich content replaces text");
        tooltip.hide();
    }

    struct SettingsFixture {
        std::wstring home = joinPath(temporaryDirectory(), randomPathId());
        ~SettingsFixture() { removeTemporaryTree(home); }
    } fixture;
    const auto config = joinPath(fixture.home, L"accounts.json");
    GadgetWindow card({config, true, true});
    card.hwnd = popup.hwnd;
    card.model.config.rows.push_back({{ProviderKind::Codex, {}}, {}});
    const auto hoverAction = [&](Action action) {
        card.layout = makeLayout(card.model.config, card.model.view);
        for (const auto& region : card.layout.regions) {
            if (region.hit.action != action) continue;
            const auto& r = region.rect;
            const auto point = MAKELPARAM(card.pixels(r.x + r.w / 2), card.pixels(r.y + r.h / 2));
            require(card.hit(point).action == action, "hover point hits the test action");
            card.message(WM_MOUSEHOVER, 0, point);
            return;
        }
        throw std::runtime_error("missing test account region");
    };
    hoverAction(Action::Detail);
    require(!card.tooltip.visible(), "Normal account hover leaves the card unobstructed");
    const auto checkRichHover = [&](UINT scale) {
        const auto layout = makeAccountHoverLayout(card.model.config.rows.front(), card.model.view);
        RECT rect{};
        require(card.tooltip.visible() && GetWindowRect(popupFor(card.tooltip), &rect) &&
                    rect.right - rect.left == std::ceil(layout.width * scale / 96.f) &&
                    rect.bottom - rect.top == std::ceil(layout.height * scale / 96.f),
                "account hover opens the single-account card at the anchor DPI");
    };
    card.model.config.compact = true;
    hoverAction(Action::Detail);
    checkRichHover(card.dpi);
    {
        card.model.config.rows.push_back({{ProviderKind::Claude, {}}, {}});
        card.model.config.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
        card.layout = makeLayout(card.model.config, card.model.view);
        RECT original{};
        require(GetWindowRect(popup.hwnd, &original) != FALSE, "read original account-strip fixture frame");
        MONITORINFO display{sizeof(display), {}, {}, 0};
        require(GetMonitorInfoW(MonitorFromWindow(popup.hwnd, MONITOR_DEFAULTTONEAREST), &display) != FALSE,
                "read account-strip fixture work area");
        const auto& work = display.rcWork;
        const LONG width = card.pixels(card.layout.width), height = card.pixels(card.layout.height);
        const LONG y = work.top + (work.bottom - work.top - height) / 2;
        for (const LONG x : {work.left, (work.left + work.right - width) / 2, work.right - width}) {
            require(SetWindowPos(popup.hwnd, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                    "position Compact fixture at the edge or center of its monitor");
            for (const auto& region : card.layout.regions) {
                if (region.hit.action != Action::Detail) continue;
                const auto& r = region.rect;
                const auto slot = MAKELPARAM(card.pixels(r.x + r.w / 2), card.pixels(r.y + r.h / 2));
                require(card.hit(slot) == region.hit, "native hover point hits the selected account slot");
                card.message(WM_MOUSEHOVER, 0, slot);
                RECT placed{};
                require(card.tooltip.visible() && GetWindowRect(popupFor(card.tooltip), &placed), "read the native account tooltip frame");
                const LONG tipWidth = placed.right - placed.left;
                const LONG slotLeft = x + card.pixels(r.x), slotRight = x + card.pixels(r.x + r.w);
                const LONG expectedX = std::clamp((slotLeft + slotRight - tipWidth) / 2,
                                                  work.left, std::max(work.left, work.right - tipWidth));
                require(placed.left == expectedX, "native Compact tooltip centers on each account slot and clamps at the edges");
            }
        }
        SetWindowPos(popup.hwnd, nullptr, original.left, original.top, original.right - original.left,
                     original.bottom - original.top, SWP_NOZORDER | SWP_NOACTIVATE);
        card.model.config.rows.resize(1);
    }
    card.model.config.compact = false;
    card.model.view.setFace(Face::Settings);
    hoverAction(Action::ReorderAccount);
    require(card.tooltip.visible(), "Settings grip describes reordering");

    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    require(GetMonitorInfoW(MonitorFromWindow(popup.hwnd, MONITOR_DEFAULTTONEAREST), &monitor) != FALSE,
            "query monitor work area for Settings anchor test");
    card.model.view.setFace(Face::Gadget);
    card.dpi = dpi;
    const auto gadgetLayout = makeLayout(card.model.config, card.model.view);
    const int cornerX = monitor.rcWork.right - card.pixels(gadgetLayout.width);
    const int cornerY = monitor.rcWork.bottom - card.pixels(gadgetLayout.height);
    SetWindowPos(popup.hwnd, nullptr, cornerX, cornerY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    card.arrange(true);
    RECT before{}, inSettings{}, after{};
    GetWindowRect(popup.hwnd, &before);
    require(before.left == cornerX && before.top == cornerY, "Gadget starts at the bottom-right corner");
    card.model.view.setFace(Face::Settings);
    card.arrange(true);
    GetWindowRect(popup.hwnd, &inSettings);
    require(inSettings.left < before.left && inSettings.top < before.top,
            "Settings shifts inward to stay on screen");
    const auto slider = std::find_if(card.layout.regions.begin(), card.layout.regions.end(),
                                     [](const Region& r) { return r.hit.action == Action::SetOpacity; });
    require(slider != card.layout.regions.end(), "native Settings contains the opacity slider");
    const int sliderY = card.pixels(slider->rect.y + 17);
    const auto sliderPoint = [&](float x) { return MAKELPARAM(card.pixels(x), sliderY); };
    card.message(WM_LBUTTONDOWN, MK_LBUTTON, sliderPoint(101));
    require(card.model.config.opacity == 0 && !fileExists(config), "slider click previews zero on press");
    card.message(WM_MOUSEMOVE, MK_LBUTTON, sliderPoint(164));
    require(card.model.config.opacity == 50 && !fileExists(config), "slider drag previews half opacity");
    card.message(WM_MOUSEMOVE, MK_LBUTTON, sliderPoint(250));
    require(card.model.config.opacity == 100 && !fileExists(config), "captured slider reaches full opacity");
    card.message(WM_LBUTTONUP, 0, sliderPoint(250));
    GetWindowRect(popup.hwnd, &after);
    require(Json::parse(readFileBytes(config))["opacity"].number() == 100 && EqualRect(&inSettings, &after) &&
                !card.model.config.left && !card.model.config.top,
            "releasing outside the slider saves opacity and preserves the native window position");
    card.message(WM_LBUTTONDOWN, MK_LBUTTON, sliderPoint(164));
    card.message(WM_CAPTURECHANGED, 0, 0);
    card.message(WM_LBUTTONUP, 0, sliderPoint(164));
    require(card.model.config.opacity == 100 && Json::parse(readFileBytes(config))["opacity"].number() == 100,
            "losing capture rolls the slider back and ignores a late release");
    card.model.view.setFace(Face::Gadget);
    card.arrange(true);
    GetWindowRect(popup.hwnd, &after);
    require(after.left == before.left && after.top == before.top,
            "closing Settings restores the pre-Settings corner position");

    card.model.view.setFace(Face::Settings);
    card.arrange(true);
    const int movedX = monitor.rcWork.left + 40;
    const int movedY = monitor.rcWork.top + 40;
    SetWindowPos(popup.hwnd, nullptr, movedX, movedY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    card.arrange();
    card.model.view.setFace(Face::Gadget);
    card.arrange(true);
    GetWindowRect(popup.hwnd, &after);
    require(after.left == movedX && after.top == movedY,
            "moving Settings updates the anchor instead of snapping back");

    // Dispatch through the real window procedure but never start polling or create a tray icon.
    struct RestoreProc {
        HWND hwnd;
        LONG_PTR proc;
        ~RestoreProc() {
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, proc);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
    } restore{popup.hwnd, SetWindowLongPtrW(popup.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(GadgetWindow::proc))};
    require(restore.proc != 0, "install the gadget window procedure");
    SetWindowLongPtrW(popup.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&card));
    const auto topmost = [&] { return (GetWindowLongPtrW(popup.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
    const auto order = [&](HWND band) {
        require(SetWindowPos(popup.hwnd, band, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE,
                "change the fixture z-order externally");
    };
    const auto active = GetActiveWindow();
    Popup peer;
    require(peer.hwnd != nullptr, "create independent z-order fixture");
    const auto peerAbove = [&] {
        for (auto window = GetWindow(popup.hwnd, GW_HWNDPREV); window; window = GetWindow(window, GW_HWNDPREV))
            if (window == peer.hwnd) return true;
        return false;
    };
    for (bool enabled : {true, false}) {
        card.model.config.alwaysOnTop = enabled;
        order(HWND_TOPMOST);
        ShowWindow(popup.hwnd, SW_SHOWNOACTIVATE);
        for (int i = 0; i < 3; ++i) {
            const auto foreground = GetForegroundWindow();
            order(HWND_NOTOPMOST);
            require(topmost() == enabled, "external demotion restores topmost only when enabled");
            require(GetForegroundWindow() == foreground, "external demotion recovery does not take foreground focus");
            SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::clockTimer, 0);
            require(topmost() == enabled, "clock preserves the configured z-order band");
        }
        if (enabled) {
            ShowWindow(peer.hwnd, SW_SHOWNOACTIVATE);
            require(SetWindowPos(peer.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) && peerAbove() && topmost(),
                    "another topmost window can cover the card without demoting it");
            SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::clockTimer, 0);
            require(!peerAbove(), "clock raises a covered card even if its topmost style was retained");
            ShowWindow(peer.hwnd, SW_HIDE);
        }
        for (WPARAM reason : {0, PBT_APMRESUMEAUTOMATIC, PBT_APMRESUMESUSPEND}) {
            for (int offset : {-100000, 100000}) {
                require(SetWindowPos(popup.hwnd, nullptr, offset, offset, 0, 0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                        "move the test widget off screen");
                SendMessageW(popup.hwnd, reason ? WM_POWERBROADCAST : WM_DISPLAYCHANGE, reason, 0);
                RECT frame{}, intersection{};
                MONITORINFO nearest{sizeof(nearest), {}, {}, 0};
                require(GetMonitorInfoW(MonitorFromWindow(popup.hwnd, MONITOR_DEFAULTTONEAREST), &nearest) &&
                            GetWindowRect(popup.hwnd, &frame) && IntersectRect(&intersection, &nearest.rcWork, &frame) &&
                            EqualRect(&intersection, &frame) && topmost() == enabled,
                        "display and resume recovery clamp the widget and preserve its z-order band");
            }
        }
        ShowWindow(popup.hwnd, SW_HIDE);
        order(HWND_NOTOPMOST);
        SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::clockTimer, 0);
        require(!topmost() && !IsWindowVisible(popup.hwnd), "topmost recovery leaves hidden windows alone");
        const auto foreground = GetForegroundWindow();
        card.visibility(true);
        require(IsWindowVisible(popup.hwnd) && topmost() == enabled, "show restores the configured z-order band");
        require(GetActiveWindow() == active && GetForegroundWindow() == foreground,
                "z-order recovery and show do not activate the fixture");
        ShowWindow(popup.hwnd, SW_HIDE);
    }

    // A non-default Claude profile fails locally, so the native click can launch a real worker without credentials.
    auto& row = card.model.config.rows.front();
    row.account = {ProviderKind::Claude, joinPath(fixture.home, L"invalid-claude-profile")};
    card.model.config.compact = true;
    card.model.view.spin = 348;
    card.arrange(true);
    const auto at = [&](float x) { return MAKELPARAM(card.pixels(x), card.pixels(21)); };
    const auto inlineRefresh = at(card.layout.width - 36), inlineTaskbar = at(card.layout.width - 14);
    require(card.hit(inlineRefresh) == Hit{Action::Refresh, -1, L"Refresh"} &&
                card.hit(inlineTaskbar) == Hit{Action::ModeTaskbar, -1, L"Taskbar"},
            "Compact has native Refresh and Taskbar hits and tips");
    SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, at(25));
    for (auto target : {inlineRefresh, inlineTaskbar, inlineRefresh}) {
        SendMessageW(popup.hwnd, WM_MOUSEMOVE, 0, target);
        require(card.tooltip.visible() && card.model.view.hoveredRow == -1 &&
                    card.model.view.hoveredAction == card.hit(target).action,
                "Compact control hover replaces the account tip without opening a second popup");
    }
    card.model.options.isolated = false;
    SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, inlineRefresh);
    SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, inlineRefresh);
    require(card.model.view.hoveredAction == Action::Refresh && card.model.view.pressedAction == Action::Surface,
            "refresh repaints the released control as hovered, not pressed");
    card.model.options.isolated = true;
    SendMessageW(popup.hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, inlineRefresh);
    require(card.jobs.fetching(row.account) && card.model.config.compact && !card.tooltip.visible(),
            "Compact Refresh starts a quota fetch, clears the tooltip and does not expand on double-click");
    const auto checkSpin = [&](float angle) {
        const auto glyph = std::ranges::find_if(card.layout.items, [](const Item& item) {
            return item.mark == Mark::Refresh && item.ink == Ink::Secondary;
        });
        require(card.model.view.spin == angle && glyph != card.layout.items.end() && glyph->angle == angle,
                "Compact Refresh tracks each native animation tick");
    };
    checkSpin(348);
    for (float angle : {0.f, 12.f, 24.f}) {
        SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::spinTimer, 0);
        checkSpin(angle);
    }
    const auto deadline = steadyMillis() + 2000;
    while (!card.jobs.empty() && steadyMillis() < deadline) {
        MSG finished{};
        if (PeekMessageW(&finished, popup.hwnd, WorkerQueue::finishedMessage, WorkerQueue::finishedMessage, PM_REMOVE))
            DispatchMessageW(&finished);
        else MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_POSTMESSAGE);
    }
    require(card.jobs.empty() && row.quota.error == "Invalid profile", "the native refresh worker finished locally");
    checkSpin(0);
    SendMessageW(popup.hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, at(25));
    require(card.model.config.displayStyle() == DisplayStyle::Normal, "Compact body double-click returns to Normal");

    card.activate({Action::Settings, -1, {}});
    const auto clickCard = [&](Action action) {
        const auto region = std::ranges::find_if(card.layout.regions, [=](const Region& r) { return r.hit.action == action; });
        require(region != card.layout.regions.end(), "expected card action is visible");
        const auto r = region->rect;
        const auto pos = MAKELPARAM(card.pixels(r.x + r.w / 2), card.pixels(r.y + r.h / 2));
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, pos);
    };
    const auto key = [&](WPARAM k, bool shift = false, bool alt = false) {
        card.keyboard(popup.hwnd, k, shift, alt);
        return card.model.view.focus.action;
    };
    const auto noDrag = [&](HWND target, LPARAM p) {
        SendMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, p);
        SendMessageW(target, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(0, 0));
        require(!card.moved && !card.model.view.reorder.dragging(), "control press cannot drag or reorder");
        SendMessageW(target, WM_CANCELMODE, 0, 0);
    };
    for (auto action : {Action::Done, Action::Account, Action::Remove, Action::ThemeDark,
                        Action::AlwaysOnTop, Action::ToggleStartup, Action::Quit}) {
        const auto it = std::ranges::find_if(card.layout.regions, [=](const Region& r) { return r.hit.action == action; });
        require(it != card.layout.regions.end(), "Settings drag fixture has its control");
        const auto r = it->rect;
        noDrag(popup.hwnd, MAKELPARAM(card.pixels(r.x + r.w / 2), card.pixels(r.y + r.h / 2)));
    }
    require(key(VK_TAB) == Action::Done && key(VK_DOWN) == Action::Account && key(VK_TAB) == Action::Remove &&
            key(VK_TAB, true) == Action::Account && key(VK_END) == Action::Quit && key(VK_HOME) == Action::Done,
            "Settings Tab, arrows and endpoints follow visible control order");
    card.model.view.focus = {Action::SetOpacity, -1, {}};
    key(VK_HOME);
    key(VK_RIGHT);
    key(VK_LEFT, true);
    require(card.model.config.opacity == 4, "slider arrow steps are 5 and shifted 1");
    key(VK_END);
    key(VK_RIGHT);
    require(card.model.config.opacity == 100, "slider clamps at End");
    card.model.view.focus = {Action::ThemeAuto, -1, {}};
    require(key(VK_RIGHT) == Action::ThemeLight && card.model.config.theme == "light" &&
            key(VK_LEFT) == Action::ThemeAuto && card.model.config.theme == "auto", "theme arrows persist choices");
    card.model.config.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
    card.arrange();
    key(VK_HOME);
    key(VK_TAB);
    key(VK_DOWN, false, true);
    require(card.model.view.focus.index == 1 && card.model.config.rows[1].account.provider == ProviderKind::Claude,
            "Alt+Down moves the focused account with its focus");
    key(VK_UP, false, true);
    key(VK_DELETE);
    require(card.model.view.undoCount == 1 && card.model.config.rows.size() == 1, "Delete removes the selected row");
    card.model.view.focus = {Action::UndoRemove, -1, {}};
    key(VK_SPACE);
    require(card.model.config.rows.size() == 2, "Space activates Undo");
    card.model.config.rows.pop_back();
    card.arrange();
    clickCard(Action::Remove);
    clickCard(Action::UndoRemove);
    require(card.model.config.rows.size() == 1 && !card.model.view.undoCount, "native Undo restores the row");
    clickCard(Action::Remove);
    card.activate({Action::ToggleCompact, -1, {}});
    require(card.model.view.face == Face::Gadget && !card.model.view.undoCount && card.model.view.status.empty(),
            "leaving Settings via Compact forgets Undo");

    // Taskbar geometry, horizontal offset clamping, fullscreen shell filters, dragging and mode switching.
    {
        const TaskbarBounds bar4k{{0, 2064, 3840, 2160}, {0, 0, 3840, 2160}, 192};
        const POINT screenPos = resolveTaskbarPosition(bar4k, 680, 80, false);
        const POINT relPos = resolveTaskbarPosition(bar4k, 680, 80, true);
        require(screenPos.x == 8 && screenPos.y == 2064 + (96 - 80) / 2 &&
                    relPos.x == 8 && relPos.y == (96 - 80) / 2,
                "taskbar position docks tightly at the left and centers vertically at high DPI");
        const POINT customRel = resolveTaskbarPosition(bar4k, 680, 80, true, 120.0);
        const POINT clampedLow = resolveTaskbarPosition(bar4k, 680, 80, true, -50.0);
        const POINT clampedHigh = resolveTaskbarPosition(bar4k, 680, 80, true, 5000.0);
        require(customRel.x == 240 && customRel.y == (96 - 80) / 2 &&
                    clampedLow.x == 8 && clampedHigh.x == 3840 - 680 - 8 &&
                    resolveTaskbarPosition(bar4k, 680, 80, true, 1e308).x == clampedHigh.x,
                "custom taskbar horizontal offset scales by DPI and clamps within taskbar margins");

        const TaskbarBounds vertical{{-48, 0, 0, 1080}, {-1920, 0, 0, 1080}, 96, popup.hwnd};
        card.model.config.setDisplayStyle(DisplayStyle::Taskbar);
        card.prepareTaskbarLayout(vertical);
        const POINT right = resolveTaskbarPosition(vertical, 320, 40, false, 5000);
        const POINT left = resolveTaskbarPosition(vertical, 320, 40, false, -50);
        require(card.stripView.maxWidth == 1912 && right.x == -324 && left.x == -1916 && right.y == 520 &&
                    resolveTaskbarPosition(vertical, 320, 40).x == right.x,
                "a vertical tray on a negative-origin monitor uses the monitor width and clamps both ends");
        card.presentTaskbar(vertical, true, true);
        require(card.taskbarHwnd && !GetParent(card.taskbarHwnd) &&
                    (GetWindowLongPtrW(card.taskbarHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST),
                "a vertical tray does not clip the horizontal pill inside a narrow child window");
        card.destroyTaskbarWindow();
        // SetLayeredWindowAttributes prevents UpdateLayeredWindow on this child, not on the fallback popup.
        static HWND rejectedChild{};
        const auto originalClass = card.taskbarClassName;
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"QuotaGadget.Test.ChildPaintFailure";
        wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            if (msg == WM_STYLECHANGED && wp == static_cast<WPARAM>(GWL_STYLE) &&
                (GetWindowLongPtrW(w, GWL_STYLE) & WS_CHILD) && SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA))
                rejectedChild = w;
            return GadgetWindow::proc(w, msg, wp, lp);
        };
        require(RegisterClassW(&wc) != 0, "register layered child paint fixture");
        card.taskbarClassName = wc.lpszClassName;
        auto horizontal = bar4k;
        horizontal.trayWindow = popup.hwnd;
        card.presentTaskbar(horizontal, true, true);
        require(rejectedChild && !IsWindow(rejectedChild) && card.failedAttachTray == popup.hwnd &&
                    card.taskbarHwnd && !card.attachedToTaskbar &&
                    (GetWindowLongPtrW(card.taskbarHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST),
                "initial layered child paint failure immediately replaces the child with a topmost popup");
        card.destroyTaskbarWindow();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        card.taskbarClassName = originalClass;
        card.model.config.setDisplayStyle(DisplayStyle::Compact);

        const RECT bottomWork{0, 0, 1920, 1032};
        const RECT bottomSettings = placeTaskbarPopupRect(bottomWork, {600, 1036, 850, 1076}, {286, 360}, 6);
        const RECT rightEdgeSettings = placeTaskbarPopupRect(bottomWork, {1750, 1036, 1916, 1076}, {286, 360}, 6);
        const RECT topWork{0, 48, 1920, 1080};
        const RECT topSettings = placeTaskbarPopupRect(topWork, {600, 4, 850, 44}, {286, 360}, 6);
        require(bottomSettings.left == 582 && bottomSettings.bottom == 1030 &&
                    rightEdgeSettings.right == 1920 && rightEdgeSettings.bottom == 1030 &&
                    topSettings.left == 582 && topSettings.top == 50,
                "taskbar Settings opens directly beside the taskbar pill and clamps inside the work area");

        const RECT mon4k{0, 0, 3840, 2160};
        require(isTaskbarVisibleOnMonitor({0, 2064, 3840, 2160}, mon4k) &&
                    !isTaskbarVisibleOnMonitor({0, 2158, 3840, 2254}, mon4k) &&
                    rectCoversMonitor({0, 0, 3840, 2160}, mon4k) &&
                    !rectCoversMonitor({0, 0, 3840, 2064}, mon4k) &&
                    isIgnoredShellClass(L"Windows.UI.Core.CoreWindow") &&
                    isIgnoredShellClass(L"XamlExplorerHostIslandWindow") &&
                    isIgnoredShellClass(L"TopLevelWindowForOverflowXamlIsland") &&
                    isIgnoredShellClass(L"Progman") && !isIgnoredShellClass(L"Chrome_WidgetWin_1"),
                "taskbar visibility and fullscreen checks ignore Windows shell flyouts");

        // Place the floating window at the top-right before switching to Taskbar.
        const int floatingX = monitor.rcWork.right - card.pixels(normalCardWidth);
        const int floatingY = monitor.rcWork.top + 10;
        SetWindowPos(popup.hwnd, nullptr, floatingX, floatingY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        card.placedOrigin.reset();
        card.arrange(true);
        RECT floatingBefore{};
        require(GetWindowRect(popup.hwnd, &floatingBefore) != FALSE, "read floating card origin before Taskbar");

        card.model.config.hidden = true;
        card.model.config.setDisplayStyle(DisplayStyle::Taskbar);
        const auto checkHidden = [&] {
            card.arrange(true);
            SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::taskbarTimer, 0);
            require(!card.taskbarTimerActive && !card.taskbarHwnd && !IsWindowVisible(popup.hwnd),
                    "hidden Taskbar does not create a window or restart polling, even on a stale timer tick");
        };
        checkHidden();
        card.visibility(true);
        require(card.taskbarTimerActive && card.taskbarHwnd, "show resumes Taskbar polling and creates the pill");
        card.tray.update(popup.hwnd, dpi, GadgetWindow::trayEvent, false, L"Taskbar test");
        if (card.tray) {
            card.visibility(false);
            require(card.model.config.hidden && !card.taskbarTimerActive, "hiding stops the Taskbar timer immediately");
            card.tray.remove(popup.hwnd);
        } else {
            card.model.config.hidden = true; // Headless runners have no notification area.
        }
        checkHidden();
        card.model.config.setDisplayStyle(DisplayStyle::Normal);
        card.model.config.hidden = false;
        card.model.config.left.reset();
        card.model.config.top.reset();
        card.model.config.taskbarOffset.reset();
        card.arrange(true);
        const auto clickMode = [&](Action expected) {
            const auto spot = MAKELPARAM(card.pixels(171), card.pixels(15));
            require(card.hit(spot).action == expected, "pinned middle slot has expected mode action");
            SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, spot);
            SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, spot);
        };
        card.model.config.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
        card.model.config.rows.front().quota.windows = {{"Gemini 5h", 14, 0}};
        require(key(VK_HOME) == Action::Freshness && card.tooltip.visible() && key(VK_TAB) == Action::Refresh &&
                key(VK_TAB) == Action::ModeCompact && key(VK_TAB) == Action::Settings && key(VK_END) == Action::Detail,
                "Normal keyboard route includes freshness, three controls and the card");
        for (int x : {30, 146, 171, 196}) noDrag(popup.hwnd, at(static_cast<float>(x)));
        clickMode(Action::ModeCompact);
        require(card.model.config.displayStyle() == DisplayStyle::Compact,
                "Normal toolbar click switches to the Compact pill");
        require(key(VK_HOME) == Action::Detail && card.tooltip.visible() &&
                key(VK_RIGHT) == Action::Refresh && key(VK_END) == Action::ModeTaskbar, "Compact keyboard route");
        noDrag(popup.hwnd, at(card.layout.width - 36));
        noDrag(popup.hwnd, at(card.layout.width - 14));
        const auto dockPoint = at(card.layout.width - 14);
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, dockPoint);
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, dockPoint);
        require(card.model.config.taskbar && card.model.config.displayStyle() == DisplayStyle::Taskbar &&
                    card.taskbarHwnd != nullptr && IsWindow(card.taskbarHwnd) &&
                    !IsWindowVisible(popup.hwnd) && card.taskbarLayout.height == 30 && card.movable(Action::Surface),
                "switching to Taskbar hides the floating card and creates the horizontally draggable taskbar strip");
        require(SendMessageW(card.taskbarHwnd, WM_MOUSEACTIVATE, 0, 0) == MA_ACTIVATE,
                "clicking the taskbar strip permits keyboard focus");

        const auto stripWidth = [&] {
            RECT rect{};
            require(GetClientRect(card.taskbarHwnd, &rect) != FALSE, "read taskbar strip width");
            return rect.right;
        };
        const auto stripAt = [&](float x) { return MAKELPARAM(card.pixels(x, card.taskbarHwnd), card.pixels(21, card.taskbarHwnd)); };
        SendMessageW(card.taskbarHwnd, WM_MOUSEHOVER, 0, stripAt(25));
        checkRichHover(card.taskbarDpi);
        const LONG restWidth = stripWidth();
        SendMessageW(card.taskbarHwnd, WM_KEYDOWN, VK_TAB, 0);
        require(card.stripView.focus.action == Action::Detail && card.tooltip.visible() && stripWidth() > restWidth,
                "Tab expands the resting strip and shows account detail");
        SendMessageW(card.taskbarHwnd, WM_KEYDOWN, VK_END, 0);
        require(card.stripView.focus.action == Action::ModeNormal, "End reaches strip Float");
        SendMessageW(card.taskbarHwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        const auto padding = stripAt(card.taskbarLayout.width - 1);
        require(card.hit(padding, card.taskbarHwnd).action == Action::Surface, "trailing inset is clear at rest");
        SendMessageW(card.taskbarHwnd, WM_MOUSEMOVE, 0, padding);
        require(stripWidth() > restWidth && card.hit(padding, card.taskbarHwnd).action == Action::Surface &&
                    card.hit(stripAt(card.taskbarLayout.width - 36), card.taskbarHwnd) == Hit{Action::Refresh, -1, L"Refresh"} &&
                    card.hit(stripAt(card.taskbarLayout.width - 14), card.taskbarHwnd) == Hit{Action::ModeNormal, -1, L"Float"},
                "entering taskbar padding widens the native window and exposes Refresh and Float");
        SendMessageW(card.taskbarHwnd, WM_MOUSELEAVE, 0, 0);
        require(stripWidth() == restWidth && card.taskbarLayout.glassOpacity == 0,
                "leaving taskbar padding immediately restores the transparent rest width");
        SendMessageW(card.taskbarHwnd, WM_MOUSEMOVE, 0, padding);
        noDrag(card.taskbarHwnd, stripAt(card.taskbarLayout.width - 36));
        noDrag(card.taskbarHwnd, stripAt(card.taskbarLayout.width - 14));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(card.taskbarLayout.width - 14));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONUP, 0, stripAt(-10));
        require(card.model.config.taskbar && card.taskbarHwnd && stripWidth() == restWidth && card.taskbarLayout.glassOpacity == 0,
                "releasing Float outside the strip returns to rest without undocking");

        // Drag the taskbar pill right while applying vertical pointer delta: X moves and saves, Y stays centered.
        RECT tbBefore{}, tbMoved{}, tbAfter{};
        require(GetWindowRect(card.taskbarHwnd, &tbBefore) != FALSE, "read initial taskbar pill frame");
        const int dragPx = card.pixels(80);
        const LPARAM downPt = MAKELPARAM(card.pixels(20), card.pixels(20));
        const LPARAM dragPt = MAKELPARAM(card.pixels(20) + dragPx, card.pixels(20) + card.pixels(30));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONDOWN, MK_LBUTTON, downPt);
        SendMessageW(card.taskbarHwnd, WM_MOUSEMOVE, MK_LBUTTON, dragPt);
        require(GetWindowRect(card.taskbarHwnd, &tbMoved) != FALSE &&
                    tbMoved.left > tbBefore.left && tbMoved.top == tbBefore.top,
                "dragging in the taskbar moves horizontally while staying vertically centered");
        SendMessageW(card.taskbarHwnd, WM_LBUTTONUP, 0, downPt);
        require(GetWindowRect(card.taskbarHwnd, &tbAfter) != FALSE && tbAfter.left == tbMoved.left &&
                    card.model.config.taskbarOffset && *card.model.config.taskbarOffset > taskbarLeftMargin &&
                    !card.model.config.left && !card.model.config.top &&
                    loadConfigFile(config).taskbarOffset == card.model.config.taskbarOffset,
                "releasing a taskbar drag persists taskbarOffset without overwriting floating coordinates");

        // Cancelling a taskbar drag snaps back to the committed offset.
        SendMessageW(card.taskbarHwnd, WM_LBUTTONDOWN, MK_LBUTTON, downPt);
        SendMessageW(card.taskbarHwnd, WM_MOUSEMOVE, MK_LBUTTON, dragPt);
        SendMessageW(card.taskbarHwnd, WM_CAPTURECHANGED, 0, 0);
        RECT tbSnapped{};
        require(GetWindowRect(card.taskbarHwnd, &tbSnapped) != FALSE && tbSnapped.left == tbAfter.left,
                "cancelling a taskbar drag restores the saved taskbar position");

        const HWND strip = card.taskbarHwnd;
        ShowWindow(peer.hwnd, SW_SHOWNOACTIVATE);
        const auto toggle = [&](LPARAM where) {
            // SendMessage skips USER32's activation step. Use a same-thread stand-in for
            // Shell_TrayWnd so the child-strip sequence also runs on headless builders.
            const bool open = card.flyoutOpen();
            const auto response = SendMessageW(strip, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(peer.hwnd),
                                               MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN));
            if (open && response == MA_ACTIVATE) SetActiveWindow(peer.hwnd);
            SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, where);
            const bool retained = card.flyoutOpen() && GetFocus() == popup.hwnd;
            SendMessageW(strip, WM_LBUTTONUP, 0, where);
            if (open) require(response == MA_NOACTIVATE && retained && !card.flyoutOpen(),
                              "strip retains flyout focus through mouse-down and closes exactly once on release");
        };
        const auto verifyPinnedFlyout = [&] {
            RECT resting{}, hovered{}, left{}, stripResting{}, stripHovered{};
            const float restingDip = card.taskbarLayout.width;
            require(!card.stripView.hovered && GetWindowRect(popup.hwnd, &resting) != FALSE &&
                        GetWindowRect(strip, &stripResting) != FALSE,
                    "read resting frames with the taskbar flyout open");
            SendMessageW(strip, WM_MOUSEMOVE, 0, padding);
            const float expandedDip = card.taskbarLayout.viewport.w + compactControlsWidth;
            require(card.taskbarLayout.width == expandedDip && stripWidth() == card.pixels(expandedDip, strip) &&
                        GetWindowRect(popup.hwnd, &hovered) != FALSE && EqualRect(&resting, &hovered),
                    "the open flyout keeps the exact same frame when hover widens the strip");
            require(GetWindowRect(strip, &stripHovered) != FALSE && stripHovered.left == stripResting.left,
                    "hover leaves the strip origin fixed even at the right placement limit");
            SendMessageW(strip, WM_MOUSELEAVE, 0, 0);
            require(stripWidth() == card.pixels(restingDip, strip) &&
                        GetWindowRect(popup.hwnd, &left) != FALSE && EqualRect(&resting, &left) && card.flyoutOpen(),
                    "the open flyout keeps the exact same frame when the strip returns to its resting width");
        };
        toggle(downPt);
        require(card.model.view.barFlyout && card.layout.width == normalCardWidth && IsWindowVisible(popup.hwnd) &&
                    card.taskbarHwnd == strip, "strip body opens a Normal flyout without replacing the strip");
        SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, MAKELPARAM(card.pixels(25), card.pixels(60)));
        require(!card.tooltip.visible(), "anchored Normal flyout does not duplicate the hovered card");
        verifyPinnedFlyout();
        require(GetActiveWindow() == popup.hwnd && GetFocus() == popup.hwnd, "flyout opens active with keyboard focus");
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_ESCAPE, 0);
        require(!IsWindowVisible(popup.hwnd) && card.taskbarHwnd == strip, "Escape hides only the card");
        toggle(padding);
        const auto quickMenu = [&] {
            const bool foreground = GetForegroundWindow() == popup.hwnd;
            SendMessageW(popup.hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(popup.hwnd), -1);
            const HWND menu = card.menu.window;
            if (!foreground && menu && !card.menu.visible()) {
                // Background runners cannot claim the foreground. Exercise the same
                // owned popup with thread-local activation and capture instead.
                card.menu.showing = true;
                ShowWindow(menu, SW_SHOW);
                SetActiveWindow(menu);
                SetCapture(menu);
            }
            require(menu && card.menu.visible() && GetCapture() == menu && card.flyoutOpen(),
                    "the owned quick menu takes capture without dismissing the flyout");
            return menu;
        };
        SendMessageW(quickMenu(), WM_KEYDOWN, VK_ESCAPE, 0);
        require(!card.menu.visible() && GetFocus() == popup.hwnd && card.flyoutOpen(),
                "closing the quick menu returns keyboard focus to the flyout");
        const HWND capturedMenu = quickMenu();
        SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::taskbarTimer, 0);
        POINT onCard{1, 1};
        MapWindowPoints(popup.hwnd, capturedMenu, &onCard, 1);
        SendMessageW(capturedMenu, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(onCard.x, onCard.y));
        require(!card.menu.visible() && card.flyoutOpen(), "a captured click on the card closes only its menu");
        SendMessageW(quickMenu(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(-3000, -3000));
        require(!card.menu.visible() && !card.flyoutOpen(), "a captured click outside both dismisses menu and flyout");
        toggle(downPt);
        quickMenu();
        SetActiveWindow(peer.hwnd);
        require(!card.menu.visible() && !card.flyoutOpen(), "outside activation from the menu dismisses the flyout");
        toggle(padding);
        SetActiveWindow(peer.hwnd);
        require(!card.flyoutOpen() && card.taskbarHwnd == strip, "outside activation dismisses only the flyout");
        toggle(downPt);
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, downPt);
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_ESCAPE, 0);
        SendMessageW(strip, WM_LBUTTONUP, 0, downPt);
        require(!card.flyoutOpen() && !card.captured, "Escape during a strip press cancels the pending toggle");
        toggle(downPt);
        SendMessageW(popup.hwnd, WM_ACTIVATE, WA_INACTIVE, 0);
        require(!card.flyoutOpen(), "deactivation without a next HWND also closes the flyout");
        toggle(downPt);
        const bool foreground = GetForegroundWindow() == popup.hwnd;
        SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::taskbarTimer, 0);
        require(card.flyoutOpen() == foreground, "taskbar polling leaves only a foreground flyout open");
        if (foreground) SendMessageW(GetFocus(), WM_KEYDOWN, VK_ESCAPE, 0);

        const auto savedOffset = card.model.config.taskbarOffset;
        card.model.config.taskbarOffset = 1'000'000;
        card.arrange();
        toggle(padding);
        require(card.flyoutOpen(), "the strip's Surface hit opens the flyout at the right placement limit");
        verifyPinnedFlyout();
        toggle(padding);
        require(!card.flyoutOpen() && !IsWindowVisible(popup.hwnd) && card.taskbarHwnd == strip,
                "clicking the strip body a second time closes only the flyout");
        card.model.config.taskbarOffset = savedOffset;
        card.arrange();

        toggle(downPt);
        clickCard(Action::Refresh);
        require(card.flyoutOpen() && GetFocus() == popup.hwnd, "Refresh leaves the flyout focused");
        clickCard(Action::Settings);
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_HOME, 0);
        require(card.flyoutOpen() && card.model.view.face == Face::Settings &&
                    card.model.view.focus.action != Action::Surface, "docked Settings supports keyboard navigation");
        toggle(downPt);
        ShowWindow(peer.hwnd, SW_HIDE);

        card.activate({Action::Settings, -1, {}});
        RECT settingsFromTb{};
        MONITORINFO tbMon{sizeof(tbMon), {}, {}, 0};
        require(card.flyoutOpen() && card.taskbarHwnd == strip && IsWindowVisible(popup.hwnd) &&
                    GetWindowRect(popup.hwnd, &settingsFromTb) != FALSE &&
                    GetMonitorInfoW(MonitorFromRect(&tbAfter, MONITOR_DEFAULTTONEAREST), &tbMon) != FALSE,
                "opening Settings from Taskbar retains the taskbar strip and shows the Settings card");
        const RECT expectedSettings = placeTaskbarPopupRect(
            tbMon.rcWork, tbAfter,
            {settingsFromTb.right - settingsFromTb.left, settingsFromTb.bottom - settingsFromTb.top},
            card.pixels(6));
        require(EqualRect(&settingsFromTb, &expectedSettings),
                "opening Settings from Taskbar anchors Settings right beside the taskbar pill instead of the floating corner");

        card.activate({Action::Done, -1, {}});
        RECT tbRestored{};
        require(card.model.config.taskbar && card.taskbarHwnd != nullptr && !IsWindowVisible(popup.hwnd) &&
                    GetWindowRect(card.taskbarHwnd, &tbRestored) != FALSE && tbRestored.left == tbAfter.left && card.taskbarHwnd == strip,
                "closing Settings returns to Taskbar at the saved offset without recreating the strip");

        const auto restoredFloatingNormal = [&] {
            RECT normalAfter{};
            return card.model.config.displayStyle() == DisplayStyle::Normal && !card.taskbarHwnd &&
                   !card.model.view.barFlyout && IsWindowVisible(popup.hwnd) &&
                   GetWindowRect(popup.hwnd, &normalAfter) != FALSE &&
                   normalAfter.left == floatingBefore.left && normalAfter.top == floatingBefore.top;
        };
        SendMessageW(strip, WM_MOUSEMOVE, 0, padding);
        require(!card.flyoutOpen(), "the flyout is closed before clicking the strip's Float button");
        toggle(stripAt(card.taskbarLayout.width - 14));
        require(restoredFloatingNormal(), "Float on the strip undocks directly to Normal at the original floating position");

        card.activate({Action::ModeTaskbar, -1, {}});
        SendMessageW(card.taskbarHwnd, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(20));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONUP, 0, stripAt(20));
        require(card.flyoutOpen(), "the strip can reopen a flyout after redocking");
        clickMode(Action::ModeNormal);
        require(restoredFloatingNormal(), "Float from the flyout toolbar restores the original floating position");

        card.activate({Action::ModeTaskbar, -1, {}});
        card.activate({Action::ToggleFlyout, -1, {}});
        card.activate({Action::ModeCompact, -1, {}});
        require(card.model.config.displayStyle() == DisplayStyle::Compact && !card.taskbarHwnd && IsWindowVisible(popup.hwnd),
                "the explicit Compact command still undocks to floating Compact");

        // Opening Settings from Taskbar and switching directly to Compact also restores the original floating corner.
        card.activate({Action::ModeTaskbar, -1, {}});
        card.activate({Action::Settings, -1, {}});
        card.activate({Action::ModeCompact, -1, {}});
        RECT compactAfter{};
        require(!card.model.config.taskbar && card.taskbarHwnd == nullptr && card.model.config.compact &&
                    IsWindowVisible(popup.hwnd) && GetWindowRect(popup.hwnd, &compactAfter) != FALSE &&
                    compactAfter.top == floatingBefore.top,
                "switching from Taskbar Settings to Compact restores the floating desktop position");
        card.activate({Action::ModeNormal, -1, {}});
        require(card.model.config.displayStyle() == DisplayStyle::Normal,
                "switching to Normal restores the large floating card");
        card.activate({Action::ModeTaskbar, -1, {}});
        card.activate({Action::ToggleFlyout, -1, {}});
        const auto body = MAKELPARAM(card.pixels(25), card.pixels(60));
        require(card.hit(body).action == Action::Detail, "drag from flyout body below pinned controls");
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, body);
        SendMessageW(popup.hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(card.pixels(80), card.pixels(-80)));
        RECT drop{}, detached{};
        GetWindowRect(popup.hwnd, &drop);
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, body);
        require(!card.taskbarHwnd && card.model.config.displayStyle() == DisplayStyle::Normal &&
                    GetWindowRect(popup.hwnd, &detached) && EqualRect(&drop, &detached) &&
                    loadConfigFile(config).left == card.model.config.left,
                "dragging the flyout detaches in place and saves its position");
        ShowWindow(popup.hwnd, SW_HIDE);
    }
}

void resetMenuFixture(const std::wstring& home, const AccountSpec& account) {
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM for the reset popup");
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    struct Owner {
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1,
                                    nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~Owner() { if (hwnd) DestroyWindow(hwnd); }
    } popup;
    require(popup.hwnd != nullptr, "create hidden reset menu owner");
    // Only the fixture CLI and tokenless synthetic account are present. Construct
    // the host without starting the app, discovery, polling or automatic updates.
    GadgetWindow card({joinPath(home, L"reset-ui.json"), false, true});
    card.hwnd = popup.hwnd;
    struct RestoreProc {
        HWND hwnd;
        LONG_PTR proc;
        ~RestoreProc() {
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, proc);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
    } restore{popup.hwnd, SetWindowLongPtrW(popup.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(GadgetWindow::proc))};
    SetWindowLongPtrW(popup.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&card));
    auto& menu = card.menu;
    HWND resetPopup = createFramelessPopup(popup.hwnd, L"QuotaGadget.Test.ResetMenu", PopupMenuWindow::proc<PopupMenuWindow>, 0,
                                           {0, 0, 320, 280}, &menu);
    require(resetPopup != nullptr, "create hidden saved reset popup");
    menu.owner = popup.hwnd;
    auto& rows = card.model.config.rows;
    rows = {{{ProviderKind::Codex, defaultProfileDir(ProviderKind::Codex)}, {}}, {account, {}}};
    auto& target = rows.back();
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    require(GetMonitorInfoW(MonitorFromWindow(popup.hwnd, MONITOR_DEFAULTTONEAREST), &monitor) != FALSE,
            "query monitor work area for the Compact popup");
    const auto calls = joinPath(account.profileDir, L"reset-calls");
    writeFileAtomic(joinPath(account.profileDir, L"reset-reply"), R"({"id":2,"result":{"outcome":"reset"}})");
    const auto menuClick = [&](Action action) {
        for (const auto& r : menu.layout.regions) {
            if (r.hit.action != action) continue;
            const auto point = MAKELPARAM(r.rect.x + 10, r.rect.y + r.rect.h / 2);
            SendMessageW(resetPopup, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(resetPopup, WM_LBUTTONUP, 0, point);
            return;
        }
        throw std::runtime_error("missing reset menu action");
    };
    for (bool compact : {false, true}) {
        const auto before = fileExists(calls) ? readFileBytes(calls) : std::string{};
        target.quota.windows = {{"5h", 0, 0}, {"Week", 12, 0}};
        target.quota.savedResets = 2;
        target.quota.email = "second@example.test";
        target.quota.codexAccountId = "acct_fixture";
        card.model.config.compact = compact;
        card.layout = makeLayout(card.model.config, card.model.view);
        const auto rowPoint = compact ? MAKELPARAM(card.pixels(94), card.pixels(20))
                                      : MAKELPARAM(card.pixels(25), card.pixels(140));
        bool above = false;
        const auto checkClearance = [&] {
            if (!compact) return;
            RECT frame{}, pill{};
            require(GetWindowRect(resetPopup, &frame) && GetWindowRect(popup.hwnd, &pill),
                    "read the native Compact popup and pill frames");
            require(pill.bottom - pill.top == 30 && (above ? pill.top - frame.bottom : frame.top - pill.bottom) == 6 &&
                    frame.left >= monitor.rcWork.left && frame.right <= monitor.rcWork.right,
                    "Compact menu stays six DIP clear of the 30 DIP pill and inside the work area");
        };
        const auto open = [&] {
            const auto* row = card.model.selectResetRow(card.hit(rowPoint));
            require(row == &target, "native card hit selects the second Codex account");
            menu.items = buildWidgetContextMenu(compact, row);
            menu.layout = buildPopupMenuLayout(menu.items, false, menu.dpi / 96.f);
            if (compact) {
                const auto& work = monitor.rcWork;
                const LONG y = above ? work.bottom - 30 : work.top;
                SetWindowPos(popup.hwnd, nullptr, work.left + 8, y, static_cast<int>(card.layout.width), 30,
                             SWP_NOACTIVATE | SWP_NOZORDER);
                RECT pill{};
                require(GetWindowRect(popup.hwnd, &pill) != FALSE, "read Compact anchor");
                menu.compactCard = pill;
                const POINT anchor{pill.left + 94, pill.top + 20};
                const SIZE size{static_cast<LONG>(menu.layout.width), static_cast<LONG>(menu.layout.height)};
                const RECT r = placePopupMenuRect(work, anchor, size, 6, false, &pill);
                SetWindowPos(resetPopup, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                             SWP_NOACTIVATE | SWP_NOZORDER);
                require(r.left == anchor.x, "Compact popup horizontal anchor follows the clicked account");
                checkClearance();
            }
            menu.showing = true;
        };
        const auto confirmMenu = [&] {
            open();
            menuClick(Action::UseReset);
            checkClearance();
            require(menu.visible() && menu.window == resetPopup && menu.items.front().label == L"Codex · second@example.test" &&
                        menu.items[1].label == L"Reset quota to 100%? (2 saved)" && card.jobs.empty(),
                    "Use Reset changes the same popup to confirmation for the hit account");
        };
        const auto didNotConsume = [&] {
            return card.jobs.empty() && target.quota.savedResets == 2 &&
                   (fileExists(calls) ? readFileBytes(calls) : std::string{}) == before;
        };
        const auto checkDismissal = [&](auto dismiss) {
            confirmMenu();
            dismiss();
            require(!menu.visible() && didNotConsume() && card.model.view.status.empty() && !card.tooltip.visible(),
                    "dismissal closes the menu without spending a credit or showing status");
        };
        checkDismissal([&] { menuClick(Action::CancelReset); });
        checkDismissal([&] { SendMessageW(resetPopup, WM_KEYDOWN, VK_ESCAPE, 0); });
        above = true;
        checkDismissal([&] { SendMessageW(resetPopup, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(-10, -10)); });

        ShowWindow(popup.hwnd, SW_SHOWNOACTIVATE);
        for (const auto action : {Action::UseReset, Action::ConfirmReset}) {
            for (const auto reason : {L"Quota is already at 100%.", L"A saved reset is already in progress.",
                                      L"Saved resets are unavailable in isolated mode."}) {
                const std::wstring_view expected = reason;
                const bool full = expected == L"Quota is already at 100%.";
                const bool busy = expected == L"A saved reset is already in progress.";
                const bool isolated = !full && !busy;
                if (isolated && action == Action::UseReset) continue;
                if (action == Action::UseReset) open();
                else confirmMenu();
                if (full) target.quota.windows.back().usedPercent = 0;
                if (busy) card.model.view.resetting = rows.front().account;
                card.model.options.isolated = isolated;
                POINT cursor{};
                require(GetCursorPos(&cursor) && SetWindowPos(popup.hwnd, nullptr,
                            std::min(cursor.x, monitor.rcWork.left) - card.pixels(card.layout.width) - 64, cursor.y,
                            0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE),
                        "put the visible tooltip owner off-screen without moving the user's cursor");
                menuClick(action);
                require(!menu.visible() && didNotConsume() && card.model.view.resetting.has_value() == busy &&
                            card.model.view.status == expected && card.tooltip.visible() && card.resetStatusAnchor,
                        "racing reset action closes the menu and shows its reason without spending a credit");

                POINT anchor = *card.resetStatusAnchor;
                require(ScreenToClient(popup.hwnd, &anchor), "read the reset status anchor in client coordinates");
                const auto statusPoint = [&](int dx, int dy) { return MAKELPARAM(anchor.x + dx, anchor.y + dy); };
                const int slop = card.dpi * 4 / 96;
                for (int dx : {-slop, 0, slop}) {
                    for (int dy : {-slop, 0, slop}) {
                        SendMessageW(popup.hwnd, WM_MOUSEMOVE, 0, statusPoint(dx, dy));
                        require(card.tooltip.visible() && card.resetStatusAnchor,
                                "synthetic mouse moves within the four-DIP box keep reset feedback visible");
                    }
                }
                SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, statusPoint(0, 0));
                require(card.tooltip.visible(), "a queued hover does not replace reset feedback");
                SendMessageW(popup.hwnd, WM_MOUSEMOVE, 0, action == Action::UseReset
                                 ? statusPoint(slop + 1, 0) : statusPoint(0, -slop - 1));
                require(!card.tooltip.visible() && !card.resetStatusAnchor && card.model.view.status == expected,
                        "moving past four DIP in either axis restores normal hover");
                SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, rowPoint);
                require(card.tooltip.visible() == compact, "after reset feedback, account hover follows the display mode");
                target.quota.windows.back().usedPercent = 12;
                card.model.view.resetting.reset();
                card.model.options.isolated = false;
                card.model.view.status.clear();
                card.clearTip();
            }
        }
        ShowWindow(popup.hwnd, SW_HIDE);
        confirmMenu();
        menuClick(Action::ConfirmReset);
        require(std::ranges::any_of(card.layout.items, [](const Item& item) {
                    return item.mark == Mark::Refresh && item.ink == Ink::Accent;
                }), "Confirm lays out the accent spinner before the first timer tick");
        const auto deadline = steadyMillis() + 15000;
        while (!card.jobs.empty() && steadyMillis() < deadline) {
            MSG finished{};
            if (PeekMessageW(&finished, popup.hwnd, WorkerQueue::finishedMessage, WorkerQueue::finishedMessage, PM_REMOVE))
                DispatchMessageW(&finished);
            else MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_POSTMESSAGE);
        }
        const auto after = readFileBytes(calls);
        require(!menu.visible() && card.jobs.empty() && !card.model.view.resetting && target.quota.savedResets == 1 &&
                target.quota.windows.size() == 1 && target.quota.windows.front().usedPercent == 0 &&
                after.starts_with(before) && Json::parse(std::string_view(after).substr(before.size()))["method"].stringView() ==
                    "account/rateLimitResetCredit/consume", "Confirm consumes once and refreshes the selected fixture account");
    }
}

} // namespace qg::test
