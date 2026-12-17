#pragma once
#include "Handles.h"
#include <string>
#include <string_view>

namespace qg {
std::wstring installedAppPath();
#ifdef _WIN32
KernelHandle launchReplacement(const std::wstring& path, bool atStartup = false, bool noTray = false);
std::wstring canonicalAppPath();
std::wstring installScopeSuffix();
bool sameAppFile(const std::wstring& left, const std::wstring& right);
void cleanInstallSiblings(const std::wstring& target);
#endif
bool sha256(std::string_view bytes, unsigned char (&digest)[32]);

// Owns only files created by this update attempt, never a pre-existing staging file.
struct AppInstall {
    explicit AppInstall(const std::wstring& path) : target(path) {}

    AppInstall(const AppInstall&) = delete;
    ~AppInstall();
    bool prepare();
    bool replace(std::string_view bytes, CancelToken stop);
#ifdef _WIN32
    bool installCopy(const std::wstring& source);
#endif
private:
    const std::wstring& target;
#ifdef _WIN32
    bool writeStage(std::string_view bytes);
    KernelHandle file;
    std::wstring staged;
#endif
};
} // namespace qg
