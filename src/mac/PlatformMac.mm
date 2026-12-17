// mac — Implement POSIX file, cancellation and startup primitives for the shared platform API.
// File and lock operations are synchronous. Login registration belongs to the main thread.

#include "platform/FileSystem.h"
#include "platform/Handles.h"
#include "platform/System.h"
#import <Foundation/Foundation.h>
#import <ServiceManagement/ServiceManagement.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <dirent.h>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

namespace qg {
namespace {
[[noreturn]] void invalidPath() {
    fail("Invalid gadget data or path");
}

struct File {
    int fd;

    explicit File(int fd) : fd(fd) {}

    ~File() {
        if (fd >= 0) close(fd);
    }

    File(const File&) = delete;
    File& operator=(const File&) = delete;

    File(File&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
};

std::string native(std::wstring_view path) {
    if (path.empty() || path.find(L'\0') != path.npos) invalidPath();
    return wideToUtf8(path);
}

std::wstring resolved(const std::wstring& path) {
    std::unique_ptr<char, decltype(&free)> canonical(realpath(native(path).c_str(), nullptr), free);
    return canonical ? utf8ToWide(canonical.get()) : std::wstring{};
}

bool validParts(const std::filesystem::path& path) {
    if (!path.is_absolute()) return false;
    for (const auto& part : path)
        if (part == "." || part == "..") return false;
    return true;
}

// Hold each parent open while opening its child. An intervening symlink cannot redirect a write.
File openDirectory(const std::filesystem::path& path, bool create) {
    if (!validParts(path)) invalidPath();
    constexpr int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    File current(open("/", flags));
    if (current.fd < 0) invalidPath();
    for (const auto& part : path.relative_path()) {
        if (part.empty()) continue;
        int next = openat(current.fd, part.c_str(), flags);
        if (next < 0 && errno == ENOENT && create) {
            if (mkdirat(current.fd, part.c_str(), 0700) && errno != EEXIST) invalidPath();
            next = openat(current.fd, part.c_str(), flags);
        }
        if (next < 0) invalidPath();
        close(std::exchange(current.fd, next));
    }
    return current;
}

bool writableLeaf(int parent, const char* name) {
    struct stat entry{};
    if (fstatat(parent, name, &entry, AT_SYMLINK_NOFOLLOW) == 0) return S_ISREG(entry.st_mode);
    return errno == ENOENT;
}

std::wstring userHome() {
    auto home = environment(L"HOME");
    if (!home.starts_with(L'/')) invalidPath();
    return home;
}
} // namespace

uint64_t steadyMillis() noexcept {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool CancelToken::wait(unsigned milliseconds) const noexcept {
    const auto until = steadyMillis() + milliseconds;
    pollfd fd{reader, POLLIN, 0};
    while (!stop_requested()) {
        const auto now = steadyMillis();
        if (now >= until) break;
        if (poll(&fd, 1, static_cast<int>(std::min<uint64_t>(until - now, INT_MAX))) < 0 && errno != EINTR) break;
    }
    return stop_requested();
}

CancelSource::CancelSource() {
    if (pipe(signal)) fail("Could not create cancellation pipe");
    for (const auto fd : signal)
        fcntl(fd, F_SETFD, FD_CLOEXEC);
}

CancelSource::~CancelSource() {
    close(signal[0]);
    close(signal[1]);
}

void CancelSource::requestStop() noexcept {
    // Wake every poller with one byte. No reader drains the pipe, so later waits observe the same stop.
    if (!cancelled.exchange(true, std::memory_order_release))
        while (write(signal[1], "x", 1) < 0 && errno == EINTR) {
        }
}

SrwLockGuard::SrwLockGuard(SrwLock& lock) noexcept : owner(&lock) {
    lock.lock.lock();
}

SrwLockGuard::SrwLockGuard(SrwLock& lock, CancelToken stop) noexcept {
    while (!stop.stop_requested()) {
        if (lock.lock.try_lock()) {
            owner = &lock;
            return;
        }
        if (stop.wait(25)) return;
    }
}

SrwLockGuard::~SrwLockGuard() {
    if (owner) owner->lock.unlock();
}

bool equalPath(std::wstring_view left, std::wstring_view right) {
    if (left == right) return true;
    if (left.empty() || right.empty()) return false;
    // APFS volumes can be case-sensitive or case-insensitive. Use actual file identity for existing paths.
    struct stat leftInfo{}, rightInfo{};
    const auto lhs = native(left), rhs = native(right);
    if (stat(lhs.c_str(), &leftInfo) == 0 && stat(rhs.c_str(), &rightInfo) == 0)
        return leftInfo.st_dev == rightInfo.st_dev && leftInfo.st_ino == rightInfo.st_ino;
    // Reserve absent protected names (including cache.json) on case-insensitive volumes too.
    return [[NSString stringWithUTF8String:lhs.c_str()]
               caseInsensitiveCompare:[NSString stringWithUTF8String:rhs.c_str()]] == NSOrderedSame;
}

std::wstring environment(const wchar_t* key) {
    const auto value = getenv(wideToUtf8(key).c_str());
    return value ? utf8ToWide(value) : std::wstring{};
}

std::wstring temporaryDirectory() {
    const auto path = resolved(utf8ToWide(NSTemporaryDirectory().fileSystemRepresentation));
    if (path.empty()) invalidPath();
    return path;
}

std::wstring randomUuid() {
    return utf8ToWide(NSUUID.UUID.UUIDString.lowercaseString.UTF8String);
}

bool isExecutable(const std::wstring& path) {
    return fileExists(path) && access(native(path).c_str(), X_OK) == 0;
}

bool createNewDirectory(const std::wstring& path) {
    return mkdir(native(path).c_str(), 0700) == 0;
}

void createDirectories(const std::wstring& path) {
    openDirectory(native(path), true);
}

std::wstring normalizeFullPath(const std::wstring& path) {
    return utf8ToWide(std::filesystem::absolute(native(path)).lexically_normal().string());
}

bool isSafeIsolatedPath(const std::wstring& path) {
    if (path.empty() || path.find(L'\0') != path.npos) return false;
    const std::filesystem::path candidate(native(path));
    if (!validParts(candidate)) return false;
    for (auto current = candidate;; current = current.parent_path()) {
        struct stat entry{};
        if (lstat(current.c_str(), &entry) == 0) {
            if (S_ISLNK(entry.st_mode)) return false;
        } else if (errno != ENOENT)
            return false;
        if (current == current.root_path()) return true;
    }
}

bool ownedProfilePath(const std::wstring& home, const std::wstring& profile) {
    const auto leaf = fileName(profile);
    if (leaf.size() != 32 || leaf.find_first_not_of(L"0123456789abcdefABCDEF") != leaf.npos ||
        !isSafeIsolatedPath(profile) || !isSafeIsolatedPath(home))
        return false;
    const auto expected = joinPath(home, L"profiles");
    const auto parent = parentPath(profile);
    if (parent != expected) return false;
    if (!directoryExists(parent)) return true; // The checked, literal parent will be created on first login.
    const auto root = resolved(home);
    return !root.empty() && resolved(parent) == joinPath(root, L"profiles");
}

std::wstring defaultProfileDir(ProviderKind provider) {
    if (provider == ProviderKind::Antigravity) return {};
    return joinPath(userHome(), provider == ProviderKind::Claude ? L".claude" : L".codex");
}

std::wstring gadgetHomeDir() {
    return joinPath(userHome(), L"Library/Application Support/QuotaGadget");
}

void visitDirectory(const std::wstring& path, const void* context,
                    void (*visit)(const void*, const DirectoryEntry&)) {
    if (path.empty()) return;
    std::unique_ptr<DIR, decltype(&closedir)> directory(opendir(native(path).c_str()), closedir);
    if (!directory) return;
    while (const auto* directoryEntry = readdir(directory.get())) {
        std::string_view child(directoryEntry->d_name);
        if (child == "." || child == "..") continue;
        struct stat entry{};
        if (fstatat(dirfd(directory.get()), directoryEntry->d_name, &entry, AT_SYMLINK_NOFOLLOW)) continue;
        std::wstring name;
        try {
            name = utf8ToWide(child);
        } catch (const std::exception&) {
            continue;
        }
        const auto time = uint64_t(entry.st_mtimespec.tv_sec) * 1000000000 + entry.st_mtimespec.tv_nsec;
        visit(context, {name, time, S_ISDIR(entry.st_mode), S_ISLNK(entry.st_mode)});
    }
}

std::string readFileBytes(const std::wstring& path) {
    File file(open(native(path).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    struct stat entry{};
    if (file.fd < 0 || fstat(file.fd, &entry) || !S_ISREG(entry.st_mode) || entry.st_size < 0 ||
        entry.st_size > 32 * 1024 * 1024)
        invalidPath();
    std::string bytes(static_cast<size_t>(entry.st_size), '\0');
    for (size_t pos = 0; pos < bytes.size();) {
        const auto n = read(file.fd, bytes.data() + pos, bytes.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) invalidPath();
        pos += static_cast<size_t>(n);
    }
    return bytes;
}

void writeFileAtomic(const std::wstring& path, std::string_view data) {
    const std::filesystem::path target(native(path));
    const auto name = target.filename();
    if (!validParts(target) || name.empty()) invalidPath();
    auto parent = openDirectory(target.parent_path(), true);
    if (!writableLeaf(parent.fd, name.c_str())) invalidPath();
    // Publish settings and cache independently. openat, renameat and unlinkat share the held parent so
    // an intervening path substitution cannot redirect the temp file or its final rename.
    const auto scratch = native(randomPathId()) + ".tmp";
    File file(openat(parent.fd, scratch.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (file.fd < 0) invalidPath();
    while (!data.empty()) {
        const auto n = write(file.fd, data.data(), std::min<size_t>(data.size(), INT_MAX));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        data.remove_prefix(static_cast<size_t>(n));
    }
    if (data.empty() && fsync(file.fd) == 0 && writableLeaf(parent.fd, name.c_str()) &&
        renameat(parent.fd, scratch.c_str(), parent.fd, name.c_str()) == 0)
        return;
    unlinkat(parent.fd, scratch.c_str(), 0);
    invalidPath();
}

bool setLaunchAtStartup(bool enable) {
    SMAppService* service = SMAppService.mainAppService;
    if (enable && service.status == SMAppServiceStatusEnabled) return true;
    if (!enable && service.status == SMAppServiceStatusNotRegistered) return true;
    return enable ? [service registerAndReturnError:nullptr] : [service unregisterAndReturnError:nullptr];
}
} // namespace qg
