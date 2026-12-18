#include "../Test.h"
#include "platform/FileSystem.h"
#include "platform/Process.h"
#include <cstdlib>
#include <future>
#include <sys/stat.h>
#include <unistd.h>

namespace qg::test {
namespace {
struct Fixture {
    std::wstring root = joinPath(temporaryDirectory(), L"quota-fixture-" + randomPathId());
    std::optional<std::string> oldHome;

    Fixture() {
        if (auto original = getenv("HOME")) oldHome = original;
        createDirectories(root);
        require(setenv("HOME", wideToUtf8(root).c_str(), 1) == 0, "set fixture home");
    }

    ~Fixture() {
        if (oldHome)
            setenv("HOME", oldHome->c_str(), 1);
        else
            unsetenv("HOME");
        removeTemporaryTree(root);
    }
};

AppOptions options(std::vector<std::wstring> args) {
    std::vector<wchar_t*> argv;
    for (auto& arg : args)
        argv.push_back(arg.data());
    return parseAppOptions(static_cast<int>(argv.size()), argv.data());
}

void filesAndFlags(const Fixture& fixture) {
    const auto data = joinPath(fixture.root, L"fixture data");
    const auto path = joinPath(data, L"settings.json");
    auto isolated = options({L"QuotaGadget", L"--isolated", L"--config", path, L"--no-tray"});
    require(isolated.isolated && isolated.noTray && isolated.config == path, "parse isolated startup");
    require(options({L"QuotaGadget"}).config ==
                joinPath(fixture.root, L"Library/Application Support/QuotaGadget/accounts.json"),
            "default Application Support path");
    rejects([&] { options({L"q", L"--no-tray"}); }, "reject invisible normal launch");
    rejects([&] { options({L"q", L"--config", path}); }, "require isolated config flag");
    rejects([&] { options({L"q", L"--isolated", L"--config", joinPath(fixture.root, L".codex/auth.json")}); },
            "reject default credential destination");
    rejects([&] { options({L"q", L"--isolated", L"--config", joinPath(data, L"CACHE.JSON")}); },
            "reject cache path collision");
    writeFileAtomic(path, R"({"accounts":[],"future":"kept"})");
    auto config = loadConfigFile(path);
    config.launchAtStartup = true;
    saveConfigFile(path, config);
    require(loadConfigFile(path).launchAtStartup && Json::parse(readFileBytes(path))["future"].text() == "kept",
            "persist login setting and unknown fields");
    struct stat info{};
    require(!stat(wideToUtf8(path).c_str(), &info) && (info.st_mode & 0777) == 0600, "private file mode");
    require(!stat(wideToUtf8(data).c_str(), &info) && (info.st_mode & 0777) == 0700, "private directory mode");

    const auto profiles = joinPath(data, L"profiles");
    const auto leaf = randomPathId();
    require(leaf.size() == 32 && leaf.find_first_not_of(L"0123456789abcdef") == leaf.npos,
            "generate a lowercase hexadecimal profile ID without separators");
    const auto profile = joinPath(profiles, leaf);
    require(ownedProfilePath(data, profile), "accept new owned profile");
    createDirectories(profile);
    require(ownedProfilePath(data, profile), "accept canonical owned profile");
    const auto alias = joinPath(profiles, randomPathId());
    require(symlink(wideToUtf8(profile).c_str(), wideToUtf8(alias).c_str()) == 0, "make profile symlink");
    bool observed = false;
    visitDirectory(profiles, [&](const DirectoryEntry& entry) {
        if (entry.name == fileName(alias)) observed = entry.reparsePoint;
    });
    require(observed && !ownedProfilePath(data, alias) && !isSafeIsolatedPath(joinPath(alias, L"entry")),
            "detect symlink in directory visit and owned path");
    rejects([&] { writeFileAtomic(joinPath(alias, L"entry"), "discard"); }, "reject redirected write");
    const auto joined = joinPath(data, L"link");
    require(symlink(wideToUtf8(path).c_str(), wideToUtf8(joined).c_str()) == 0, "make leaf symlink");
    rejects([&] { writeFileAtomic(joined, "discard"); }, "reject symlink destination");
    require(!fileExists(joinPath(profile, L"entry")) &&
                Json::parse(readFileBytes(path))["future"].text() == "kept",
            "preserve targets of rejected writes");
}

void childProcesses(const Fixture& fixture) {
    auto cli = joinPath(fixture.root, L"fixture CLI");
    auto script = [&](std::string_view source) {
        writeFileAtomic(cli, std::string("#!/bin/sh\n") + std::string(source));
        require(!chmod(wideToUtf8(cli).c_str(), 0700), "make fixture executable");
    };
    script("printf '%s|%s|%s' \"$QG_INPUT\" \"$PWD\" \"$PATH\"\n");
    auto env =
        runHiddenProcess(cli, ProcessMode::Usage, fixture.root, {{L"QG_INPUT", L"value with space"}}, L"", {});
    require(env && env.output.starts_with("value with space|" + wideToUtf8(fixture.root) + "|") &&
                env.output.find("/opt/homebrew/bin") != std::string::npos &&
                env.output.find("/.volta/bin") != std::string::npos,
            "child executable path, cwd and Finder environment");
    script(R"(read -r first
[ "$first" = 'hello' ] || exit 1
printf '%s\n' '{"method":"notice"}' '{"id":1,"result":{"ok":true}}'
read -r second
[ "$second" = 'query' ] || exit 1
printf '%s\n' '{"id":2,"result":{"answer":42}}'
)");
    const RpcHandshake rpc{"hello", [](const Json& json, const std::wstring&) -> std::optional<std::string> {
                               if (json["ok"].flag()) return "query";
                               return {};
                           }};
    auto answer =
        runHiddenProcess(cli, ProcessMode::Usage, fixture.root, {}, L"", {}, steadyMillis() + 5000, &rpc);
    require(answer && Json::parse(answer.output)["answer"].number() == 42,
            "exchange RPC lines and skip notifications");
    script("read -r first\necho bad-json\n");
    require(
        runHiddenProcess(cli, ProcessMode::Usage, fixture.root, {}, L"", {}, steadyMillis() + 5000, &rpc).status ==
            ProcessStatus::InvalidData,
        "a clean exit with no complete RPC result is malformed");
    script("echo secret-output\nexit 7\n");
    const auto crashed = runHiddenProcess(cli, ProcessMode::Usage, fixture.root, {}, L"", {});
    require(crashed.status == ProcessStatus::Failed && crashed.output.empty(), "discard failed process output");

    script("(/bin/sleep 1; echo escaped > child-finished) &\necho yes > ready\nwait\n");
    CancelSource cancel;
    auto result = std::async(std::launch::async, [&] {
        return runHiddenProcess(cli, ProcessMode::Usage, fixture.root, {}, L"", cancel.token(),
                                steadyMillis() + 5000);
    });
    const auto until = steadyMillis() + 3000;
    const auto ready = joinPath(fixture.root, L"ready");
    while (!fileExists(ready) && steadyMillis() < until)
        CancelToken{}.wait(10);
    cancel.requestStop();
    require(fileExists(ready) && result.get().status == ProcessStatus::Cancelled && cancel.token().wait(1000),
            "interrupt running process");
    script("exec /bin/sleep 3\n");
    const auto start = steadyMillis();
    require(runHiddenProcess(cli, ProcessMode::Usage, fixture.root, {}, L"", {}, start + 100).status ==
                    ProcessStatus::Timeout &&
                steadyMillis() - start < 2000,
            "enforce subprocess deadline");
    CancelToken{}.wait(1050);
    require(!fileExists(joinPath(fixture.root, L"child-finished")), "stop cancelled subprocess descendants");
}
} // namespace

void macPlatformTests() {
    Fixture fixture;
    filesAndFlags(fixture);
    childProcesses(fixture);
}
} // namespace qg::test
