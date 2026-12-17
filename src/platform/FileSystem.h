// platform — Validate profile boundaries and persist the two local JSON documents.
// Blocking calls on the caller's thread. Each save publishes one complete file at a time.

#pragma once

#include "core/Config.h"

namespace qg {

// Windows compares case-insensitively. macOS checks identity for existing paths and folds absent names.
bool equalPath(std::wstring_view left, std::wstring_view right);
bool fileExists(const std::wstring& path);
bool directoryExists(const std::wstring& path);
// True only for a directory this call created. Do not claim an existing directory for temporary cleanup.
bool createNewDirectory(const std::wstring& path);
void createDirectories(const std::wstring& path);
// Absolute lexical normalization alone cannot exclude symlinks or reparse points.
std::wstring normalizeFullPath(const std::wstring& path);
// Reject ambiguous components and existing links up to the root. A missing leaf can pass.
// This is a point-in-time check, so writes still have to validate their own destination.
bool isSafeIsolatedPath(const std::wstring& path);
// Only a safe, direct profiles child of the gadget home with a 32-hex-digit name is gadget-owned.
bool ownedProfilePath(const std::wstring& home, const std::wstring& profile);
// Returns the local provider profile or an empty path for machine-local Antigravity discovery.
std::wstring defaultProfileDir(ProviderKind provider);
bool isDefaultProfile(const AccountSpec&);
// The per-user data root. Isolated runs use the supplied configuration directory instead.
std::wstring gadgetHomeDir();
// An unset or empty variable yields an empty string. Validate environment roots before joining paths.
std::wstring environment(const wchar_t* key);
#ifdef __APPLE__
bool isExecutable(const std::wstring& path);
std::wstring cliSearchPath();
#endif
std::wstring temporaryDirectory();
std::wstring randomUuid();
// A UUID without separators for a fresh file or profile name.
std::wstring randomPathId();
// File size and reads throw on failure. Reads are capped at 32 MiB before allocation.
uint64_t fileSize(const std::wstring& path);
std::string readFileBytes(const std::wstring& path);
// Publish a flushed sibling by rename. A failure throws. No transaction spans settings and cache.
void writeFileAtomic(const std::wstring&, std::string_view);

// The name borrows enumeration storage. modified orders entries on this host only, in FILETIME ticks
// on Windows and Unix nanoseconds on macOS. A directory may itself be a link.
struct DirectoryEntry {
    std::wstring_view name;
    uint64_t modified{};
    bool directory{};
    bool reparsePoint{};
};

// Enumeration is synchronous. Copy the entry name inside the callback if it must survive the next item.
void visitDirectory(const std::wstring& directory, const void* context,
                    void (*visit)(const void*, const DirectoryEntry&));

template <class Visitor> void visitDirectory(const std::wstring& directory, const Visitor& visit) {
    visitDirectory(directory, &visit, [](const void* context, const DirectoryEntry& entry) {
        (*static_cast<const Visitor*>(context))(entry);
    });
}

// Best effort for a caller-owned absolute scratch tree only. Never pass the user profile or a data root.
void removeTemporaryTree(const std::wstring& directory) noexcept;

// Missing settings yield defaults. Invalid profiles throw. Legacy Claude rows collapse to one local profile.
AppConfig loadConfigFile(const std::wstring&);
// Advance the retained JSON snapshot only after successful publication.
void saveConfigFile(const std::wstring&, AppConfig&);
// The cache is optional. Missing or unreadable data leaves the configuration usable.
void loadCacheFile(const std::wstring&, AppConfig&);
void saveCacheFile(const std::wstring&, const AppConfig&);
int64_t nowEpochSeconds();

// The config path is absolute after parsing. Isolated runs skip discovery, provider work and self-update.
// noTray suppresses shell integration for the widget. startup honors the saved hidden preference.
struct AppOptions {
    std::wstring config;
    bool isolated = false;
    bool noTray = false;
    bool startup = false;
};

// --isolated and --config must appear together. The config and sibling cache must be distinct and
// outside protected roots. macOS additionally requires isolation for --no-tray. Invalid options throw.
AppOptions parseAppOptions(int argc, wchar_t* argv[]);

} // namespace qg
