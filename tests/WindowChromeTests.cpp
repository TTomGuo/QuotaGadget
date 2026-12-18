#include "ui/GadgetWindow.h"
#include "PixelReadback.h"
#include "ProviderFixtures.h"
#include <algorithm>
#include <cstdio>
#include <dwmapi.h>
#include <objbase.h>
#include <stdexcept>

namespace qg::test {

namespace {
void checkTaskbarScaling() {
    // A monitor above and left of the primary. Each edge uses the same stored quarter-DIP positions.
    constexpr RECT monitor{-1920, -1080, 0, 0};
    for (const UINT dpi : {96u, 120u, 144u, 168u, 192u}) {
        const LONG h = MulDiv(48, dpi, 96), width = MulDiv(302, dpi, 96), height = MulDiv(40, dpi, 96);
        const LONG margin = MulDiv(4, dpi, 96);
        for (const RECT bar : {RECT{-1920, -h, 0, 0}, RECT{-1920, -1080, 0, -1080 + h},
                               RECT{-1920, -1080, -1920 + h, 0}, RECT{-h, -1080, 0, 0}}) {
            const TaskbarBounds bounds{bar, monitor, dpi};
            for (int quarters : {-40, 16, 401, 402, 403, 404, 8000}) {
                const auto child = resolveTaskbarPosition(bounds, width, height, true, quarters / 4.);
                const auto screen = resolveTaskbarPosition(bounds, width, height, false, quarters / 4.);
                const LONG pixel = MulDiv(quarters, dpi, 4 * 96);
                require(child.x + bar.left == screen.x && child.y + bar.top == screen.y &&
                            screen.x == monitor.left + std::clamp(pixel, margin, 1920 - width - margin),
                        "fractional DIP rounding and negative screen origins agree across all taskbar edges");
            }
        }
    }
}
} // namespace

void windowChrome() {
    checkTaskbarScaling();
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM for native surfaces");

    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;

    struct Popup {
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"STATIC", L"", WS_POPUP, -3200,
                                    -3200, 128, 128, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);

        ~Popup() {
            if (hwnd) DestroyWindow(hwnd);
        }
    } popup, trayParent;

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
        require(main.paint(popup.hwnd, frame, 96) && secondary.paint(peer.hwnd, frame, 96),
                "paint sibling surfaces");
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
        require(!layered.lastLayout && layered.paint(peer.hwnd, frame, 144),
                "detach invalidates the previous frame");
    }

    const UINT dpi = GetDpiForWindow(popup.hwnd);

    struct SettingsFixture {
        std::wstring home = joinPath(temporaryDirectory(), randomPathId());

        ~SettingsFixture() { removeTemporaryTree(home); }
    } fixture;

    const auto config = joinPath(fixture.home, L"accounts.json");
    GadgetWindow card({config, true, true});
    card.hwnd = popup.hwnd;
    // A layered child on a private parent exercises docking without touching the live Explorer tray.
    static TaskbarBounds bar;
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    require(GetMonitorInfoW(MonitorFromWindow(popup.hwnd, MONITOR_DEFAULTTONEAREST), &monitor) != FALSE,
            "query monitor work area for Settings anchor test");
    require(trayParent.hwnd &&
                SetWindowPos(trayParent.hwnd, nullptr, monitor.rcWork.left,
                             GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN),
                             monitor.rcWork.right - monitor.rcWork.left, MulDiv(48, dpi, 96),
                             SWP_NOZORDER | SWP_NOACTIVATE) &&
                GetWindowRect(trayParent.hwnd, &bar.bar),
            "create the isolated taskbar");
    bar.trayWindow = trayParent.hwnd;
    bar.monitor = monitor.rcMonitor;
    bar.dpi = dpi;
    card.taskbarBounds = [] { return bar; };
    card.model.config.rows.push_back({{ProviderKind::Codex, {}}, {}});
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
    const auto slider =
        std::find_if(card.layout.regions.begin(), card.layout.regions.end(),
                     [](const Region& candidate) { return candidate.hit.action == Action::SetOpacity; });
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
            if (!IsWindow(hwnd)) return;
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, proc);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
    } restore{popup.hwnd,
              SetWindowLongPtrW(popup.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(GadgetWindow::proc))};

    require(restore.proc != 0, "install the gadget window procedure");
    SetWindowLongPtrW(popup.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&card));
    const auto topmost = [&] { return (GetWindowLongPtrW(popup.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
    const auto order = [&](HWND band) {
        require(SetWindowPos(popup.hwnd, band, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE,
                "change the fixture z-order externally");
    };
    // Thread activation spans the recovery sequence. Other apps can change the desktop foreground at any time.
    const auto activeBeforeRecovery = GetActiveWindow();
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
            require(GetForegroundWindow() == foreground,
                    "external demotion recovery does not take foreground focus");
            SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::clockTimer, 0);
            require(topmost() == enabled, "clock preserves the configured z-order band");
        }
        if (enabled) {
            ShowWindow(peer.hwnd, SW_SHOWNOACTIVATE);
            require(SetWindowPos(peer.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) &&
                        peerAbove() && topmost(),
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
                            GetWindowRect(popup.hwnd, &frame) &&
                            IntersectRect(&intersection, &nearest.rcWork, &frame) &&
                            EqualRect(&intersection, &frame) && topmost() == enabled,
                        "display and resume recovery clamp the widget and preserve its z-order band");
            }
        }
        ShowWindow(popup.hwnd, SW_HIDE);
        order(HWND_NOTOPMOST);
        SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::clockTimer, 0);
        require(!topmost() && !IsWindowVisible(popup.hwnd), "topmost recovery leaves hidden windows alone");
        const auto foregroundBeforeShow = GetForegroundWindow();
        card.visibility(true);
        require(IsWindowVisible(popup.hwnd) && topmost() == enabled, "show restores the configured z-order band");
        const auto activeAfterShow = GetActiveWindow();
        const auto foregroundAfterShow = GetForegroundWindow();
        require(activeAfterShow == activeBeforeRecovery,
                "GetActiveWindow changed on the test thread during z-order recovery or show");
        require(foregroundAfterShow == foregroundBeforeShow,
                foregroundAfterShow == popup.hwnd
                    ? "GetForegroundWindow switched to the fixture on show"
                    : "GetForegroundWindow changed on show with stable thread activation");
        ShowWindow(popup.hwnd, SW_HIDE);
    }

    // An invalid Claude profile keeps the real worker on the local error path and away from credentials.
    auto& row = card.model.config.rows.front();
    row.account = {ProviderKind::Claude, joinPath(fixture.home, L"invalid-claude-profile")};
    card.model.config.style = DisplayStyle::Compact;
    card.model.view.spin = 348;
    card.arrange(true);
    const auto at = [&](float x) { return MAKELPARAM(card.pixels(x), card.pixels(21)); };
    const auto inlineRefresh = at(card.layout.width - 36), inlineTaskbar = at(card.layout.width - 14);
    require(card.hit(inlineRefresh) == Hit{Action::Refresh, -1, L"Refresh"} &&
                card.hit(inlineTaskbar) == Hit{Action::ModeTaskbar, -1, L"Taskbar"},
            "Compact has native Refresh and Taskbar targets");

    const auto hoverWithoutPopup = [&](HWND window, LPARAM point) {
        const auto ownedWindows = [] {
            std::vector<std::pair<HWND, BOOL>> windows;
            EnumThreadWindows(
                GetCurrentThreadId(),
                [](HWND candidate, LPARAM data) -> BOOL {
                    if (GetWindow(candidate, GW_OWNER))
                        reinterpret_cast<decltype(windows)*>(data)->emplace_back(candidate,
                                                                                 IsWindowVisible(candidate));
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&windows));
            return windows;
        };
        const auto beforeHover = ownedWindows();
        SendMessageW(window, WM_MOUSEMOVE, 0, point);
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_QUERY, window, 0};
        require(TrackMouseEvent(&tracking) && !(tracking.dwFlags & TME_HOVER),
                "strip tracks leave without a hover timer");
        SendMessageW(window, WM_MOUSEHOVER, 0, point); // Simulate a queued notification.
        require(ownedWindows() == beforeHover && !card.flyoutOpen(),
                "strip hover neither creates nor shows a popup");
    };
    hoverWithoutPopup(popup.hwnd, at(25));
    require(card.model.view.hoveredRow() == 0, "Compact hover highlights the account");
    for (auto target : {inlineRefresh, inlineTaskbar, inlineRefresh}) {
        hoverWithoutPopup(popup.hwnd, target);
        require(card.model.view.hoveredRow() == -1 && card.model.view.hover.action == card.hit(target).action,
                "Compact control hover clears the account highlight");
    }
    card.model.options.isolated = false;
    SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, inlineRefresh);
    SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, inlineRefresh);
    require(card.model.view.hover.action == Action::Refresh && card.model.view.press.action == Action::Surface,
            "refresh repaints the released control as hovered, not pressed");
    card.model.options.isolated = true;
    SendMessageW(popup.hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, inlineRefresh);
    require(card.jobs.fetching(row.account) && card.model.config.isCompact(),
            "Compact Refresh starts a quota fetch and does not expand on double-click");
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
    const auto awaitWorker = [&](UINT message, DWORD mask) {
        const auto deadline = steadyMillis() + 2000;
        while (!card.jobs.empty() && steadyMillis() < deadline) {
            MSG finished{};
            if (PeekMessageW(&finished, popup.hwnd, message, message, PM_REMOVE))
                DispatchMessageW(&finished);
            else
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, mask);
        }
    };
    awaitWorker(WorkerQueue::finishedMessage, QS_POSTMESSAGE);
    require(card.jobs.empty() && row.quota.error == "Invalid profile",
            "the native refresh worker finished locally");
    checkSpin(0);
    row.quota.error.clear();
    card.jobs.start(popup.hwnd, FetchResult{row.account, fixture.home, false, false, {}},
                    [](HWND, UINT, WPARAM, LPARAM) -> BOOL { return FALSE; });
    awaitWorker(WM_TIMER, QS_TIMER);
    require(card.jobs.empty() && row.quota.error == "Invalid profile" &&
                !card.jobs.mergeRefresh(row.account, true),
            "the drain timer delivers a failed post to the model and releases the account");
    SendMessageW(popup.hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, at(25));
    require(card.model.config.style == DisplayStyle::Normal, "Compact body double-click returns to Normal");

    card.activate({Action::Settings, -1, {}});
    const auto clickCard = [&](Action action) {
        const auto region = std::ranges::find_if(
            card.layout.regions, [=](const Region& candidate) { return candidate.hit.action == action; });
        require(region != card.layout.regions.end(), "expected card action is visible");
        const auto rect = region->rect;
        const auto pos = MAKELPARAM(card.pixels(rect.x + rect.w / 2), card.pixels(rect.y + rect.h / 2));
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, pos);
    };
    const auto key = [&](WPARAM k, bool shift = false, bool alt = false) {
        card.keyboard(popup.hwnd, k, shift, alt);
        return card.model.view.focus.action;
    };
    const auto noDrag = [&](HWND target, LPARAM pressPoint) {
        SendMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, pressPoint);
        SendMessageW(target, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(0, 0));
        require(!card.moved && !card.model.view.reorder.dragging(), "control press cannot drag or reorder");
        SendMessageW(target, WM_CANCELMODE, 0, 0);
    };
    for (auto action : {Action::Done, Action::Account, Action::Remove, Action::ThemeDark, Action::AlwaysOnTop,
                        Action::ToggleStartup, Action::Quit}) {
        const auto it = std::ranges::find_if(
            card.layout.regions, [=](const Region& candidate) { return candidate.hit.action == action; });
        require(it != card.layout.regions.end(), "Settings drag fixture has its control");
        const auto rect = it->rect;
        noDrag(popup.hwnd, MAKELPARAM(card.pixels(rect.x + rect.w / 2), card.pixels(rect.y + rect.h / 2)));
    }
    require(key(VK_TAB) == Action::Done && key(VK_DOWN) == Action::Account && key(VK_TAB) == Action::Remove &&
                key(VK_TAB, true) == Action::Account && key(VK_END) == Action::Quit &&
                key(VK_HOME) == Action::Done,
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
                key(VK_LEFT) == Action::ThemeAuto && card.model.config.theme == "auto",
            "theme arrows persist choices");
    card.model.config.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
    card.arrange();
    key(VK_HOME);
    key(VK_TAB);
    key(VK_DOWN, false, true);
    require(card.model.view.focus.index == 1 && card.model.config.rows[1].account.provider == ProviderKind::Claude,
            "Alt+Down moves the focused account with its focus");
    key(VK_UP, false, true);
    key(VK_DELETE);
    require(card.model.view.undoCount == 1 && card.model.config.rows.size() == 1,
            "Delete removes the selected row");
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

    {
        const TaskbarBounds bar4k{{0, 2064, 3840, 2160}, {0, 0, 3840, 2160}, 192};
        const POINT screenPos = resolveTaskbarPosition(bar4k, 680, 80, false);
        const POINT relPos = resolveTaskbarPosition(bar4k, 680, 80, true);
        require(screenPos.x == 8 && screenPos.y == 2064 + (96 - 80) / 2 && relPos.x == 8 &&
                    relPos.y == (96 - 80) / 2,
                "taskbar position docks tightly at the left and centers vertically at high DPI");
        const POINT customRel = resolveTaskbarPosition(bar4k, 680, 80, true, 120.0);
        const POINT clampedLow = resolveTaskbarPosition(bar4k, 680, 80, true, -50.0);
        const POINT clampedHigh = resolveTaskbarPosition(bar4k, 680, 80, true, 5000.0);
        require(customRel.x == 240 && customRel.y == (96 - 80) / 2 && clampedLow.x == 8 &&
                    clampedHigh.x == 3840 - 680 - 8 &&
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
        // SetLayeredWindowAttributes blocks UpdateLayeredWindow only on this child, forcing popup fallback.
        static HWND rejectedChild{};
        const auto originalClass = card.taskbarClassName;
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"QuotaGadget.Test.ChildPaintFailure";
        wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
            if (msg == WM_STYLECHANGED && wParam == static_cast<WPARAM>(GWL_STYLE) &&
                (GetWindowLongPtrW(w, GWL_STYLE) & WS_CHILD) && SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA))
                rejectedChild = w;
            return GadgetWindow::proc(w, msg, wParam, lParam);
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
        require(bottomSettings.left == 582 && bottomSettings.bottom == 1030 && rightEdgeSettings.right == 1920 &&
                    rightEdgeSettings.bottom == 1030 && topSettings.left == 582 && topSettings.top == 50,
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

        // A wider Settings panel must not displace the preferred floating corner after undocking.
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
            require(card.model.config.hidden && !card.taskbarTimerActive,
                    "hiding stops the Taskbar timer immediately");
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
        auto& firstQuota = card.model.config.rows.front().quota;
        firstQuota.fetchedEpoch = nowEpochSeconds();
        firstQuota.error = "Antigravity request timed out";
        card.arrange();
        const auto hasReason = [&] {
            const auto& items = card.statusWindow.layout.items;
            return card.statusWindow.visible() &&
                   std::ranges::find(items, L"Antigravity request timed out", &Item::text) != items.end();
        };
        SendMessageW(popup.hwnd, WM_MOUSEMOVE, 0, at(30));
        SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, at(30));
        require(card.statusWindow.visible() && card.statusWindow.layout.items.size() == 1 &&
                    card.statusWindow.layout.items.front().text == L"Show sync details",
                "hover shows only a concise, nonactivating hint");
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(30));
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, at(30));
        SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, at(30));
        require(hasReason(), "click opens details and a queued hover cannot replace them");
        SendMessageW(popup.hwnd, WM_MOUSELEAVE, 0, 0);
        require(key(VK_HOME) == Action::Freshness && !card.statusWindow.visible(),
                "focusing freshness leaves the card unobstructed");
        key(VK_RETURN);
        require(hasReason(), "activating freshness shows sync diagnostics");
        require(key(VK_TAB) == Action::Refresh && !card.statusWindow.visible() &&
                    key(VK_TAB) == Action::ModeCompact && key(VK_TAB) == Action::Settings &&
                    key(VK_END) == Action::Detail,
                "Normal keyboard route includes freshness, three controls and the card");
        for (int x : {30, 146, 171, 196})
            noDrag(popup.hwnd, at(static_cast<float>(x)));
        clickMode(Action::ModeCompact);
        require(card.model.config.style == DisplayStyle::Compact,
                "Normal toolbar click switches to the Compact pill");
        require(key(VK_HOME) == Action::Detail && !card.statusWindow.visible() &&
                    key(VK_RIGHT) == Action::Refresh && key(VK_END) == Action::ModeTaskbar,
                "Compact keyboard route");
        key(VK_HOME);
        key(VK_SPACE);
        require(hasReason(), "Compact keyboard activation shows a failed slot's reason");
        key(VK_ESCAPE);
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(25));
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, at(25));
        require(hasReason() && card.model.config.isCompact(), "Compact click opens the failure in place");
        firstQuota.error.clear();
        card.clearFeedback(true);
        hoverWithoutPopup(popup.hwnd, at(25));
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(25));
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, at(25));
        require(card.model.config.isCompact() && !card.flyoutOpen() && !card.statusWindow.visible(),
                "single-clicking the floating strip leaves it compact");
        RECT original{}, dragged{};
        require(GetWindowRect(popup.hwnd, &original) != FALSE, "read the Compact strip frame");
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(25));
        SendMessageW(popup.hwnd, WM_MOUSEMOVE, MK_LBUTTON, at(10));
        require(card.moved && GetWindowRect(popup.hwnd, &dragged) &&
                    dragged.left == original.left + card.pixels(10) - card.pixels(25),
                "dragging a Compact account moves the floating strip");
        SendMessageW(popup.hwnd, WM_MOUSEMOVE, MK_LBUTTON,
                     MAKELPARAM(2 * card.pixels(25) - card.pixels(10), card.pixels(21)));
        SendMessageW(popup.hwnd, WM_CANCELMODE, 0, 0);
        noDrag(popup.hwnd, at(card.layout.width - 36));
        noDrag(popup.hwnd, at(card.layout.width - 14));
        const auto dockPoint = at(card.layout.width - 14);
        SendMessageW(popup.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, dockPoint);
        SendMessageW(popup.hwnd, WM_LBUTTONUP, 0, dockPoint);
        require(
            card.model.config.isDocked() && card.model.config.style == DisplayStyle::Taskbar &&
                card.taskbarHwnd != nullptr && IsWindow(card.taskbarHwnd) && !IsWindowVisible(popup.hwnd) &&
                card.taskbarLayout.height == 30 && card.taskbarLayout.hit(25, 15).movable(),
            "switching to Taskbar hides the floating card and creates the horizontally draggable taskbar strip");
        require(card.attachedToTaskbar && GetParent(card.taskbarHwnd) == trayParent.hwnd &&
                    SendMessageW(card.taskbarHwnd, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE,
                "pressing the closed child strip keeps activation off its parent");

        const auto stripWidth = [&] {
            RECT rect{};
            require(GetClientRect(card.taskbarHwnd, &rect) != FALSE, "read taskbar strip width");
            return rect.right;
        };
        const auto stripAt = [&](float x) {
            return MAKELPARAM(card.pixels(x, card.taskbarHwnd), card.pixels(21, card.taskbarHwnd));
        };
        const LONG restWidth = stripWidth();
        hoverWithoutPopup(card.taskbarHwnd, stripAt(25));
        require(card.stripView.hoveredRow() == 0 && stripWidth() > restWidth,
                "Taskbar hover highlights and reveals controls");
        hoverWithoutPopup(card.taskbarHwnd, stripAt(card.taskbarLayout.width - 36));
        hoverWithoutPopup(card.taskbarHwnd, stripAt(card.taskbarLayout.width - 14));
        SendMessageW(card.taskbarHwnd, WM_MOUSELEAVE, 0, 0);
        SendMessageW(card.taskbarHwnd, WM_KEYDOWN, VK_TAB, 0);
        require(card.stripView.focus.action == Action::Detail && !card.statusWindow.visible() &&
                    stripWidth() > restWidth,
                "Tab expands the resting strip and focuses the first account");
        SendMessageW(card.taskbarHwnd, WM_KEYDOWN, VK_END, 0);
        require(card.stripView.focus.action == Action::ModeNormal, "End reaches strip Float");
        SendMessageW(card.taskbarHwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        const auto padding = stripAt(card.taskbarLayout.width - 1);
        require(card.hit(padding, card.taskbarHwnd).action == Action::Surface, "trailing inset is clear at rest");
        SendMessageW(card.taskbarHwnd, WM_MOUSEMOVE, 0, padding);
        require(stripWidth() > restWidth && card.hit(padding, card.taskbarHwnd).action == Action::Surface &&
                    card.hit(stripAt(card.taskbarLayout.width - 36), card.taskbarHwnd) ==
                        Hit{Action::Refresh, -1, L"Refresh"} &&
                    card.hit(stripAt(card.taskbarLayout.width - 14), card.taskbarHwnd) ==
                        Hit{Action::ModeNormal, -1, L"Float"},
                "entering taskbar padding widens the native window and exposes Refresh and Float");
        SendMessageW(card.taskbarHwnd, WM_MOUSELEAVE, 0, 0);
        require(stripWidth() == restWidth && card.taskbarLayout.glassOpacity == 0,
                "leaving taskbar padding immediately restores the transparent rest width");
        SendMessageW(card.taskbarHwnd, WM_MOUSEMOVE, 0, padding);
        noDrag(card.taskbarHwnd, stripAt(card.taskbarLayout.width - 36));
        noDrag(card.taskbarHwnd, stripAt(card.taskbarLayout.width - 14));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(card.taskbarLayout.width - 14));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONUP, 0, stripAt(-10));
        require(card.model.config.isDocked() && card.taskbarHwnd && stripWidth() == restWidth &&
                    card.taskbarLayout.glassOpacity == 0,
                "releasing Float outside the strip returns to rest without undocking");

        // Only horizontal drag persists. The tray fixes the vertical center.
        RECT tbBefore{}, tbMoved{}, tbAfter{};
        require(GetWindowRect(card.taskbarHwnd, &tbBefore) != FALSE, "read initial taskbar pill frame");
        const int dragPx = card.pixels(80);
        const LPARAM downPt = MAKELPARAM(card.pixels(20), card.pixels(20));
        const LPARAM dragPt = MAKELPARAM(card.pixels(20) + dragPx, card.pixels(20) + card.pixels(30));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONDOWN, MK_LBUTTON, downPt);
        SendMessageW(card.taskbarHwnd, WM_MOUSEMOVE, MK_LBUTTON, dragPt);
        require(GetWindowRect(card.taskbarHwnd, &tbMoved) != FALSE && tbMoved.left > tbBefore.left &&
                    tbMoved.top == tbBefore.top,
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
        ShowWindow(trayParent.hwnd, SW_SHOWNOACTIVATE);
        const auto toggle = [&](LPARAM where) {
            const bool open = card.flyoutOpen();
            const bool bodyClick = card.hit(where, strip).movable();
            const HWND focus = GetFocus();
            const auto response = SendMessageW(strip, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(peer.hwnd),
                                               MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN));
            SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, where);
            require(response == MA_NOACTIVATE && GetFocus() == focus && open == card.flyoutOpen(),
                    "strip down retains the prior focus and visibility");
            SendMessageW(strip, WM_LBUTTONUP, 0, where);
            if (bodyClick) require(open != card.flyoutOpen(), "strip toggles exactly once on release");
        };
        const auto tick = [&] { SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::taskbarTimer, 0); };
        // Exercise the real hook filter and queued delivery without sending input to another application.
        const auto press = [&](WPARAM button, HWND target = nullptr) {
            MSLLHOOKSTRUCT event{};
            event.pt = {-30000, -30000};
            if (target) {
                RECT bounds{};
                require(GetWindowRect(target, &bounds), "read the hook exclusion rectangle");
                event.pt = {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
            }
            GadgetWindow::mouseHook(HC_ACTION, button, reinterpret_cast<LPARAM>(&event));
            MSG msg{};
            if (!PeekMessageW(&msg, popup.hwnd, GadgetWindow::outsidePress, GadgetWindow::outsidePress, PM_REMOVE))
                return false;
            DispatchMessageW(&msg);
            return true;
        };
        const auto deactivate = [&](HWND next) {
            SendMessageW(popup.hwnd, WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(next));
        };
        static HWND foregroundOwner;
        static int requests;
        card.foregroundWindow = [] { return foregroundOwner; };
        card.requestForeground = [](HWND) -> BOOL {
            ++requests;
            return FALSE;
        };
        static int installs;
        installs = 0;
        card.installMouseHook = [](int id, HOOKPROC proc, HINSTANCE module, DWORD thread) -> HHOOK {
            if (++installs == 1) return nullptr;
            return SetWindowsHookExW(id, proc, module, thread);
        };
        requests = 0;
        foregroundOwner = peer.hwnd;
        toggle(downPt);
        require(installs == 1 && !card.outsideHook && !GadgetWindow::watchedWidget && card.flyoutOpen(),
                "a failed outside hook leaves an unactivated flyout open");
        card.arrange();
        require(installs == 2 && requests == 1 && card.outsideHook && press(WM_LBUTTONDOWN) && !card.flyoutOpen(),
                "the next arrange retries the hook without repeating foreground acquisition");
        card.installMouseHook = [](int, HOOKPROC, HINSTANCE, DWORD) -> HHOOK { return nullptr; };
        toggle(downPt);
        card.arrange();
        toggle(downPt);
        require(!card.flyoutOpen() && !card.outsideHook && !GadgetWindow::watchedWidget,
                "second click closes even when hook installation keeps failing");
        card.installMouseHook = SetWindowsHookExW;
        for (HWND prior : {peer.hwnd, trayParent.hwnd, HWND{}}) {
            requests = 0;
            foregroundOwner = prior;
            toggle(downPt);
            deactivate(prior);
            for (int i = 0; i < 4; ++i)
                tick();
            require(card.flyoutOpen() && IsWindowVisible(popup.hwnd) && requests == 1,
                    "a denied handoff survives multiple tray ticks without refocusing");
            require(!card.flyoutActivated && card.outsideHook && GadgetWindow::watchedWidget == &card &&
                        !press(WM_MOUSEMOVE) && !press(WM_LBUTTONUP) && !press(WM_RBUTTONDOWN, strip) &&
                        !press(WM_LBUTTONDOWN, popup.hwnd),
                    "only a press outside the card and strip requests dismissal");
            deactivate(trayParent.hwnd);
            SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, downPt);
            deactivate(peer.hwnd);
            tick();
            require(card.captured && card.flyoutOpen() && !press(WM_LBUTTONDOWN),
                    "deactivation or outside input cannot cancel the second press");
            SendMessageW(strip, WM_LBUTTONUP, 0, downPt);
            require(!card.flyoutOpen() && requests == 1 && !card.outsideHook && !GadgetWindow::watchedWidget,
                    "second release closes and unhooks without reopening");
        }
        for (WPARAM button : {WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN, WM_XBUTTONDOWN}) {
            const auto previous = card.outsideSession;
            toggle(downPt);
            SendMessageW(popup.hwnd, GadgetWindow::outsidePress, previous, 0);
            card.model.view.signingIn = true;
            require(card.flyoutOpen() && !press(button), "ignore stale posts and presses during sign-in");
            card.model.view.signingIn = false;
            require(press(button) && !card.flyoutOpen() && !IsWindowVisible(popup.hwnd) && !card.outsideHook &&
                        !GadgetWindow::watchedWidget,
                    "an outside press dismisses and unhooks even without foreground acquisition");
        }
        card.requestForeground = [](HWND window) -> BOOL {
            foregroundOwner = window;
            SendMessageW(window, WM_ACTIVATE, WA_ACTIVE, 0);
            foregroundOwner = nullptr;
            return FALSE;
        };
        toggle(downPt);
        require(card.flyoutActivated, "a transient null after WA_ACTIVE preserves observed ownership");
        deactivate(peer.hwnd);
        require(!card.flyoutOpen(), "an observed acquisition arms confirmed external deactivation");
        foregroundOwner = popup.hwnd;
        card.requestForeground = SetForegroundWindow;
        // Exercise exact DIP boundaries even on displays with fractional scaling.
        bar.dpi = 96;
        const auto across = [&](LPARAM from, LPARAM to) {
            SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, from);
            tick();
            SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::clockTimer, 0);
            SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, to);
            SendMessageW(strip, WM_LBUTTONUP, 0, to);
        };
        auto originalQuota = card.model.config.rows.front().quota;
        auto& first = card.model.config.rows.front().quota;
        first.windows = {{"Gemini 5h", 34, 0}};
        first.fetchedEpoch = nowEpochSeconds();
        card.model.config.rows.push_back({{ProviderKind::Codex, {}}, {}});
        card.arrange();
        require(card.hit(stripAt(51), strip).index == 0 && card.hit(stripAt(52), strip).index == 1,
                "adjacent account hits straddle the 52 DIP boundary");
        for (float delta : {4.f, -4.f, 5.f, -5.f}) {
            SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(51));
            SendMessageW(strip, WM_LBUTTONUP, 0, stripAt(51 + delta));
            require(card.flyoutOpen() == (std::abs(delta) == 4) && !card.captured,
                    "release checks the four DIP limit even without a mouse move");
            if (card.flyoutOpen()) toggle(stripAt(51));
        }
        card.requestCapture = [](HWND) -> HWND { return nullptr; };
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(51));
        require(!card.captured && GetCapture() != strip, "failed capture never starts a strip gesture");
        card.requestCapture = SetCapture;
        SendMessageW(strip, WM_LBUTTONUP, 0, stripAt(51));
        require(!card.flyoutOpen(), "a late release after failed capture cannot toggle");
        // Simulate a missed capture change. Neither move nor release may use or free another HWND's capture.
        for (UINT message : {WM_MOUSEMOVE, WM_LBUTTONUP}) {
            SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(51));
            const auto previous =
                SetWindowLongPtrW(strip, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DefWindowProcW));
            require(previous != 0, "suppress capture notification on the private strip");
            SetCapture(peer.hwnd);
            SetWindowLongPtrW(strip, GWLP_WNDPROC, previous);
            require(card.captured == strip && GetCapture() == peer.hwnd, "transfer capture without notification");
            SendMessageW(strip, message, message == WM_MOUSEMOVE ? MK_LBUTTON : 0, stripAt(51));
            require(!card.captured && !card.moved && !card.flyoutOpen() && GetCapture() == peer.hwnd,
                    "lost capture cancels the old strip action without releasing the new owner");
            ReleaseCapture();
        }
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(51));
        SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, stripAt(60));
        SendMessageW(strip, WM_MOUSEMOVE, 0, stripAt(66));
        require(!card.captured && !card.moved && GetCapture() != strip && !card.flyoutOpen(),
                "a move without the held button cancels a lost outside release");
        SendMessageW(strip, WM_MOUSEMOVE, 0, stripAt(51));
        across(stripAt(51), stripAt(52));
        require(card.flyoutOpen(), "a one DIP move between account slots still opens the flyout");
        require(card.stripView.hoveredRow() == 1 && card.stripView.press.action == Action::Surface,
                "release keeps the hover pill on the account under the pointer");
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(51));
        card.model.config.rows.front().quota.windows.front().usedPercent = 99;
        card.arrange();
        require(card.hit(stripAt(51), strip).index == 1, "a live quota update shrinks the first slot");
        SendMessageW(strip, WM_LBUTTONUP, 0, stripAt(51));
        require(!card.flyoutOpen(), "a stationary release after relayout still toggles");
        const float end = card.taskbarLayout.viewport.w;
        require(card.hit(stripAt(end - 1), strip).action == Action::Detail &&
                    card.hit(stripAt(end), strip).action == Action::Surface,
                "last account borders the strip padding");
        across(stripAt(end - 1), stripAt(end));
        require(card.flyoutOpen(), "a one DIP move into the padding opens the flyout");
        across(stripAt(end), stripAt(end - 1));
        require(!card.flyoutOpen(), "a one DIP move from padding to the last slot closes the flyout");
        const auto refreshPoint = stripAt(card.taskbarLayout.width - 36);
        across(refreshPoint, stripAt(end));
        require(!card.flyoutOpen(), "Refresh does not become a strip click on a mismatched release");
        across(stripAt(1), stripAt(-1));
        require(!card.flyoutOpen(), "a release outside the strip cancels a body click");
        across(stripAt(20), MAKELPARAM(20, 13));
        require(card.flyoutOpen(), "vertical jitter within the strip still toggles");
        SendMessageW(popup.hwnd, WM_KILLFOCUS, 0, 0);
        SendMessageW(popup.hwnd, WM_ACTIVATEAPP, FALSE, 0);
        tick();
        require(card.flyoutOpen(), "focus loss alone is not an outside activation");
        toggle(stripAt(20));
        SendMessageW(strip, WM_MOUSELEAVE, 0, 0);
        card.model.config.rows.pop_back();
        card.model.config.rows.front().quota = std::move(originalQuota);
        card.arrange();
        across(stripAt(20), stripAt(24));
        require(card.flyoutOpen(), "four DIPs still click");
        SendMessageW(strip, WM_LBUTTONDBLCLK, MK_LBUTTON, stripAt(20));
        SendMessageW(strip, WM_LBUTTONUP, 0, stripAt(20));
        require(!card.flyoutOpen(), "a second double-click press toggles once");
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(20));
        SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, stripAt(25));
        require(card.moved, "more than four horizontal DIPs latches drag");
        SendMessageW(strip, WM_CANCELMODE, 0, 0);
        SendMessageW(strip, WM_LBUTTONUP, 0, stripAt(20));
        require(!card.flyoutOpen(), "a late release after cancellation does not toggle");
        // USER32 can cancel the capture owner synchronously when hiding the active foreground flyout.
        // Exercise that sequence even if this test process could not claim the foreground.
        toggle(stripAt(20));
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(20));
        static bool cancelOnHide;
        cancelOnHide = false;
        const auto emulateCancel = +[](HWND window, UINT msg, WPARAM w, LPARAM l) -> LRESULT {
            if (msg == WM_SHOWWINDOW && !w && GetCapture()) {
                cancelOnHide = true;
                SendMessageW(GetCapture(), WM_CANCELMODE, 0, 0);
            }
            return GadgetWindow::proc(window, msg, w, l);
        };
        const auto previousProc =
            SetWindowLongPtrW(popup.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(emulateCancel));
        require(previousProc != 0, "install the foreground hide sequence");
        SendMessageW(strip, WM_MOUSEMOVE, MK_LBUTTON, stripAt(25));
        SetWindowLongPtrW(popup.hwnd, GWLP_WNDPROC, previousProc);
        require(cancelOnHide && card.captured && card.moved && GetCapture() == strip && !card.flyoutOpen() &&
                    !card.outsideHook,
                "hiding the flyout keeps the strip drag latched");
        SendMessageW(strip, WM_CANCELMODE, 0, 0);
        require(!card.captured && !card.moved && GetCapture() != strip,
                "a later explicit cancel still stops the drag");
        bar.dpi = dpi;
        card.arrange();
        for (WPARAM keyCode : {VK_RETURN, VK_SPACE}) {
            SendMessageW(strip, WM_KEYDOWN, VK_TAB, 0);
            SendMessageW(strip, WM_KEYDOWN, keyCode, 0);
            require(card.flyoutOpen(), "keyboard activation survives a nonactivating pointer policy");
            SendMessageW(popup.hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
            SendMessageW(strip, WM_KEYDOWN, VK_ESCAPE, 0);
        }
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
            require(stripWidth() == card.pixels(restingDip, strip) && GetWindowRect(popup.hwnd, &left) != FALSE &&
                        EqualRect(&resting, &left) && card.flyoutOpen(),
                    "the open flyout keeps the exact same frame when the strip returns to its resting width");
        };
        toggle(downPt);
        require(card.model.view.barFlyout && card.layout.width == normalCardWidth && IsWindowVisible(popup.hwnd) &&
                    card.taskbarHwnd == strip,
                "strip body opens a Normal flyout without replacing the strip");
        SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, MAKELPARAM(card.pixels(25), card.pixels(60)));
        require(!card.statusWindow.visible(), "anchored Normal flyout does not duplicate the hovered card");
        verifyPinnedFlyout();
        require(GetActiveWindow() == popup.hwnd && GetFocus() == popup.hwnd,
                "flyout opens active with keyboard focus");
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_ESCAPE, 0);
        require(!IsWindowVisible(popup.hwnd) && card.taskbarHwnd == strip, "Escape hides only the card");
        toggle(padding);
        const auto sharedHook = card.outsideHook.value;
        const auto quickMenu = [&] {
            SendMessageW(popup.hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(popup.hwnd), -1);
            const HWND menu = card.menu.window;
            require(menu && card.menu.visible() && GetCapture() == menu && card.flyoutOpen() &&
                        card.outsideHook.value,
                    "the owned quick menu takes capture without dismissing the flyout");
            return menu;
        };
        SendMessageW(quickMenu(), WM_KEYDOWN, VK_ESCAPE, 0);
        require(!card.menu.visible() && GetFocus() == popup.hwnd && card.flyoutOpen() && sharedHook &&
                    card.outsideHook.value == sharedHook,
                "closing the quick menu returns focus and keeps the flyout's one listener");
        const HWND capturedMenu = quickMenu();
        require(!press(WM_LBUTTONDOWN, capturedMenu), "the outside listener excludes the open menu");
        SendMessageW(capturedMenu, WM_ACTIVATE, WA_INACTIVE, 0);
        require(card.menu.visible() && card.flyoutOpen(), "a transient null handoff preserves the menu");
        static bool systemLight, appsLight;
        card.readTheme = [](const wchar_t* name) {
            return std::wstring_view(name) == L"SystemUsesLightTheme" ? systemLight : appsLight;
        };
        SendMessageW(capturedMenu, WM_KEYDOWN, VK_HOME, 0);
        UpdateWindow(capturedMenu);
        const int selected = card.menu.active;
        require(selected >= 0, "menu starts with a keyboard selection");
        card.showStatus(L"Sync status\nDetails");
        for (bool system : {false, true}) {
            systemLight = system;
            for (bool apps : {false, true}) {
                appsLight = apps;
                for (const auto* mode : {"auto", "light", "dark"}) {
                    auto& prefs = card.model.config;
                    prefs.theme = mode;
                    const bool light = prefs.theme == "light" || (prefs.theme == "auto" && apps);
                    SendMessageW(popup.hwnd, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
                    require(card.lightTray == system && card.taskbarLayout.light == system &&
                                card.model.view.light == light && card.layout.light == light,
                            "system owns the strip and tray icon, apps own the docked card");
                    require(card.menu.visible() && card.menu.window == capturedMenu &&
                                GetCapture() == capturedMenu && card.menu.active == selected &&
                                card.menu.layout.light == light &&
                                card.menu.layout.items.front().rect == card.menu.layout.regions[selected].rect &&
                                card.menu.surface.retains(card.menu.layout),
                            "live theme refresh preserves menu selection, capture and window");
                    const auto& status = card.statusWindow.surface.lastLayout;
                    require(card.statusWindow.visible() && status && status->light == light &&
                                status->items.back().text == L"Details",
                            "live theme refresh retains the visible status message");
                    prefs.style = DisplayStyle::Normal;
                    card.theme();
                    require(card.model.view.light == light, "docking has no effect on app theme");
                    prefs.style = DisplayStyle::Taskbar;
                }
            }
        }
        card.model.config.theme = "auto";
        appsLight = false;
        SendMessageW(popup.hwnd, WM_THEMECHANGED, 0, 0);
        require(!card.menu.layout.light && !card.statusWindow.surface.lastLayout->light,
                "theme change refreshes both visible overlays in Auto");
        card.statusWindow.hide();
        card.readTheme = systemUsesLightTheme;
        card.theme();
        SendMessageW(popup.hwnd, WM_TIMER, GadgetWindow::taskbarTimer, 0);
        POINT onCard{1, 1};
        MapWindowPoints(popup.hwnd, capturedMenu, &onCard, 1);
        SendMessageW(capturedMenu, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(onCard.x, onCard.y));
        require(!card.menu.visible() && card.flyoutOpen(), "a captured click on the card closes only its menu");
        const HWND stripMenu = quickMenu();
        POINT onStrip{card.pixels(20, strip), card.pixels(15, strip)};
        MapWindowPoints(strip, stripMenu, &onStrip, 1);
        SendMessageW(stripMenu, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(onStrip.x, onStrip.y));
        require(!card.menu.visible() && card.flyoutOpen(), "a captured click on the strip closes only the menu");
        SendMessageW(quickMenu(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(-3000, -3000));
        require(!card.menu.visible() && !card.flyoutOpen(),
                "a captured click outside both dismisses menu and flyout");
        toggle(downPt);
        quickMenu();
        SetActiveWindow(peer.hwnd);
        require(!card.menu.visible() && !card.flyoutOpen(),
                "outside activation from the menu dismisses the flyout");
        toggle(padding);
        SetActiveWindow(peer.hwnd);
        require(!card.flyoutOpen() && card.taskbarHwnd == strip, "outside activation dismisses only the flyout");
        toggle(downPt);
        SendMessageW(strip, WM_LBUTTONDOWN, MK_LBUTTON, downPt);
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_ESCAPE, 0);
        SendMessageW(strip, WM_LBUTTONUP, 0, downPt);
        require(!card.flyoutOpen() && !card.captured, "Escape during a strip press cancels the pending toggle");
        toggle(downPt);
        foregroundOwner = nullptr;
        deactivate(nullptr);
        tick();
        deactivate(strip);
        deactivate(trayParent.hwnd);
        require(card.flyoutOpen(), "transient null, strip or tray activation does not dismiss");
        card.model.view.signingIn = true;
        deactivate(peer.hwnd);
        card.model.view.signingIn = false;
        require(card.flyoutOpen(), "sign-in protects the flyout from external activation");
        foregroundOwner = popup.hwnd;
        SendMessageW(popup.hwnd, WM_ACTIVATE, WA_CLICKACTIVE, 0);
        deactivate(peer.hwnd);
        require(!card.flyoutOpen() && !card.outsideHook,
                "a confirmed external deactivation after acquisition closes and unhooks the flyout");
        const auto standalone = [&] {
            SendMessageW(strip, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(strip), -1);
            require(card.menu.visible() && !card.flyoutOpen() && card.outsideHook &&
                        !press(WM_LBUTTONDOWN, card.menu.window),
                    "a standalone menu starts listening and excludes its own items");
        };
        standalone();
        const auto oldMenu = card.outsideSession;
        SendMessageW(card.menu.window, WM_KEYDOWN, VK_ESCAPE, 0);
        require(!card.menu.visible() && !card.outsideHook, "standalone menu Escape releases the hook");
        standalone();
        SendMessageW(popup.hwnd, GadgetWindow::outsidePress, oldMenu, 0);
        require(card.menu.visible() && press(WM_LBUTTONDOWN) && !card.menu.visible() && !card.outsideHook,
                "a reopened menu ignores a stale press but accepts a new outside press");
        standalone();
        ShowWindow(card.menu.window, SW_HIDE);
        require(!card.menu.visible() && !card.outsideHook, "external menu hide unhooks immediately");
        standalone();
        SetWindowPos(card.menu.window, nullptr, 0, 0, 0, 0,
                     SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        require(!card.menu.visible() && !card.outsideHook, "nonactivating hide also ends the menu session");
        standalone();
        DestroyWindow(card.menu.window);
        require(!card.menu.visible() && !card.outsideHook, "external menu destruction unhooks immediately");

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
                    card.model.view.focus.action != Action::Surface,
                "docked Settings supports keyboard navigation");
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
                "opening Settings from Taskbar anchors Settings right beside the taskbar pill instead of the "
                "floating corner");

        card.activate({Action::Done, -1, {}});
        RECT tbRestored{};
        require(card.model.config.isDocked() && card.taskbarHwnd != nullptr && !IsWindowVisible(popup.hwnd) &&
                    GetWindowRect(card.taskbarHwnd, &tbRestored) != FALSE && tbRestored.left == tbAfter.left &&
                    card.taskbarHwnd == strip,
                "closing Settings returns to Taskbar at the saved offset without recreating the strip");

        const auto restoredFloatingNormal = [&] {
            RECT normalAfter{};
            return card.model.config.style == DisplayStyle::Normal && !card.taskbarHwnd &&
                   !card.model.view.barFlyout && IsWindowVisible(popup.hwnd) &&
                   GetWindowRect(popup.hwnd, &normalAfter) != FALSE && normalAfter.left == floatingBefore.left &&
                   normalAfter.top == floatingBefore.top;
        };
        SendMessageW(strip, WM_MOUSEMOVE, 0, padding);
        require(!card.flyoutOpen(), "the flyout is closed before clicking the strip's Float button");
        toggle(stripAt(card.taskbarLayout.width - 14));
        require(restoredFloatingNormal(),
                "Float on the strip undocks directly to Normal at the original floating position");

        card.activate({Action::ModeTaskbar, -1, {}});
        SendMessageW(card.taskbarHwnd, WM_LBUTTONDOWN, MK_LBUTTON, stripAt(20));
        SendMessageW(card.taskbarHwnd, WM_LBUTTONUP, 0, stripAt(20));
        require(card.flyoutOpen(), "the strip can reopen a flyout after redocking");
        clickMode(Action::ModeNormal);
        require(restoredFloatingNormal(), "Float from the flyout toolbar restores the original floating position");

        card.activate({Action::ModeTaskbar, -1, {}});
        card.activate({Action::ToggleFlyout, -1, {}});
        card.activate({Action::ModeCompact, -1, {}});
        require(card.model.config.style == DisplayStyle::Compact && !card.taskbarHwnd &&
                    IsWindowVisible(popup.hwnd),
                "the explicit Compact command still undocks to floating Compact");

        // Taskbar to Settings to Compact must preserve the floating corner.
        card.activate({Action::ModeTaskbar, -1, {}});
        card.activate({Action::Settings, -1, {}});
        card.activate({Action::ModeCompact, -1, {}});
        RECT compactAfter{};
        require(!card.model.config.isDocked() && card.taskbarHwnd == nullptr && card.model.config.isCompact() &&
                    IsWindowVisible(popup.hwnd) && GetWindowRect(popup.hwnd, &compactAfter) != FALSE &&
                    compactAfter.top == floatingBefore.top,
                "switching from Taskbar Settings to Compact restores the floating desktop position");
        card.activate({Action::ModeNormal, -1, {}});
        require(card.model.config.style == DisplayStyle::Normal,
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
        require(!card.taskbarHwnd && !card.outsideHook && !GadgetWindow::watchedWidget &&
                    card.model.config.style == DisplayStyle::Normal && GetWindowRect(popup.hwnd, &detached) &&
                    EqualRect(&drop, &detached) && loadConfigFile(config).left == card.model.config.left,
                "dragging the flyout detaches in place and saves its position");
        ShowWindow(trayParent.hwnd, SW_HIDE);
        bar.trayWindow = nullptr;
        card.activate({Action::ModeTaskbar, -1, {}});
        card.activate({Action::ToggleFlyout, -1, {}});
        const auto fallback = card.taskbarHwnd;
        require(!card.attachedToTaskbar && IsWindowVisible(fallback), "fallback strip is visible before hiding");
        RECT visible{}, hidden{};
        require(GetWindowRect(fallback, &visible) && !press(WM_LBUTTONDOWN, fallback),
                "the visible fallback protects its screen rectangle");
        bar.visible = false;
        tick();
        require(!IsWindowVisible(fallback) && GetWindowRect(fallback, &hidden) && EqualRect(&visible, &hidden) &&
                    press(WM_LBUTTONDOWN, fallback) && !card.flyoutOpen() && !card.outsideHook,
                "the same point dismisses after the fallback strip hides");
        ShowWindow(popup.hwnd, SW_HIDE);
    }

    // Hold every fetch until Quit cancels it. No worker can post a completion, even during shutdown.
    auto hold = providerGate(ProviderKind::Claude, {});
    const AccountSpec invalid{ProviderKind::Claude, joinPath(fixture.home, L"blocked")};
    static std::atomic<unsigned> attempts;
    attempts = 0;
    for (unsigned i = 0; i < 3; ++i)
        card.jobs.start(popup.hwnd, FetchResult{invalid, fixture.home, false, false, {}},
                        [](HWND, UINT, WPARAM, LPARAM) -> BOOL {
                            ++attempts;
                            return FALSE;
                        });
    require(!attempts && !card.jobs.empty(), "Quit starts while all fetches are pending");
    card.activate({Action::Quit, -1, {}});
    require(card.closing && IsWindow(popup.hwnd) && !card.jobs.empty(),
            "Quit keeps the completion window until all workers exit");
    const auto watchdog = SetTimer(nullptr, 0, 5000, [](HWND, UINT, UINT_PTR, DWORD) { PostQuitMessage(1); });
    require(watchdog != 0, "Arm the shutdown test timeout");
    const int exitCode = windowMessageLoop();
    KillTimer(nullptr, watchdog);
    require(exitCode == 0 && !IsWindow(popup.hwnd) && card.jobs.empty() && attempts == 3,
            "Failed posts drain while closing and destruction exits the native message loop");
    popup.hwnd = nullptr;
}

bool onPrivateDesktop() {
    UniqueHandle<HDESK, CloseDesktop> input(OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS));
    wchar_t active[128]{}, local[128]{};
    DWORD bytes{};
    return GetUserObjectInformationW(input.value, UOI_NAME, active, sizeof(active), &bytes) &&
           GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, local, sizeof(local),
                                     &bytes) &&
           std::wstring_view(active).starts_with(L"QuotaGadget.Test.") && std::wstring_view(active) == local;
}

namespace {
// SendInput exercises USER32 routing. No command may direct a key or button to a particular HWND.
struct RoutedInput {
    UINT outsideMessage{};
    HWND keyTarget{}, pressTarget{}, releaseTarget{};
    int outsidePosts{}, refreshes{}, escapes{};
    DWORD pendingUp{};

    ~RoutedInput() {
        // A failed assertion mid-drag must not leave a button down when the controller switches back.
        if (pendingUp && onPrivateDesktop()) {
            INPUT event{};
            event.type = INPUT_MOUSE;
            event.mi.dwFlags = pendingUp;
            SendInput(1, &event, sizeof(event));
        }
    }

    void pump(unsigned ms = 25) {
        const auto until = steadyMillis() + ms;
        do {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_KEYDOWN) keyTarget = msg.hwnd;
                if (msg.message == WM_LBUTTONDOWN) pressTarget = msg.hwnd;
                if (msg.message == WM_LBUTTONUP) releaseTarget = msg.hwnd;
                if (msg.message == outsideMessage) ++outsidePosts;
                if (msg.message == WM_HOTKEY && HIWORD(msg.lParam) == VK_ESCAPE) ++escapes;
                if (msg.message == PopupMenuWindow::selected && msg.wParam == static_cast<WPARAM>(Action::Refresh))
                    ++refreshes;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (steadyMillis() >= until) break;
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
        } while (true);
    }

    template <class Ready> void await(Ready ready, const char* reason) {
        const auto deadline = steadyMillis() + 1500;
        while (!ready() && steadyMillis() < deadline)
            pump(5);
        require(ready(), reason);
    }

    void key(WORD code, HWND target) {
        require(onPrivateDesktop() && (!target || GetFocus() == target), "verify focus before sending a key");
        keyTarget = nullptr;
        const auto previousEscapes = escapes;
        INPUT input[2]{};
        for (auto& event : input) {
            event.type = INPUT_KEYBOARD;
            event.ki.wVk = code;
        }
        input[1].ki.dwFlags = KEYEVENTF_KEYUP;
        require(SendInput(2, input, sizeof(INPUT)) == 2, "route a key through Windows");
        await([&] { return target ? keyTarget == target : escapes != previousEscapes; },
              "Windows delivered the key to the focused window or registered shortcut");
    }

    static INPUT motionAt(POINT point) {
        INPUT motion{};
        motion.type = INPUT_MOUSE;
        motion.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_MOVE;
        const auto absolute = [](LONG p, int origin, int extent) {
            return static_cast<LONG>(((p - origin) * 65536LL + 32768) / extent);
        };
        motion.mi.dx =
            absolute(point.x, GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_CXVIRTUALSCREEN));
        motion.mi.dy =
            absolute(point.y, GetSystemMetrics(SM_YVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN));
        return motion;
    }

    void move(POINT point, HWND target) {
        POINT current{};
        auto motion = motionAt(point);
        // RDP can reassert the previous desktop's position during the handoff. Use the same bounded wait as
        // keyboard routing and require both the physical position and window before sending the next event.
        const auto deadline = steadyMillis() + 1500;
        HWND actual{};
        do {
            require(onPrivateDesktop() && SendInput(1, &motion, sizeof(motion)) == 1, "route a pointer move");
            pump();
            require(onPrivateDesktop() && GetCursorPos(&current), "read the private pointer");
            actual = WindowFromPoint(current);
            if (current.x == point.x && current.y == point.y && actual == target) return;
        } while (steadyMillis() < deadline);
        std::printf("Pointer target (%ld,%ld) HWND %p, actual (%ld,%ld) HWND %p\n", point.x, point.y,
                    static_cast<void*>(target), current.x, current.y, static_cast<void*>(actual));
        throw std::runtime_error("the pointer is over the wrong private window");
    }

    void button(DWORD flags) {
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = flags;
        require(onPrivateDesktop() && SendInput(1, &input, sizeof(input)) == 1, "route a mouse button");
        pendingUp = flags == MOUSEEVENTF_LEFTDOWN    ? MOUSEEVENTF_LEFTUP
                    : flags == MOUSEEVENTF_RIGHTDOWN ? MOUSEEVENTF_RIGHTUP
                                                     : 0;
        pump();
    }

    void click(POINT point, HWND target, bool right = false) {
        move(point, target);
        // Queue a complete click together so a remote pointer update cannot turn it into a drag.
        // Deliberate drags and outside-down assertions still use separate button events.
        INPUT events[3]{motionAt(point)};
        events[1].type = events[2].type = INPUT_MOUSE;
        events[1].mi.dwFlags = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
        events[2].mi.dwFlags = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
        require(onPrivateDesktop(), "verify the desktop before sending a click");
        const auto sent = SendInput(3, events, sizeof(INPUT));
        if (sent == 2) pendingUp = events[2].mi.dwFlags;
        require(sent == 3, "route a complete click through Windows");
        pump();
    }
};
} // namespace

void routedTaskbarInput() {
    RoutedInput input{GadgetWindow::outsidePress};
    HWND peer{}, tray{};
    for (unsigned n = 0; n < 100; ++n) {
        peer = FindWindowW(L"STATIC", L"QuotaGadget.Test.Peer");
        tray = FindWindowW(L"STATIC", L"QuotaGadget.Test.Tray");
        if (onPrivateDesktop() && IsWindowVisible(peer) && IsWindowVisible(tray)) break;
        input.pump(10);
    }
    DWORD peerPid{}, trayPid{};
    const auto peerThread = GetWindowThreadProcessId(peer, &peerPid);
    const auto trayThread = GetWindowThreadProcessId(tray, &trayPid);
    require(onPrivateDesktop() && peerThread && trayThread && peerThread != trayThread && peerPid == trayPid &&
                peerPid != GetCurrentProcessId(),
            "require a private desktop and independent cross-process peer and tray threads");
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM for routed input");

    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;

    FileFixture temp;
    static TaskbarBounds bounds;
    require(GetWindowRect(tray, &bounds.bar), "read the private taskbar bounds");
    bounds.monitor = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    bounds.dpi = GetDpiForWindow(tray);
    std::printf("Private desktop, widget PID %lu, peer PID %lu, peer TID %lu, tray TID %lu, %u DPI\n",
                GetCurrentProcessId(), peerPid, peerThread, trayThread, bounds.dpi);
    GadgetWindow card({(temp.root / L"test.json").wstring(), true, true});
    card.taskbarBounds = [] { return bounds; };
    auto& config = card.model.config;
    config.setDisplayStyle(DisplayStyle::Compact);
    config.left = 120;
    config.top = 100;
    config.taskbarOffset = bounds.monitor.right * .56 * 96 / bounds.dpi;
    config.rows.push_back({{ProviderKind::Codex, {}}, {}});
    auto& sample = config.rows.front().quota;
    sample.email = "alex@example.com";
    sample.fetchedEpoch = nowEpochSeconds();
    sample.windows = {{"5h", 14, sample.fetchedEpoch + 1800}, {"Week", 34, sample.fetchedEpoch + 86400}};
    static bool systemLight, appsLight;
    card.readTheme = [](const wchar_t* name) {
        return std::wstring_view(name) == L"SystemUsesLightTheme" ? systemLight : appsLight;
    };
    require(card.open(GetModuleHandleW(nullptr), L"QuotaGadget.Test.Input"), "open the private widget");
    input.pump();
    const auto point = [](HWND window) {
        const auto dpi = GetDpiForWindow(window);
        POINT pt{MulDiv(20, dpi, 96), MulDiv(15, dpi, 96)};
        require(ClientToScreen(window, &pt), "convert test target to screen coordinates");
        return pt;
    };
    const POINT outside{bounds.monitor.right - 90, 60};
    const auto focusPeer = [&] {
        input.click({outside.x, outside.y + 60}, peer);
        require(GetForegroundWindow() == peer, "the external peer holds foreground");
    };
    const auto restorePeer = [&] {
        // Without a shell, an activation veto can briefly leave the private desktop with no foreground.
        if (!GetForegroundWindow()) SetForegroundWindow(peer);
        input.pump();
        require(GetForegroundWindow() == peer, "the peer retained foreground through the handoff");
    };
    const auto openWithoutActivation = [&](HWND target) {
        focusPeer();
        // Veto activation on this test thread alone. The peer, capture, hook and subsequent input are real.
        const auto deny = +[](int code, WPARAM w, LPARAM l) -> LRESULT {
            if (code == HCBT_ACTIVATE) return 1;
            return CallNextHookEx(nullptr, code, w, l);
        };
        UniqueHandle<HHOOK, UnhookWindowsHookEx> veto(
            SetWindowsHookExW(WH_CBT, deny, nullptr, GetCurrentThreadId()));
        require(static_cast<bool>(veto), "install the local activation veto");
        if (target)
            input.click(point(target), target, true);
        else {
            input.move(point(peer), peer);
            card.message(GadgetWindow::trayEvent, 0, WM_RBUTTONUP);
        }
        veto.close();
        restorePeer();
    };
    HHOOK menuHook{};
    const auto deniedMenu = [&](HWND target) {
        openWithoutActivation(target);
        require(card.menu.visible() && !card.flyoutOpen() && card.menu.ownsPointWindow(GetCapture()),
                "a denied standalone menu is visible with local capture");
        menuHook = card.outsideHook.value;
        return GetCapture();
    };
    const auto closed = [&] {
        require(!card.menu.visible() && !card.outsideHook && !GadgetWindow::watchedWidget && !GetCapture(),
                "the standalone menu releases its outside hook and capture");
        SetLastError(ERROR_SUCCESS);
        require(menuHook && !UnhookWindowsHookEx(menuHook) && GetLastError() == ERROR_INVALID_HOOK_HANDLE,
                "Windows confirms the old menu hook is invalid");
        require(RegisterHotKey(card.hwnd, 1, MOD_NOREPEAT, VK_ESCAPE), "the Escape shortcut was released");
        UnregisterHotKey(card.hwnd, 1);
    };
    const auto outsidePress = [&](HWND target) {
        deniedMenu(target);
        input.move(outside, peer);
        require(card.menu.visible() && GetForegroundWindow() == peer && card.outsideHook.value == menuHook,
                "the denied menu is still listening when the pointer reaches the peer");
        const auto posts = input.outsidePosts;
        const auto presses = SendMessageW(peer, WM_APP, 0, 0);
        // SendInput queues work for two threads. Check dismissal on down, before allowing a release.
        input.button(MOUSEEVENTF_LEFTDOWN);
        input.await([&] { return input.outsidePosts != posts; }, "the outside hook posted the button down");
        require(!card.menu.visible(), "the menu closed on the outside down, before release");
        input.await([&] { return SendMessageW(peer, WM_APP, 0, 0) != presses; }, "the peer received the press");
        input.button(MOUSEEVENTF_LEFTUP);
        require(input.outsidePosts == posts + 1, "the live outside listener delivered exactly one post");
        require(GetForegroundWindow() == peer, "the peer retained foreground during the outside press");
        require(SendMessageW(peer, WM_APP, 0, 0) == presses + 1, "the peer received exactly one outside press");
        closed();
    };
    outsidePress(card.hwnd);
    outsidePress(nullptr);
    card.installMouseHook = [](int, HOOKPROC, HINSTANCE, DWORD) -> HHOOK { return nullptr; };
    openWithoutActivation(nullptr);
    require(!card.menu.visible() && !card.outsideHook && !GetCapture(),
            "a menu cannot remain stranded after both foreground and hook denial");
    card.installMouseHook = SetWindowsHookExW;
    const auto delayed = deniedMenu(nullptr);
    SetForegroundWindow(delayed);
    input.pump();
    require(GetForegroundWindow() == delayed && RegisterHotKey(card.hwnd, 1, MOD_NOREPEAT, VK_ESCAPE),
            "late menu activation releases the temporary Escape shortcut");
    UnregisterHotKey(card.hwnd, 1);
    input.key(VK_ESCAPE, delayed);
    closed();
    std::puts("PASS floating and tray menu dismissal, denied listener fallback and delayed activation");

    for (bool child : {true, false}) {
        const auto* fixture = child ? "child" : "fallback";
        bounds.trayWindow = child ? tray : nullptr;
        focusPeer();
        SetForegroundWindow(card.hwnd);
        SetFocus(card.hwnd);
        input.pump();
        require(GetForegroundWindow() == card.hwnd, "begin keyboard docking with the floating card active");
        const auto flip = [&](bool app, bool host) {
            systemLight = host;
            // Exercise System on the attached child and forced app themes opposite the OS preference on fallback.
            config.theme = child ? "auto" : app ? "light" : "dark";
            appsLight = child ? app : !app;
            require(SendMessageW(peer, WM_APP + 1, host, 0) && SendMessageW(tray, WM_APP + 1, host, 0),
                    "paint both private backdrops");
            SendMessageW(card.hwnd, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
            input.pump();
            require(card.layout.light == app && !card.surface.isLayered(),
                    "the DirectComposition card follows the app palette");
            if (config.isDocked())
                require(card.taskbarLayout.light == host && card.taskbarSurface.isLayered(),
                        "the layered strip follows the host palette");
        };
        const auto captureCard = [&](const char* panel, HWND strip = nullptr) {
            const auto expectedDpi = card.dpi;
            for (bool host : {false, true}) {
                for (bool app : {true, false}) {
                    flip(app, host);
                    require(card.dpi == expectedDpi, "theme change retained the live card DPI");
                    if (strip) readPresented(strip, card.taskbarLayout, card.taskbarDpi, host, fixture, "strip");
                    readPresented(card.hwnd, card.layout, card.dpi, host, fixture, panel);
                }
            }
        };
        captureCard("compact");
        const auto detail = point(card.hwnd);
        input.click(detail, card.hwnd);
        input.click(detail, card.hwnd);
        require(config.style == DisplayStyle::Normal, "a routed double click expands Compact");
        input.move(outside, peer);
        captureCard("normal");
        const auto changeDpi = [&](UINT next) {
            RECT suggested{};
            require(GetWindowRect(card.hwnd, &suggested), "read the card position");
            SendMessageW(card.hwnd, WM_DPICHANGED, MAKELONG(next, next), reinterpret_cast<LPARAM>(&suggested));
            input.pump();
            require(card.dpi == next, "apply the suggested DPI");
        };
        const auto originalDpi = card.dpi;
        // Use one complete cached account and one first-sync failure on the same live surface.
        const auto healthy = config.rows;
        config.rows.front().quota.error = "Request timed out";
        config.rows.push_back({{ProviderKind::Claude, {}}, {}});
        config.rows.back().quota.error = "Open Claude Desktop to refresh";
        auto& diagnostics = card.statusWindow;
        for (const auto next : {96u, 192u}) {
            changeDpi(next);
            POINT sync{card.pixels(36), card.pixels(14)};
            require(ClientToScreen(card.hwnd, &sync), "locate the sync label");
            input.move(sync, card.hwnd);
            require(SendMessageW(card.hwnd, WM_NCHITTEST, 0, MAKELPARAM(sync.x, sync.y)) == HTCLIENT &&
                        GetCursor() == LoadCursorW(nullptr, IDC_HAND),
                    "the sync label uses a pointing hand at the routed pointer");
            input.await([&] { return diagnostics.visible(); }, "system hover opens the sync hint");
            require(diagnostics.layout.items.size() == 1 &&
                        diagnostics.layout.items.front().text == L"Show sync details",
                    "hover does not reveal the full banner");
            input.button(MOUSEEVENTF_LEFTDOWN);
            require(GetCapture() == card.hwnd && card.model.view.press.action == Action::Freshness &&
                        !diagnostics.visible(),
                    "press dismisses the hover hint");
            readPresented(card.hwnd, card.layout, next, systemLight, fixture, "sync-press");
            input.button(MOUSEEVENTF_LEFTUP);
            require(!GetCapture() && diagnostics.visible() && diagnostics.layout.items.size() == 9 &&
                        diagnostics.layout.items[2].text == L"Request timed out" &&
                        diagnostics.layout.items[4].rect.h == 6 &&
                        diagnostics.layout.items[6].text == L"Open Claude Desktop to refresh",
                    "routed release shows the correct cached and uncached reasons");
            readPresented(diagnostics.window, diagnostics.layout, diagnostics.dpi, systemLight, fixture,
                          "sync-banner");
            input.move(outside, peer);
            input.key(VK_HOME, card.hwnd);
            require(card.model.view.focus.action == Action::Freshness && !diagnostics.visible(),
                    "Home focuses sync without expanding the details");
            captureCard(next == 96 ? "sync-focus-96" : "sync-focus-192");
            input.key(VK_RETURN, card.hwnd);
            require(diagnostics.visible(), "the focused header opens the same banner");
            input.key(VK_ESCAPE, card.hwnd);
        }
        config.rows = healthy;
        changeDpi(originalDpi);
        std::printf("PASS %s sync hint, hand, capture, click, focus and details at 96 and 192 DPI\n", fixture);
        for (const auto next : {originalDpi == 144 ? 96u : 144u, originalDpi}) {
            changeDpi(next);
            readPresented(card.hwnd, card.layout, card.dpi, systemLight, fixture, "normal-dpi");
        }
        input.key(VK_HOME, card.hwnd);
        input.key(VK_TAB, card.hwnd);
        input.key(VK_TAB, card.hwnd);
        require(card.model.view.focus.action == Action::ModeCompact, "focus Compact on the normal card");
        input.key(VK_RETURN, card.hwnd);
        require(config.style == DisplayStyle::Compact, "a routed key collapses Normal");
        input.key(VK_END, card.hwnd);
        require(card.model.view.focus.action == Action::ModeTaskbar, "End selects Dock in Compact");
        input.key(VK_RETURN, card.hwnd);
        const auto strip = card.taskbarHwnd;
        require(strip && GetParent(strip) == bounds.trayWindow && card.attachedToTaskbar == child &&
                    (child || (GetWindowLongPtrW(strip, GWL_EXSTYLE) & WS_EX_TOPMOST)),
                "the keyboard action created the requested strip host");
        input.key(VK_TAB, strip);
        require(card.stripView.focus.action == Action::Refresh, "Tab advances from the first account to Refresh");
        input.key(VK_HOME, strip);
        config.rows.front().quota.error = "Login expired — re-login";
        input.key(child ? VK_SPACE : VK_RETURN, strip);
        require(card.flyoutOpen(), "a routed key opened the flyout");
        require(std::ranges::find(card.layout.items, L"Login expired — re-login", &Item::text) !=
                    card.layout.items.end(),
                "opening the taskbar flyout exposes the affected account");
        captureCard("flyout-failed", strip);
        config.rows.front().quota.error.clear();
        card.arrange();
        captureCard("flyout", strip);
        // The right edge opens the real menu beside the card. Leave the opposite side clear for the banner.
        RECT flyout{};
        require(GetWindowRect(card.hwnd, &flyout), "flyout position");
        input.click({flyout.right - card.pixels(4), flyout.top + card.pixels(15)}, card.hwnd, true);
        auto& menu = card.menu;
        auto& banner = card.statusWindow;
        require(menu.visible() && GetCapture() == menu.window, "open the live menu");
        input.move(point(menu.window), menu.window);
        const auto menuPoint = point(menu.window);
        require(SendMessageW(menu.window, WM_NCHITTEST, 0, MAKELPARAM(menuPoint.x, menuPoint.y)) == HTCLIENT &&
                    GetCursor() == LoadCursorW(nullptr, IDC_ARROW),
                "menu uses the arrow at the routed pointer");
        input.key(VK_HOME, menu.window);
        card.showStatus(L"Sync failed\nSelect Refresh to retry");
        for (bool host : {false, true, false}) {
            for (bool app : {false, true}) {
                flip(app, host);
                require(menu.visible() && GetCapture() == menu.window,
                        "open menu retains capture on theme change");
                require(banner.visible(), "open banner remains visible on theme change");
                require(menu.layout.light == app && banner.layout.light == app,
                        "open overlays follow app palette");
                const bool retained = menu.layout.items.front().rect == menu.layout.regions.front().rect;
                if (!retained) {
                    POINT cursor{};
                    GetCursorPos(&cursor);
                    std::printf("Menu pointer expected (%ld,%ld), actual (%ld,%ld)\n", menuPoint.x, menuPoint.y,
                                cursor.x, cursor.y);
                }
                require(retained, "open menu retains selection on theme change");
                require(!menu.surface.isLayered() && !banner.surface.isLayered(),
                        "open overlays use DirectComposition");
                readPresented(menu.window, menu.layout, menu.dpi, host, fixture, "menu");
                readPresented(banner.window, banner.layout, banner.dpi, host, fixture, "banner");
            }
        }
        input.key(VK_ESCAPE, menu.window);
        banner.hide();
        input.key(VK_ESCAPE, card.hwnd);
        require(!card.flyoutOpen(), "a routed Escape closed the flyout");
        input.click(point(strip), strip);
        require(card.flyoutOpen(), "a routed click reopens the flyout");
        input.key(VK_HOME, card.hwnd);
        for (int step = 0; step < 3; ++step)
            input.key(VK_TAB, card.hwnd);
        require(card.model.view.focus.action == Action::Settings, "focus Settings on the flyout");
        input.key(VK_RETURN, card.hwnd);
        require(card.model.view.face == Face::Settings, "open Settings through routed input");
        captureCard("settings");
        const auto settingsDpi = card.dpi;
        if (settingsDpi == 96) changeDpi(144);
        changeDpi(96);
        captureCard("settings-96");
        if (settingsDpi != 96) changeDpi(settingsDpi);
        input.key(VK_ESCAPE, card.hwnd);
        require(!card.flyoutOpen(), "a routed Escape closed docked Settings");

        focusPeer();
        const auto start = point(strip);
        const auto stripX = [&] {
            RECT rect{};
            require(GetWindowRect(strip, &rect), "read the strip's screen position");
            return rect.left;
        };
        const auto pressX = stripX();
        input.move(start, strip);
        require(SendMessageW(strip, WM_NCHITTEST, 0, MAKELPARAM(start.x, start.y)) == HTCLIENT &&
                    GetCursor() == LoadCursorW(nullptr, IDC_ARROW),
                "strip uses the arrow at the routed pointer");
        readPresented(strip, card.taskbarLayout, card.taskbarDpi, systemLight, fixture, "strip-hover");
        input.move(start, strip); // Recheck the pointer after the blocking compositor readback.
        input.button(MOUSEEVENTF_LEFTDOWN);
        restorePeer();
        require(card.captured && GetCapture() == strip, "strip down acquires capture without foreground");
        const auto bar = bounds.placementBounds();
        const auto margin = card.pixels(taskbarLeftMargin, strip);
        const auto dockWidth = card.pixels(
            card.taskbarLayout.viewport.x + card.taskbarLayout.viewport.w + compactControlsWidth, strip);
        const auto minX = bar.left + margin, maxX = bar.right - margin - dockWidth;
        // Exercise opposite edges on the two hosts. Reverse when a saved position is near a clamp.
        const LONG preferredTravel = card.pixels(90, strip);
        const auto available = [&](int sign) { return sign > 0 ? maxX - pressX : pressX - minX; };
        int direction = child ? 1 : -1;
        if (available(direction) <= preferredTravel && available(-direction) > available(direction))
            direction = -direction;
        const auto limit = direction > 0 ? maxX : minX;
        const LONG latch = card.pixels(8, strip);
        const auto travel = std::min(preferredTravel, available(direction) - 1);
        require(travel > latch, "private tray has room for two unclamped drag moves");
        input.move({start.x + direction * latch, start.y}, strip);
        require(card.moved && GetCursor() == LoadCursorW(nullptr, IDC_SIZEALL),
                "the real strip drag latched with a move cursor");
        const auto latchedX = stripX();
        require(latchedX == pressX + direction * latch, "latch moved the strip without clamping");
        const POINT end{start.x + direction * travel, start.y - card.pixels(80, strip)};
        input.move(end, peer);
        const auto expectedX = pressX + direction * travel;
        const auto afterPeerMove = stripX();
        require(card.moved && GetCapture() == strip && afterPeerMove == expectedX &&
                    direction * (afterPeerMove - latchedX) > 0,
                "captured drag travels beyond the latch over the peer before release");
        input.move({direction > 0 ? bar.right - 1 : bar.left, end.y}, peer);
        const auto clamped = stripX();
        require(clamped == limit && GetCapture() == strip, "drag clamps at the placement margin");
        input.move(end, peer);
        require(stripX() == expectedX && GetCapture() == strip, "drag recovers from the clamp before release");
        std::printf("Drag screen x (px) start=%ld latched=%ld peer=%ld clamped=%ld returned=%ld\n", pressX,
                    latchedX, afterPeerMove, clamped, stripX());
        input.releaseTarget = nullptr;
        input.button(MOUSEEVENTF_LEFTUP);
        input.await([&] { return input.releaseTarget != nullptr; }, "Windows routed the outside release");
        require(input.releaseTarget == strip && GetForegroundWindow() == peer && !card.captured && !card.moved &&
                    !GetCapture() && !card.flyoutOpen() && stripX() == expectedX,
                "an outside release reaches the dragging strip and clears capture");
        const auto dropped = point(strip);
        input.move(dropped, strip);
        input.move({dropped.x + card.pixels(8, strip), dropped.y}, strip);
        require(!card.moved && !card.captured && point(strip).x == dropped.x, "re-entry cannot restart a drag");
        input.click(dropped, strip);
        require(card.flyoutOpen(), "the first click after dragging opens the flyout");
        input.click(dropped, strip);
        require(!card.flyoutOpen() && !card.captured && !GetCapture(), "the second click closes it");
        std::printf(
            "PASS %s keyboard dock, Tab, Home, activation, Escape, outside drag release, re-entry, two clicks\n",
            child ? "attached child" : "topmost fallback");

        outsidePress(strip);
        deniedMenu(strip);
        const auto escapes = input.escapes;
        input.key(VK_ESCAPE, nullptr);
        require(GetForegroundWindow() == peer && input.escapes == escapes + 1,
                "Windows routed Escape to the unactivated menu");
        closed();
        const auto popup = deniedMenu(strip);
        const auto selected = input.refreshes;
        input.move(point(popup), popup);
        input.pressTarget = input.releaseTarget = nullptr;
        input.button(MOUSEEVENTF_LEFTDOWN);
        input.await([&] { return input.pressTarget != nullptr; }, "Windows routed the menu press");
        require(input.pressTarget == popup && GetCapture() == popup && card.menu.visible(),
                "the denied menu received the press and still owns capture");
        restorePeer();
        input.button(MOUSEEVENTF_LEFTUP);
        input.await([&] { return input.releaseTarget != nullptr; }, "Windows routed the menu release");
        require(input.releaseTarget == popup, "Windows delivered the release to the pressed menu");
        input.await([&] { return input.refreshes != selected; }, "the menu dispatched its selected action");
        require(GetForegroundWindow() == peer && input.refreshes == selected + 1,
                "the inside release selects Refresh once while the peer holds foreground");
        closed();
        std::printf(
            "PASS %s standalone menu under foreground denial, outside press, Escape, inside selection, cleanup\n",
            child ? "attached child" : "topmost fallback");
        card.activate({Action::ModeCompact, -1, {}});
        input.pump();
    }
    card.close();
}

void resetMenuFixture(const std::wstring& home, const AccountSpec& account) {
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM for the reset popup");

    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;

    struct Owner {
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);

        ~Owner() {
            if (hwnd) DestroyWindow(hwnd);
        }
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
    } restore{popup.hwnd,
              SetWindowLongPtrW(popup.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(GadgetWindow::proc))};

    SetWindowLongPtrW(popup.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&card));
    auto& menu = card.menu;
    HWND resetPopup = createFramelessPopup(popup.hwnd, L"QuotaGadget.Test.ResetMenu",
                                           PopupMenuWindow::proc<PopupMenuWindow>, 0, {0, 0, 320, 280}, &menu);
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
        for (const auto& menuRegion : menu.layout.regions) {
            if (menuRegion.hit.action != action) continue;
            const auto point = MAKELPARAM(menuRegion.rect.x + 10, menuRegion.rect.y + menuRegion.rect.h / 2);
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
        card.model.config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        card.layout = makeLayout(card.model.config, card.model.view);
        const auto rowPoint =
            compact ? MAKELPARAM(card.pixels(94), card.pixels(20)) : MAKELPARAM(card.pixels(25), card.pixels(140));
        bool above = false;
        const auto checkClearance = [&] {
            if (!compact) return;
            RECT frame{}, pill{};
            require(GetWindowRect(resetPopup, &frame) && GetWindowRect(popup.hwnd, &pill),
                    "read the native Compact popup and pill frames");
            require(pill.bottom - pill.top == 30 &&
                        (above ? pill.top - frame.bottom : frame.top - pill.bottom) == 6 &&
                        frame.left >= monitor.rcWork.left && frame.right <= monitor.rcWork.right,
                    "Compact menu stays six DIP clear of the 30 DIP pill and inside the work area");
        };
        const auto open = [&] {
            const auto* row = card.model.selectResetRow(card.hit(rowPoint));
            require(row == &target, "native card hit selects the second Codex account");
            menu.items = buildWidgetContextMenu(card.model.config.style, row);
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
                const RECT rect = placePopupMenuRect(work, anchor, size, 6, false, &pill);
                SetWindowPos(resetPopup, nullptr, rect.left, rect.top, rect.right - rect.left,
                             rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOZORDER);
                require(rect.left == anchor.x, "Compact popup horizontal anchor follows the clicked account");
                checkClearance();
            }
            menu.showing = true;
        };
        const auto confirmMenu = [&] {
            open();
            menuClick(Action::UseReset);
            checkClearance();
            require(menu.visible() && menu.window == resetPopup &&
                        menu.items.front().label == L"Codex · second@example.test" &&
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
            require(!menu.visible() && didNotConsume() && card.model.view.status.empty() &&
                        !card.statusWindow.visible(),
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
                if (action == Action::UseReset)
                    open();
                else
                    confirmMenu();
                if (full) target.quota.windows.back().usedPercent = 0;
                if (busy) card.model.view.resetting = rows.front().account;
                card.model.options.isolated = isolated;
                POINT cursor{};
                require(
                    GetCursorPos(&cursor) &&
                        SetWindowPos(popup.hwnd, nullptr,
                                     std::min(cursor.x, monitor.rcWork.left) - card.pixels(card.layout.width) - 64,
                                     cursor.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE),
                    "put the visible status owner off-screen without moving the user's cursor");
                menuClick(action);
                require(!menu.visible() && didNotConsume() && card.model.view.resetting.has_value() == busy &&
                            card.model.view.status == expected && card.statusWindow.visible(),
                        "racing reset action closes the menu and shows its reason without spending a credit");

                POINT anchor = card.statusAnchor;
                require(ScreenToClient(popup.hwnd, &anchor), "read the reset status anchor in client coordinates");
                const auto statusPoint = [&](int dx, int dy) { return MAKELPARAM(anchor.x + dx, anchor.y + dy); };
                const int slop = card.dpi * 4 / 96;
                for (int dx : {-slop, 0, slop}) {
                    for (int dy : {-slop, 0, slop}) {
                        SendMessageW(popup.hwnd, WM_MOUSEMOVE, 0, statusPoint(dx, dy));
                        require(card.statusWindow.visible(),
                                "synthetic mouse moves within the four-DIP box keep reset feedback visible");
                    }
                }
                SendMessageW(popup.hwnd, WM_MOUSEHOVER, 0, statusPoint(0, 0));
                require(card.statusWindow.visible(), "a queued hover does not replace reset feedback");
                SendMessageW(popup.hwnd, WM_MOUSEMOVE, 0,
                             action == Action::UseReset ? statusPoint(slop + 1, 0) : statusPoint(0, -slop - 1));
                require(!card.statusWindow.visible() && card.model.view.status == expected,
                        "moving past four DIP in either axis restores normal hover");
                target.quota.windows.back().usedPercent = 12;
                card.model.view.resetting.reset();
                card.model.options.isolated = false;
                card.model.view.status.clear();
                card.clearFeedback();
            }
        }
        ShowWindow(popup.hwnd, SW_HIDE);
        confirmMenu();
        menuClick(Action::ConfirmReset);
        require(std::ranges::any_of(
                    card.layout.items,
                    [](const Item& item) { return item.mark == Mark::Refresh && item.ink == Ink::Accent; }),
                "Confirm lays out the accent spinner before the first timer tick");
        const auto deadline = steadyMillis() + 15000;
        while (!card.jobs.empty() && steadyMillis() < deadline) {
            MSG finished{};
            if (PeekMessageW(&finished, popup.hwnd, WorkerQueue::finishedMessage, WorkerQueue::finishedMessage,
                             PM_REMOVE))
                DispatchMessageW(&finished);
            else
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_POSTMESSAGE);
        }
        const auto after = readFileBytes(calls);
        require(!menu.visible() && card.jobs.empty() && !card.model.view.resetting &&
                    target.quota.savedResets == 1 && target.quota.windows.size() == 1 &&
                    target.quota.windows.front().usedPercent == 0 && after.starts_with(before) &&
                    Json::parse(std::string_view(after).substr(before.size()))["method"].stringView() ==
                        "account/rateLimitResetCredit/consume",
                "Confirm consumes once and refreshes the selected fixture account");
    }
}

} // namespace qg::test
