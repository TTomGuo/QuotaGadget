// platform — Identify, stage and replace the Windows executable in its installation directory.
// Launch and update paths run synchronously. Only the caller that owns a staging file may publish it.

#include "AppInstall.h"
#include "FileSystem.h"
#include "core/Core.h"
#include <bcrypt.h>
#include <cwchar>
#include <exception>

namespace qg {

KernelHandle launchReplacement(const std::wstring& path, bool atStartup, bool noTray) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    auto command = joinText({L"\"", path, L"\"", atStartup ? L" --startup" : L"", noTray ? L" --no-tray" : L""});
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                        &child))
        return {};
    CloseHandle(child.hThread);
    return KernelHandle(child.hProcess);
}

std::wstring installedAppPath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const auto n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!n) return {};
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

bool sha256(std::string_view bytes, unsigned char (&digest)[32]) {
    return BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                      reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())), static_cast<ULONG>(bytes.size()),
                      digest, sizeof(digest)) == 0;
}

std::wstring canonicalAppPath() {
    auto dir = environment(L"QUOTAGADGET_INSTALL_DIR");
    if (dir.empty()) {
        dir = environment(L"LOCALAPPDATA");
        if (dir.empty()) return {};
        dir = joinPath(dir, L"Programs\\QuotaGadget");
    }
    return normalizeFullPath(joinPath(dir, L"QuotaGadget.exe"));
}

std::wstring installScopeSuffix() {
    const auto dir = environment(L"QUOTAGADGET_INSTALL_DIR");
    if (dir.empty()) return {};
    auto path = parentPath(normalizeFullPath(joinPath(dir, L"QuotaGadget.exe")));
    if (const auto required = GetLongPathNameW(path.c_str(), nullptr, 0)) {
        std::wstring longPath(required, L'\0');
        const auto n = GetLongPathNameW(path.c_str(), longPath.data(), required);
        if (n && n < required) path.assign(longPath, 0, n);
    }
    CharLowerBuffW(path.data(), static_cast<DWORD>(path.size()));
    const std::string_view bytes(reinterpret_cast<const char*>(path.data()), path.size() * sizeof(wchar_t));
    unsigned char digest[32];
    if (!sha256(bytes, digest)) fail("Could not hash the install directory");
    wchar_t suffix[10];
    swprintf_s(suffix, L".%02x%02x%02x%02x", digest[0], digest[1], digest[2], digest[3]);
    return suffix;
}

bool sameAppFile(const std::wstring& left, const std::wstring& right) {
    auto info = [](const std::wstring& path, BY_HANDLE_FILE_INFORMATION& id) {
        KernelHandle file(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, 0, nullptr));
        return file && GetFileInformationByHandle(file.value, &id);
    };
    BY_HANDLE_FILE_INFORMATION leftInfo{}, rightInfo{};
    if (info(left, leftInfo) && info(right, rightInfo))
        return leftInfo.dwVolumeSerialNumber == rightInfo.dwVolumeSerialNumber &&
               leftInfo.nFileIndexHigh == rightInfo.nFileIndexHigh &&
               leftInfo.nFileIndexLow == rightInfo.nFileIndexLow;
    return equalPath(normalizeFullPath(left), normalizeFullPath(right));
}

void cleanInstallSiblings(const std::wstring& target) {
    DeleteFileW((target + L".old").c_str());
    DeleteFileW((target + L".new").c_str());
}

bool AppInstall::installCopy(const std::wstring& source) {
    try {
        createDirectories(parentPath(target));
        DeleteFileW((target + L".new").c_str());
        if (!prepare() || !writeStage(readFileBytes(source)) ||
            !MoveFileExW(staged.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return false;
        staged.clear();
        DeleteFileW((target + L".old").c_str());
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool AppInstall::prepare() {
    if (target.empty()) return false;
    staged = target + L".new";
    file.value =
        CreateFileW(staged.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    // A colliding .new belongs to a different attempt. The destructor must leave it in place.
    if (!file) staged.clear();
    return !!file;
}

AppInstall::~AppInstall() {
    file.close();
    if (!staged.empty()) DeleteFileW(staged.c_str());
}

bool AppInstall::writeStage(std::string_view bytes) {
    DWORD written{};
    if (!WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
        written != bytes.size() || !FlushFileBuffers(file.value))
        return false;
    file.close();
    return true;
}

bool AppInstall::replace(std::string_view bytes, CancelToken stop) {
    if (!writeStage(bytes)) return false;
    const auto old = target + L".old";
    for (int i = 0;; ++i) {
        if (stop.stop_requested()) return false;
        if (MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) break;
        if (GetLastError() != ERROR_ACCESS_DENIED || i == 4) return false;
        stop.wait(100);
    }
    // The running image is now .old. No cancellation point may leave the canonical path vacant.
    if (!MoveFileExW(staged.c_str(), target.c_str(), 0)) {
        MoveFileExW(old.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
        return false;
    }
    staged.clear();
    return true;
}
} // namespace qg
