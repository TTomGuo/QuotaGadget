// platform — Enforce configuration, cache and profile path policy at the filesystem boundary.
// Synchronous on the calling thread. Absolute paths and native file identity take precedence over display names.

#include "FileSystem.h"
#include "core/Core.h"
#include "Handles.h"
#ifdef _WIN32
#include <objbase.h>
#else
#include <cerrno>
#include <stdexcept>
#include <sys/stat.h>
#endif
#include <chrono>
#include <exception>
#include <filesystem>

namespace qg {
namespace {
namespace fs = std::filesystem;

[[noreturn]] void invalidPath() {
    fail("Invalid gadget data or path");
}

fs::path filesystemPath(const std::wstring& path) {
    if (path.empty() || path.find(L'\0') != path.npos) return {};
#ifdef _WIN32
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0, nullptr, nullptr))
        return {};
    return fs::path(path);
#else
    try {
        return fs::path(wideToUtf8(path));
    } catch (const std::runtime_error&) {
        return {};
    }
#endif
}

#ifdef _WIN32
bool missing(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

template <class Query> std::wstring queryPath(Query query) {
    const DWORD size = query(nullptr, 0);
    if (!size) return {};
    std::wstring path(size, L'\0');
    const DWORD written = query(path.data(), size);
    if (!written || written >= size) return {};
    path.resize(written);
    return path;
}

std::wstring protectedHome(const wchar_t* key, std::wstring_view child) {
    const auto root = environment(key);
    if (pathRoot(root).empty()) invalidPath();
    return joinPath(root, child);
}
#endif
} // namespace

#ifdef _WIN32
bool equalPath(std::wstring_view left, std::wstring_view right) {
    if (left.empty() || right.empty()) return left.empty() && right.empty();
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

std::wstring environment(const wchar_t* key) {
    return queryPath([&](wchar_t* buf, DWORD size) { return GetEnvironmentVariableW(key, buf, size); });
}

std::wstring temporaryDirectory() {
    auto path = queryPath([](wchar_t* buf, DWORD size) { return GetTempPathW(size, buf); });
    if (path.empty()) invalidPath();
    return path;
}

std::wstring randomUuid() {
    GUID id{};
    wchar_t text[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, text, 40)) invalidPath();
    return std::wstring(text + 1, 36); // StringFromGUID2 encloses the UUID in braces.
}
#endif

bool isDefaultProfile(const AccountSpec& account) {
    return equalPath(account.profileDir, defaultProfileDir(account.provider));
}

bool fileExists(const std::wstring& path) {
    const auto target = filesystemPath(path);
    std::error_code ec;
    return !target.empty() && fs::is_regular_file(target, ec) && !ec;
}

bool directoryExists(const std::wstring& path) {
    const auto target = filesystemPath(path);
    std::error_code ec;
    return !target.empty() && fs::is_directory(target, ec) && !ec;
}

uint64_t fileSize(const std::wstring& path) {
    const auto target = filesystemPath(path);
    std::error_code ec;
    if (target.empty() || !fs::is_regular_file(target, ec) || ec) invalidPath();
    const auto size = fs::file_size(target, ec);
    if (ec) invalidPath();
    return size;
}

void removeTemporaryTree(const std::wstring& path) noexcept {
    try {
        const auto target = filesystemPath(path);
        if (target.empty() || pathRoot(path).empty()) return;
        const auto parent = parentPath(path);
        const auto leaf = fileName(path);
        if (parent == path || leaf.empty()) return;
        for (const auto& part : target)
            if (part == "." || part == "..") return;
#ifdef _WIN32
        if (leaf.back() == L' ' || leaf.back() == L'.' || leaf.find(L':') != leaf.npos) return;
#endif
        // remove_all unlinks a final symlink, but an ancestor symlink could redirect the operation.
        if (!isSafeIsolatedPath(parent)) return;
        std::error_code ec;
        fs::remove_all(target, ec);
    } catch (const std::exception&) {
    }
}

#ifdef _WIN32
bool createNewDirectory(const std::wstring& path) {
    const auto target = filesystemPath(path);
    if (target.empty() || pathRoot(path).empty()) invalidPath();
    std::error_code ec;
    const bool created = fs::create_directory(target, ec);
    if (ec) invalidPath();
    return created;
}

void createDirectories(const std::wstring& path) {
    const auto target = filesystemPath(path);
    if (target.empty() || pathRoot(path).empty()) invalidPath();
    std::error_code ec;
    fs::create_directories(target, ec);
    if (ec) invalidPath();
}

std::wstring normalizeFullPath(const std::wstring& path) {
    if (path.empty() || path.find(L'\0') != path.npos) invalidPath();
    auto result =
        queryPath([&](wchar_t* buf, DWORD size) { return GetFullPathNameW(path.c_str(), size, buf, nullptr); });
    if (result.empty()) invalidPath();
    return result;
}

bool isSafeIsolatedPath(const std::wstring& path) {
    const auto root = pathRoot(path);
    if (root.empty() || path.find(L'\0') != path.npos) return false;
    for (auto current = path;; current = parentPath(current)) {
        const auto name = fileName(current);
        if (name == L".." || name == L"." || (!name.empty() && (name.back() == L' ' || name.back() == L'.')) ||
            name.find(L':') != name.npos)
            return false;
        const auto attrs = GetFileAttributesW(current.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            if (!missing(GetLastError())) return false;
        } else if (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
            return false;
        if (current == root) return true;
    }
}

bool ownedProfilePath(const std::wstring& home, const std::wstring& profile) {
    const auto leaf = fileName(profile);
    return leaf.size() == 32 && leaf.find_first_not_of(L"0123456789abcdefABCDEF") == leaf.npos &&
           equalPath(parentPath(profile), joinPath(home, L"profiles")) && isSafeIsolatedPath(profile);
}

std::wstring defaultProfileDir(ProviderKind provider) {
    if (provider == ProviderKind::Antigravity) return {};
    return protectedHome(L"USERPROFILE", provider == ProviderKind::Codex ? L".codex" : L".claude");
}

std::wstring gadgetHomeDir() {
    return protectedHome(L"APPDATA", L"QuotaGadget");
}

void visitDirectory(const std::wstring& directory, const void* context,
                    void (*visit)(const void*, const DirectoryEntry&)) {
    WIN32_FIND_DATAW data{};
    FindHandle search(FindFirstFileW(joinPath(directory, L"*").c_str(), &data));
    if (!search) return;
    do {
        std::wstring_view name(data.cFileName);
        if (name == L"." || name == L"..") continue;
        const auto time =
            (uint64_t(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
        visit(context, {name, time, (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                        (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0});
    } while (FindNextFileW(search.value, &data));
}

std::string readFileBytes(const std::wstring& path) {
    KernelHandle file(CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
    LARGE_INTEGER size{};
    if (!file || !GetFileSizeEx(file.value, &size) || size.QuadPart > 32 * 1024 * 1024 || size.QuadPart < 0)
        invalidPath();
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD done{};
    if (!ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &done, nullptr) ||
        done != bytes.size())
        invalidPath();
    return bytes;
}

void writeFileAtomic(const std::wstring& path, std::string_view data) {
    if (!isSafeIsolatedPath(path) || data.size() > MAXDWORD) invalidPath();
    createDirectories(parentPath(path));
    // accounts.json and cache.json each publish a complete sibling. A short write or failed flush
    // must leave the old file readable and remove only the scratch file created by this call.
    const auto temp = joinText({path, randomPathId(), L".tmp"});
    KernelHandle file(
        CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) invalidPath();
    DWORD done{};
    const bool written = WriteFile(file.value, data.data(), static_cast<DWORD>(data.size()), &done, nullptr) &&
                         done == data.size() && FlushFileBuffers(file.value);
    file.close();
    if (written) {
        for (int attempts = 8; isSafeIsolatedPath(path);) {
            if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return;
            // NTFS can briefly deny a competing replacement while its rename completes.
            if (GetLastError() != ERROR_ACCESS_DENIED || --attempts == 0) break;
            Sleep(5);
        }
    }
    DeleteFileW(temp.c_str());
    invalidPath();
}

#endif

std::wstring randomPathId() {
    auto id = randomUuid();
    std::erase(id, L'-');
    return id;
}

AppConfig loadConfigFile(const std::wstring& path) {
#ifdef _WIN32
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (!missing(GetLastError())) invalidPath();
        return {};
    }
#else
    struct stat entry{};
    if (lstat(wideToUtf8(path).c_str(), &entry) != 0) {
        if (errno != ENOENT) invalidPath();
        return {};
    }
    if (!isSafeIsolatedPath(path) || !S_ISREG(entry.st_mode)) invalidPath();
#endif
    auto config = parseConfigJson(readFileBytes(path));
    const auto home = parentPath(path);
    bool hasClaude = false;
    for (auto row = config.rows.begin(); row != config.rows.end();) {
        auto& account = row->account;
        if (account.provider == ProviderKind::Antigravity
                ? !account.profileDir.empty()
                : !isDefaultProfile(account) && !ownedProfilePath(home, account.profileDir))
            invalidPath();
        if (account.provider == ProviderKind::Claude) {
            // Claude Desktop has one history. Collapse legacy profiles to avoid duplicate samples.
            if (hasClaude) {
                row = config.rows.erase(row);
                continue;
            }
            account.profileDir = defaultProfileDir(ProviderKind::Claude);
            hasClaude = true;
        }
        ++row;
    }
    return config;
}

void saveConfigFile(const std::wstring& path, AppConfig& config) {
    auto original = std::make_shared<const Json>(serializeConfigJson(config));
    writeFileAtomic(path, original->dump());
    config.original = std::move(original);
}

void loadCacheFile(const std::wstring& path, AppConfig& config) {
    try {
        applyCacheJson(readFileBytes(path), config);
    } catch (const std::exception&) {
    }
}

void saveCacheFile(const std::wstring& path, const AppConfig& config) {
    writeFileAtomic(path, serializeCacheJson(config));
}

int64_t nowEpochSeconds() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

AppOptions parseAppOptions(int argc, wchar_t* argv[]) {
    AppOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (arg == L"--isolated")
            options.isolated = true;
        else if (arg == L"--no-tray")
            options.noTray = true;
        else if (arg == L"--startup")
            options.startup = true;
        else if (arg == L"--config" && i + 1 < argc)
            options.config = normalizeFullPath(argv[++i]);
        else
            fail("Invalid arguments");
    }
    // A custom config changes the writable root, so it is valid only with the isolated execution policy.
    if (options.isolated == options.config.empty()) fail("Isolated mode requires a config path");
#ifndef _WIN32
    if (options.noTray && !options.isolated) fail("No-tray mode requires isolated mode");
#endif
    if (options.isolated) {
        // Reject protected ancestors too. A nested test folder could otherwise replace real provider state.
        const std::wstring protectedDirs[]{gadgetHomeDir(), defaultProfileDir(ProviderKind::Codex),
                                           defaultProfileDir(ProviderKind::Claude)};
        if (!isSafeIsolatedPath(options.config) ||
            !isSafeIsolatedPath(joinPath(parentPath(options.config), L"cache.json")))
            fail("Choose an isolated folder");
        const auto root = pathRoot(options.config);
        for (auto path = options.config;; path = parentPath(path)) {
            for (const auto& dir : protectedDirs)
                if (equalPath(path, dir)) fail("Choose an isolated folder");
            if (path == root) break;
        }
        if (equalPath(fileName(options.config), L"cache.json")) fail("Choose a distinct config file");
    } else
        options.config = joinPath(gadgetHomeDir(), L"accounts.json");
    return options;
}

} // namespace qg
