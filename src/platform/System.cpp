// platform — Bridge startup preferences, tray state and message dispatch to Win32.
// Shell UI stays on the message thread. Exclusive provider locks may also be acquired by workers.

#include "System.h"
#include "AppInstall.h"
#include "FileSystem.h"
#include "Handles.h"
#include "core/Types.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <exception>

namespace qg {

namespace {
constexpr auto runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool writeStartupValue(bool enable, const std::wstring& path) {
    RegKeyHandle key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, runKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key.value, nullptr) !=
        ERROR_SUCCESS)
        return false;
    if (!enable) {
        const auto result = RegDeleteValueW(key.value, L"QuotaGadget");
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }
    if (path.empty()) return false;
    const auto command = joinText({L"\"", path, L"\" --startup"});
    return RegSetValueExW(key.value, L"QuotaGadget", 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                          static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
} // namespace

bool setLaunchAtStartup(bool enable) {
    return !environment(L"QUOTAGADGET_INSTALL_DIR").empty() || writeStartupValue(enable, installedAppPath());
}

void updateInstallShortcuts(const std::wstring& target) {
    if (environment(L"QUOTAGADGET_INSTALL_DIR").empty() &&
        RegGetValueW(HKEY_CURRENT_USER, runKey, L"QuotaGadget", RRF_RT_ANY, nullptr, nullptr, nullptr) ==
            ERROR_SUCCESS)
        writeStartupValue(true, target);

    const auto roaming = environment(L"APPDATA");
    if (roaming.empty()) return;
    const auto programs = joinPath(roaming, L"Microsoft\\Windows\\Start Menu\\Programs");
    try {
        createDirectories(programs);
    } catch (const std::exception&) {
        return; // A read-only Start Menu must not prevent launch.
    }
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
        SUCCEEDED(link->SetPath(target.c_str())) &&
        SUCCEEDED(link->SetWorkingDirectory(parentPath(target).c_str())) && SUCCEEDED(link.As(&file)))
        file->Save(joinPath(programs, L"QuotaGadget.lnk").c_str(), TRUE);
}

bool systemUsesLightTheme(const wchar_t* value) {
    DWORD light = 1;
    DWORD size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", value,
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light != 0;
}

void TrayIcon::update(HWND window, UINT dpi, UINT message, bool light, const wchar_t* tip) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = message;
    IconHandle icon(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(light ? 103 : 102),
                                                  IMAGE_ICON, GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                                                  GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0)));
    data.hIcon = icon.value;
    wcscpy_s(data.szTip, tip);
    installed = Shell_NotifyIconW(installed ? NIM_MODIFY : NIM_ADD, &data) != FALSE;
}

void TrayIcon::remove(HWND window) {
    if (!installed) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &data);
    installed = false;
}

int windowMessageLoop() {
    MSG message{};
    BOOL status;
    while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return status < 0 ? 1 : 0;
}

SrwLockGuard::SrwLockGuard(SrwLock& lock) noexcept : owner(&lock) {
    AcquireSRWLockExclusive(&lock.lock);
}

SrwLockGuard::SrwLockGuard(SrwLock& lock, CancelToken stop) noexcept {
    while (!stop.stop_requested()) {
        if (TryAcquireSRWLockExclusive(&lock.lock)) {
            owner = &lock;
            break;
        }
        if (stop.wait(25)) break;
    }
}

SrwLockGuard::~SrwLockGuard() {
    if (owner) ReleaseSRWLockExclusive(&owner->lock);
}

} // namespace qg
