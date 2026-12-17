// platform — Stage one replacement of an executable or application bundle.
// The installer borrows its target path for its entire lifetime. Serialize writes to the same installation.

#pragma once
#include "Handles.h"
#include <string>
#include <string_view>

namespace qg {
// Current executable on Windows or main bundle on macOS. May differ from the normal installation target.
std::wstring installedAppPath();
#ifdef _WIN32
// The caller owns the returned process handle. An empty handle means the child did not start.
KernelHandle launchReplacement(const std::wstring& path, bool atStartup = false, bool noTray = false);
// Per-user target, redirected by QUOTAGADGET_INSTALL_DIR. Empty when no installation root is available.
std::wstring canonicalAppPath();
// The default scope is empty. Override directories get distinct mutex and window-class suffixes.
std::wstring installScopeSuffix();
// Prefer file IDs, including hard links. Fall back to normalized paths when either file cannot be opened.
bool sameAppFile(const std::wstring& left, const std::wstring& right);
// Only the launch path holding the installation lock may discard stale .old and .new siblings.
void cleanInstallSiblings(const std::wstring& target);
#endif
// The input must fit the native 32-bit byte count. The digest is usable only on success.
bool sha256(std::string_view bytes, unsigned char (&digest)[32]);

// Noncopyable, single-use staging owner. Destruction cleans up only its own unpublished update.
// Keep the referenced path alive and unchanged through destruction.
struct AppInstall {
    explicit AppInstall(const std::wstring& path) : target(path) {}

    AppInstall(const AppInstall&) = delete;
    ~AppInstall();

    // Call once before replace(). Reserve a fresh .new file on Windows or check bundle writability on macOS.
    bool prepare();
    // The caller verifies the digest first. Cancellation can abort staging. After displacement, finish
    // publication or attempt rollback before returning, even if cancellation arrives.
    bool replace(std::string_view bytes, CancelToken stop);
#ifdef _WIN32
    // First-launch path under the startup lock. Owns preparation and stale sibling cleanup.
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
