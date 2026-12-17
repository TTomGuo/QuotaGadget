#pragma once

#ifdef _WIN32
#include <windows.h>
#include <string>
#endif

namespace qg {

bool setLaunchAtStartup(bool enable);

#ifdef _WIN32
void updateInstallShortcuts(const std::wstring& target);
bool systemUsesLightTheme(const wchar_t* value);

class TrayIcon {
public:
    void update(HWND window, UINT dpi, UINT message, bool light, const wchar_t* tip);
    void remove(HWND window);

    void reset() noexcept { installed = false; }

    explicit operator bool() const noexcept { return installed; }

private:
    bool installed = false;
};

int windowMessageLoop();
#endif

} // namespace qg
