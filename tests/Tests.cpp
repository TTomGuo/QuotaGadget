#ifdef _WIN32
#include "Preview.h"
#include "PreviewScenes.h"
#include "Test.h"
#include "platform/AppInstall.h"
#include "platform/FileSystem.h"
#include "platform/Handles.h"
#include "ui/Overlays.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <objbase.h>
#include <psapi.h>
#include <thread>
#endif
#include <cstdio>
#include <exception>
#include <iterator>

namespace qg::test {

void rpcFraming();
void jsonRoundTrip();
void invalidJson();
void configRoundTrip();
void opacityPreference();
void compactCompatibility();
void legacyClaudeProfiles();
void invalidProfile();
void filesystemContracts();
void isolatedOptions();
void cacheCompatibility();
void atomicWrite();
void timestampsAndLabels();
void themePreference();
void macPlatformTests();
void macProviderTests();
void macPresentationTests();
void oauthTests();
void desktopHistoryTests();
void antigravityTests();
void providerLoginTests();
void layoutTests();
void radialLayoutTests();
void compactLimitTests();
void geminiCompactTests();
void freshnessTests();
void reorderTests();
void appVersionTests();
void appUpdateSettingsTests();
void appUpdateTests();
void providerParserTests();
void windowChrome();
void installPathTests();
void coreContracts();
void appModelTests();
void typedWorker();
void overlayTests();
void popupMenuLayout();
void popupMenuNavigation();
#ifdef _WIN32
int smokeRelaunch(const std::wstring& path);
void routedTaskbarInput();

// Opt-in only. A private input desktop isolates real keys and pointer presses from the user's windows.
// The controller stays on the original desktop so it can restore it even if the probe crashes or hangs.
namespace {
using Desktop = UniqueHandle<HDESK, CloseDesktop>;

void inputPeer(std::stop_token stop, HDESK desktop, bool tray) {
    if (!SetThreadDesktop(desktop)) return;
    const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | (tray ? WS_EX_TOPMOST : 0), L"STATIC",
                                  tray ? L"QuotaGadget.Test.Tray" : L"QuotaGadget.Test.Peer", WS_POPUP, 20,
                                  tray ? height - 160 : 20, width - 40, tray ? 80 : height - 40, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    if (!window) return;
    if (!tray) {
        const auto count = +[](HWND w, UINT message, WPARAM wp, LPARAM lp) -> LRESULT {
            static int presses{};
            if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) ++presses;
            if (message == WM_APP) return presses;
            return DefWindowProcW(w, message, wp, lp);
        };
        SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(count));
    }
    ShowWindow(window, tray ? SW_SHOWNOACTIVATE : SW_SHOW);
    while (!stop.stop_requested()) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 25, QS_ALLINPUT);
    }
    DestroyWindow(window);
}

int runPrivateInputTest() {
    POINT saved{};
    Desktop original(OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP | DESKTOP_READOBJECTS));
    require(original && GetCursorPos(&saved), "read the current input desktop");
    auto name = L"QuotaGadget.Test." + randomPathId();
    Desktop desktop(CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr));
    require(static_cast<bool>(desktop), "create a private input desktop");
    // Cross-process SetParent attaches queues. Give the foreground peer its own independent thread.
    std::jthread peer(inputPeer, desktop.value, false), tray(inputPeer, desktop.value, true);
    std::wstring exe(32768, 0);
    const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    require(length && length < exe.size(), "resolve the test executable");
    exe.resize(length);
    auto command = L"\"" + exe + L"\" --taskbar-input-child";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = name.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                           &startup, &child),
            "start the isolated input probe");
    KernelHandle process(child.hProcess), thread(child.hThread);
    const bool switched = SwitchDesktop(desktop.value) != FALSE;
    DWORD result = 1;
    if (switched && WaitForSingleObject(child.hProcess, 20000) == WAIT_OBJECT_0)
        GetExitCodeProcess(child.hProcess, &result);
    else
        TerminateProcess(child.hProcess, 1);
    require(switched, "activate the private input desktop");
    Desktop current(OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS));
    wchar_t active[128]{};
    DWORD size{};
    const bool stillPrivate =
        GetUserObjectInformationW(current.value, UOI_NAME, active, sizeof(active), &size) && name == active;
    // Respect a desktop switch or lock performed by the user while the fixture was running.
    require(stillPrivate, "the private desktop remained active throughout the input test");
    require(SwitchDesktop(original.value), "restore the original desktop");
    require(SetCursorPos(saved.x, saved.y), "restore the cursor on the original desktop");
    return static_cast<int>(result);
}
} // namespace

// Run in a fresh process, using only the synthetic preview accounts.
static int bench() {
    using Clock = std::chrono::steady_clock;
    AppConfig config;
    View view;
    populatePreviewSample(config, view);
    const auto timed = [](int count, auto run) {
        const auto start = Clock::now();
        for (int i = 0; i < count; ++i)
            run(i);
        return std::chrono::duration<double, std::micro>(Clock::now() - start).count() / count;
    };
    const auto layoutTime = [&](const char* name, auto make) {
        size_t items = 0;
        const double us = timed(5000, [&](int) { items += make().items.size(); });
        std::printf("%s %.3f us/op (%zu items)\n", name, us, items);
    };
    layoutTime("Normal", [&] { return makeLayout(config, view); });
    config.compact = true;
    layoutTime("Compact", [&] { return makeLayout(config, view); });
    config.compact = false;
    AppConfig taskbar;
    taskbar.rows = config.rows;
    taskbar.taskbar = true;
    layoutTime("Taskbar", [&] { return makeLayout(taskbar, view); });

    struct Window {
        HWND hwnd{};

        ~Window() {
            if (hwnd) DestroyWindow(hwnd);
        }
    } windows[4];

    Surface surfaces[4]{Surface{}, Surface{true}, Surface{}, Surface{}};
    auto card = makeLayout(config, view);
    double cold = 0;
    const auto open = [&](int i, const Layout& layout) {
        const RECT rect{0, 0, static_cast<LONG>(std::ceil(layout.width)),
                        static_cast<LONG>(std::ceil(layout.height))};
        windows[i].hwnd = createFramelessPopup(nullptr, L"QuotaGadgetBench", DefWindowProcW,
                                               i == 1 ? WS_EX_LAYERED : 0, rect, nullptr);
        if (!windows[i].hwnd) throw Failure{E_FAIL};
        cold +=
            timed(1, [&](int) { check(surfaces[i].paint(windows[i].hwnd, layout, 96, true) ? S_OK : E_FAIL); });
    };
    open(0, card);
    open(1, makeLayout(taskbar, view));
    open(2, makeSettingsLayout(config, view));
    open(3, buildPopupMenuLayout(buildWidgetContextMenu(false), false, 1.f));
    PROCESS_MEMORY_COUNTERS_EX mem{};
    check(
        K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem))
            ? S_OK
            : E_FAIL);
    std::printf("Cold (4 paints) %.3f ms; PrivateUsage %zu KiB\n", cold / 1000, mem.PrivateUsage / 1024);
    for (bool changed : {false, true}) {
        const double us = timed(500, [&](int i) {
            if (changed) card.light = i % 2 == 0;
            check(surfaces[0].paint(windows[0].hwnd, card, 96) ? S_OK : E_FAIL);
        });
        std::printf("%s %.3f us/op\n", changed ? "Changed" : "Unchanged", us);
    }
    const auto root = std::filesystem::path(installedAppPath()).parent_path().parent_path().parent_path();
    const auto exe = root / "dist/QuotaGadget.exe";
    if (std::filesystem::is_regular_file(exe))
        std::printf("dist/QuotaGadget.exe %llu bytes\n", std::filesystem::file_size(exe));
    for (auto dir : {"src", "tests"}) {
        if (!std::filesystem::is_directory(root / dir)) continue;
        size_t loc = 0;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root / dir)) {
            if (!entry.is_regular_file()) continue;
            std::ifstream in(entry.path());
            if (!in) throw Failure{E_FAIL};
            for (std::string line; std::getline(in, line);)
                ++loc;
        }
        std::printf("%s %zu lines\n", dir, loc);
    }
    return 0;
}
#endif

int runAll() {
    struct Case {
        const char* name;
        void (*run)();
    };

    const Case cases[] = {
        {"JSON round trip", jsonRoundTrip},
        {"malformed JSON", invalidJson},
        {"fragmented RPC handshake", rpcFraming},
        {"settings compatibility", configRoundTrip},
        {"card opacity preference", opacityPreference},
        {"legacy Claude desktop account migration", legacyClaudeProfiles},
        {"profile validation", invalidProfile},
        {"filesystem queries and cleanup", filesystemContracts},
        {"isolated CLI options", isolatedOptions},
        {"cache compatibility", cacheCompatibility},
        {"atomic persistence", atomicWrite},
        {"display data", timestampsAndLabels},
        {"theme preference", themePreference},
        {"compact compatibility", compactCompatibility},
        {"layout and hit testing", layoutTests},
#ifdef _WIN32
        {"Windows install paths and file identity", installPathTests},
        {"frameless DWM popup", windowChrome},
#endif
        {"provider parsers", providerParserTests},
#ifdef _WIN32
        {"owned-only OAuth refresh", oauthTests},
        {"Claude Desktop local history", desktopHistoryTests},
        {"Antigravity daemon and CLI fallback", antigravityTests},
        {"isolated provider login", providerLoginTests},
#endif
        {"radial layout", radialLayoutTests},
        {"limiting pools and strip geometry", compactLimitTests},
        {"Gemini compact quota and nested Claude warning", geminiCompactTests},
        {"immediate failure, stale and recovery", freshnessTests},
        {"animated Settings reorder", reorderTests},
        {"app version precedence", appVersionTests},
        {"app update settings", appUpdateSettingsTests},
        {"verified app replacement", appUpdateTests},
        {"portable core contracts", coreContracts},
        {"shared application model", appModelTests},
        {"status, strip hover and tray summaries", overlayTests},
#ifdef _WIN32
        {"typed worker execution and cancellation", typedWorker},
        {"popup menu model and layout", popupMenuLayout},
        {"popup menu placement and keyboard navigation", popupMenuNavigation},
#else
        {"macOS platform", macPlatformTests},
        {"macOS providers", macProviderTests},
        {"macOS presentation", macPresentationTests},
#endif
    };
    int failed = 0;
    for (const auto& test : cases) {
        try {
            test.run();
            std::printf("PASS %s\n", test.name);
        } catch (const std::exception& error) {
            std::printf("FAIL %s (%s)\n", test.name, error.what());
            ++failed;
        }
    }
    std::printf("%zu test groups, %d failed\n", std::size(cases), failed);
    return failed ? 1 : 0;
}

} // namespace qg::test

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    if (argc == 1) return qg::test::runAll();
    const std::wstring_view mode(argv[1]);
    if (argc == 2 && (mode == L"--taskbar-input" || mode == L"--taskbar-input-child")) {
        try {
            if (mode == L"--taskbar-input") return qg::test::runPrivateInputTest();
            qg::test::routedTaskbarInput();
            return 0;
        } catch (const std::exception& error) {
            std::printf("FAIL routed taskbar input (%s)\n", error.what());
            return 1;
        }
    }
    if (argc == 2 && mode == L"--bench") {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
        int result = 1;
        try {
            result = qg::test::bench();
        } catch (const qg::Failure& error) {
            std::printf("Benchmark failed: HRESULT %08lx\n", error.hr);
        } catch (const std::exception& error) {
            std::printf("Benchmark failed: %s\n", error.what());
        }
        CoUninitialize();
        return result;
    }
    if (argc == 3 && mode == L"--smoke-relaunch") return qg::test::smokeRelaunch(argv[2]);
    const bool explorer = argc == 4 && mode == L"--check-explorer-icon";
    if (!explorer && (argc != 3 || mode != L"--render-previews")) return 2;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    const auto result = explorer ? qg::checkExplorerIcon(argv[2], argv[3]) : qg::renderAllPreviews(argv[2]);
    CoUninitialize();
    return result;
}
#endif
