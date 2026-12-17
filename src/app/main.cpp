// app — Serialize Windows launch, self-install and activation of the existing widget.
// The main STA owns every HWND and must outlive the per-monitor-aware UI message loop.

#include "platform/AppInstall.h"
#include "platform/FileSystem.h"
#include "platform/System.h"
#include "ui/GadgetWindow.h"
#include <objbase.h>
#include <shellapi.h>

namespace qg {
namespace {
// Serialize installation and window creation. Release ownership before entering the message loop
// so another launcher can find the fully initialized window, even on simultaneous first launches.
struct StartupLock {
    KernelHandle mutex;
    bool owned = false;

    void release() {
        if (owned) ReleaseMutex(mutex.value);
        owned = false;
    }

    ~StartupLock() { release(); }
};

bool closeForInstall(HWND window, const std::wstring& target, const std::wstring& source) {
    DWORD pid{};
    GetWindowThreadProcessId(window, &pid);
    KernelHandle process(
        OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid));
    if (!process) return !IsWindow(window);
    std::wstring image(32768, L'\0');
    DWORD size = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process.value, 0, image.data(), &size)) return false;
    image.resize(size);
    const bool knownFile = sameAppFile(image, target) || sameAppFile(image, source);
    if (!knownFile && !equalPath(fileName(image), L"QuotaGadget.exe")) return false;
    PostMessageW(window, WM_CLOSE, 0, 0);
    const auto wait = WaitForSingleObject(process.value, 3000);
    if (wait == WAIT_OBJECT_0) return true;
    return wait == WAIT_TIMEOUT && TerminateProcess(process.value, 0) &&
           WaitForSingleObject(process.value, 2000) == WAIT_OBJECT_0;
}

int startWidget(HINSTANCE instance, AppOptions options) {
    StartupLock lock;
    std::wstring windowClass = L"QuotaGadget.Desktop.Cpp";
    const auto path = installedAppPath();
    // Isolated previews must neither install a copy nor signal the live desktop instance.
    if (options.isolated) {
        windowClass += L".Isolated";
    } else {
        const auto suffix = installScopeSuffix();
        windowClass += suffix;
        lock.mutex = KernelHandle(CreateMutexW(nullptr, FALSE, (L"Local\\QuotaGadget.Desktop" + suffix).c_str()));
        if (!lock.mutex) return 1;
        const auto wait = WaitForSingleObject(lock.mutex.value, 10000);
        lock.owned = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        if (!lock.owned) return 1;

        HWND existing = FindWindowW(windowClass.c_str(), nullptr);
        const auto target = canonicalAppPath();
        const bool needsInstall = !path.empty() && !target.empty() && !sameAppFile(path, target);
        if (needsInstall) {
            if (existing && closeForInstall(existing, target, path)) existing = nullptr;
            if (!existing && AppInstall(target).installCopy(path)) {
                updateInstallShortcuts(target);
                if (environment(L"QUOTAGADGET_NO_LAUNCH") == L"1" ||
                    launchReplacement(target, options.startup, options.noTray))
                    return 0;
            }
        }
        if (existing) {
            if (!options.startup) {
                DWORD pid{};
                GetWindowThreadProcessId(existing, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(existing, GadgetWindow::showWidgetMessage, 0, 0);
            }
            return 0;
        }
        const auto& cleanupPath = needsInstall || target.empty() ? path : target;
        if (!cleanupPath.empty()) cleanInstallSiblings(cleanupPath);
    }
    GadgetWindow app(std::move(options));
    if (!app.open(instance, windowClass.c_str())) return 1;
    lock.release();
    const auto result = windowMessageLoop();
    if (app.relaunchOnExit && !launchReplacement(path)) return 1;
    return result;
}
} // namespace

int runApplication(HINSTANCE instance) {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    AppOptions options;
    try {
        options = parseAppOptions(argc, argv);
    } catch (...) {
        LocalFree(argv);
        return 2;
    }
    LocalFree(argv);
    // The STA must outlive all DirectWrite, WIC and shell objects owned by startWidget.
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int result = 1;
    const bool interactive = !options.isolated;
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        result = startWidget(instance, std::move(options));
    } catch (...) {
        if (interactive)
            MessageBoxW(nullptr, L"Could not load gadget settings. Check accounts.json and reopen the gadget.",
                        L"QuotaGadget", MB_OK | MB_ICONERROR);
    }
    CoUninitialize();
    return result;
}

} // namespace qg

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    return qg::runApplication(instance);
}
