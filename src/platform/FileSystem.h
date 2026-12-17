#pragma once

#include "core/Config.h"

namespace qg {

bool equalPath(std::wstring_view left, std::wstring_view right);
bool fileExists(const std::wstring& path);
bool directoryExists(const std::wstring& path);
bool createNewDirectory(const std::wstring& path);
void createDirectories(const std::wstring& path);
std::wstring normalizeFullPath(const std::wstring& path);
bool isSafeIsolatedPath(const std::wstring& path);
bool ownedProfilePath(const std::wstring& home, const std::wstring& profile);
std::wstring defaultProfileDir(ProviderKind provider);
bool isDefaultProfile(const AccountSpec&);
std::wstring gadgetHomeDir();
std::wstring environment(const wchar_t* key);
#ifdef __APPLE__
bool isExecutable(const std::wstring& path);
std::wstring cliSearchPath();
#endif
std::wstring temporaryDirectory();
std::wstring randomUuid();
std::wstring randomPathId();
uint64_t fileSize(const std::wstring& path);
std::string readFileBytes(const std::wstring& path);
void writeFileAtomic(const std::wstring&, std::string_view);

struct DirectoryEntry {
    std::wstring_view name;
    uint64_t modified{};
    bool directory{};
    bool reparsePoint{};
};

// The entry's name is valid only for the duration of the callback.
void visitDirectory(const std::wstring& directory, const void* context,
                    void (*visit)(const void*, const DirectoryEntry&));

template <class Visitor> void visitDirectory(const std::wstring& directory, const Visitor& visit) {
    visitDirectory(directory, &visit, [](const void* context, const DirectoryEntry& entry) {
        (*static_cast<const Visitor*>(context))(entry);
    });
}

void removeTemporaryTree(const std::wstring& directory) noexcept;

AppConfig loadConfigFile(const std::wstring&);
void saveConfigFile(const std::wstring&, AppConfig&);
void loadCacheFile(const std::wstring&, AppConfig&);
void saveCacheFile(const std::wstring&, const AppConfig&);
int64_t nowEpochSeconds();

struct AppOptions {
    std::wstring config;
    bool isolated = false;
    bool noTray = false;
    bool startup = false;
};

AppOptions parseAppOptions(int argc, wchar_t* argv[]);

} // namespace qg
