#pragma once
#include "Test.h"
#include "platform/FileSystem.h"
#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#endif

namespace qg::test {
namespace fs = std::filesystem;

struct FileFixture {
    fs::path root = fs::canonical(fs::temp_directory_path()) / wideToUtf8(randomPathId());

    FileFixture() { require(createNewDirectory(root.wstring()), "create private fixture directory"); }

    ~FileFixture() { removeTemporaryTree(root.wstring()); }

    FileFixture(const FileFixture&) = delete;
    FileFixture& operator=(const FileFixture&) = delete;

    void write(const fs::path& relative, std::string_view data) const {
        auto path = root / relative;
        createDirectories(path.parent_path().wstring());
        writeFileAtomic(path.wstring(), data);
    }
};

#ifdef _WIN32
struct Variable {
    const wchar_t* key;
    std::wstring previous;

    Variable(const wchar_t* name, const fs::path& value) : key(name), previous(environment(key)) {
        require(SetEnvironmentVariableW(key, value.c_str()) != FALSE, "set fixture environment");
    }

    ~Variable() { SetEnvironmentVariableW(key, previous.empty() ? nullptr : previous.c_str()); }
};
#endif
} // namespace qg::test
