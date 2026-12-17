// platform — Expose login registration and Windows shell integration to the application.
// Tray operations and message dispatch belong to the owning UI thread. Icon sizes use the target DPI.

#pragma once

#ifdef _WIN32
#include <windows.h>
#include <string>
#endif

namespace qg {

// Apply per-user login registration. The model persists the preference only after the OS accepts it.
bool setLaunchAtStartup(bool enable);

#ifdef _WIN32
// Best-effort Start Menu and existing login entry repair after relocating the executable.
void updateInstallShortcuts(const std::wstring& target);
// Read the specified Windows app or system theme preference. The default input value is Light.
bool systemUsesLightTheme(const wchar_t* value);

// Owns one shell registration bound to the supplied HWND. Remove it before destroying the owner.
// A TaskbarCreated broadcast invalidates Explorer state, so reset forces the next update to add the icon.
class TrayIcon {
public:
    // tip is null terminated and fits the shell buffer (127 UTF-16 units plus terminator).
    void update(HWND window, UINT dpi, UINT message, bool light, const wchar_t* tip);
    void remove(HWND window);

    void reset() noexcept { installed = false; }

    explicit operator bool() const noexcept { return installed; }

private:
    bool installed = false;
};

// Run until WM_QUIT. Return 1 on a GetMessage failure, otherwise zero.
int windowMessageLoop();
#endif

} // namespace qg
