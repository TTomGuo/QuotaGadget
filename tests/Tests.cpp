#ifdef _WIN32
#include "FileFixture.h"
#include "PixelReadback.h"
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
    const auto host = +[](HWND w, UINT message, WPARAM wp, LPARAM lp) -> LRESULT {
        static thread_local int presses{};
        static thread_local bool light{};
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) ++presses;
        if (message == WM_APP) return presses;
        if (message == WM_APP + 1) {
            light = wp != 0;
            return RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
        if (message == WM_PAINT) {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(w, &ps);
            SetDCBrushColor(dc, light ? RGB(238, 242, 248) : RGB(28, 31, 39));
            FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            EndPaint(w, &ps);
            return 0;
        }
        return DefWindowProcW(w, message, wp, lp);
    };
    SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(host));
    ShowWindow(window, tray ? SW_SHOWNOACTIVATE : SW_SHOW);
    while (!stop.stop_requested()) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 25, QS_ALLINPUT);
    }
    DestroyWindow(window);
}

// An explicit path additionally exercises the shipping entry point and resources in a separate process.
// Close only the isolated HWND whose PID matches the process we created on this private desktop.
void probeRelease(const wchar_t* executable) {
    require(onPrivateDesktop(), "start the release probe only on the private desktop");
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize release readback");

    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;

    FileFixture fixture;
    const auto path = (fixture.root / L"accounts.json").wstring();
    AppConfig config;
    config.left = 120;
    config.top = 100;
    config.theme = "light";
    config.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
    auto& sample = config.rows.front().quota;
    sample.fetchedEpoch = nowEpochSeconds();
    sample.email = "orbit@example.com";
    sample.windows = {{"Gemini 5h", 8, sample.fetchedEpoch + 2730},
                      {"Claude Week", 94, sample.fetchedEpoch + 4830}};
    saveConfigFile(path, config);
    saveCacheFile((fixture.root / L"cache.json").wstring(), config);
    View view;
    view.light = true;
    view.now = sample.fetchedEpoch;
    const auto peer = FindWindowW(L"STATIC", L"QuotaGadget.Test.Peer");
    require(peer && SendMessageW(peer, WM_APP + 1, FALSE, 0), "paint private release backdrop");
    wchar_t desktop[128]{};
    DWORD size{};
    require(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof(desktop),
                                      &size),
            "identify the private desktop");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = desktop;
    PROCESS_INFORMATION child{};
    auto args = std::wstring(L"\"") + executable + L"\" --isolated --no-tray --config \"" + path + L"\"";
    require(
        CreateProcessW(executable, args.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child),
        "start the supplied isolated release");
    KernelHandle process(child.hProcess), thread(child.hThread);

    struct Cleanup {
        HANDLE process;

        ~Cleanup() {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) TerminateProcess(process, 1);
        }
    } cleanup{process.value};

    require(WaitForInputIdle(process.value, 5000) == 0, "wait for the isolated release");
    const auto window = FindWindowW(L"QuotaGadget.Desktop.Cpp.Isolated", nullptr);
    DWORD pid{};
    require(window && GetWindowThreadProcessId(window, &pid) && pid == child.dwProcessId &&
                IsWindowVisible(window),
            "find the isolated release window");
    std::printf("Isolated release PID %lu (--isolated --no-tray --config <fixture>)\n", pid);
    readPresented(window, makeLayout(config, view), GetDpiForWindow(window), false, "release", "normal");
    DWORD code{};
    require(PostMessageW(window, WM_CLOSE, 0, 0) && WaitForSingleObject(process.value, 3000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(process.value, &code) && !code,
            "close the isolated release normally");
}

// A helper can outlive the probe. Hold its process handle across the final job close so a reused
// PID cannot pass the cleanup check. Defer any assertion until the original desktop is restored.
bool closeInputJob(KernelHandle& job, DWORD minimum) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION totals{};

    struct {
        DWORD assigned, listed;
        ULONG_PTR pids[MAXIMUM_WAIT_OBJECTS];
    } members{};

    const bool counted =
        QueryInformationJobObject(job.value, JobObjectBasicAccountingInformation, &totals, sizeof(totals),
                                  nullptr) &&
        QueryInformationJobObject(job.value, JobObjectBasicProcessIdList, &members, sizeof(members), nullptr);
    KernelHandle active[MAXIMUM_WAIT_OBJECTS];
    bool verified = counted && totals.TotalProcesses >= minimum && members.assigned == members.listed &&
                    members.listed <= std::size(active);
    for (DWORD i = 0; verified && i < members.listed; ++i) {
        const auto pid = static_cast<DWORD>(members.pids[i]);
        active[i].value = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!active[i] && GetLastError() == ERROR_INVALID_PARAMETER) {
            std::printf("Private job member %lu already exited before close\n", pid);
            continue;
        }
        BOOL member{};
        verified = active[i] && IsProcessInJob(active[i].value, job.value, &member) && member;
        if (verified)
            std::printf("Private job member at close: %lu\n", pid);
        else
            active[i].close();
    }
    job.close();
    for (const auto& process : active)
        if (process && WaitForSingleObject(process.value, 5000) != WAIT_OBJECT_0) return false;
    std::printf("Private input job: %lu total, %lu at close, cleanup %s\n", totals.TotalProcesses, members.listed,
                verified ? "verified" : "unverified");
    return verified;
}

int runPrivateInputTest(const wchar_t* release) {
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
    if (release) command += L" \"" + std::filesystem::canonical(release).wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = name.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    // The controller owns the only (non-inheritable) job handle. Assign the suspended probe
    // before it can launch an isolated release. Neither descendant can outlive this watchdog.
    KernelHandle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    require(job && SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
            "configure private input job cleanup");
    PROCESS_INFORMATION child{};
    require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &child),
            "start the isolated input probe");
    KernelHandle process(child.hProcess), thread(child.hThread);
    if (!AssignProcessToJobObject(job.value, process.value)) {
        TerminateProcess(process.value, 1);
        WaitForSingleObject(process.value, 5000);
        throw std::runtime_error("assign suspended input probe to private job");
    }
    require(ResumeThread(thread.value) != DWORD(-1), "resume the isolated input probe");
    const bool switched = SwitchDesktop(desktop.value) != FALSE;
    DWORD result = 1;
    // Include both hosts' DWM fences and PrintWindow round trips in the private desktop watchdog.
    if (switched && WaitForSingleObject(process.value, 40000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.value, &result);
    else if (switched)
        std::puts("Private input watchdog expired. Closing the probe and isolated release job.");
    const bool cleaned = closeInputJob(job, release ? 2u : 1u);
    const bool stopped = WaitForSingleObject(process.value, 5000) == WAIT_OBJECT_0;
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
    require(stopped, "private job stopped the input probe");
    if (result) std::printf("Private input child exit 0x%08lx\n", result);
    if (result == 0) require(cleaned, "the private job released all input probes and remaining descendants");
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
    config.style = DisplayStyle::Compact;
    layoutTime("Compact", [&] { return makeLayout(config, view); });
    config.style = DisplayStyle::Normal;
    AppConfig taskbar;
    taskbar.rows = config.rows;
    taskbar.style = DisplayStyle::Taskbar;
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
    open(3, buildPopupMenuLayout(buildWidgetContextMenu(DisplayStyle::Normal), false, 1.f));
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
        {"control pixel legibility and presentation parity", pixelLegibility},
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
    if ((argc == 2 || argc == 3) && (mode == L"--taskbar-input" || mode == L"--taskbar-input-child")) {
        try {
            const auto* release = argc == 3 ? argv[2] : nullptr;
            if (mode == L"--taskbar-input") return qg::test::runPrivateInputTest(release);
            qg::test::routedTaskbarInput();
            if (release) qg::test::probeRelease(release);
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
