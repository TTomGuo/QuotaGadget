#include "core/Types.h"
#include "platform/FileSystem.h"
#include "ui/Layout.h"
#include "platform/Process.h"
#ifdef _WIN32
#include "platform/Handles.h"
#include "providers/ProviderCommon.h"
#include "ui/Workers.h"
#include <sddl.h>
#include <winioctl.h>
#endif
#include <algorithm>
#include <bit>
#include <cmath>
#include "FileFixture.h"
#include <future>
#include <stdexcept>

namespace qg::test {
namespace {
struct Fixture : FileFixture {
    fs::path profile = root / L"profiles" / L"0123456789abcdef0123456789abcdef";
    std::wstring config = (root / L"accounts.json").wstring();
};

void makeJunction(const fs::path& link, const fs::path& target) {
#ifdef _WIN32
    // Mount-point records contain a native target followed by an empty display name.
    struct MountPoint {
        DWORD tag;
        USHORT length, reserved, substituteOffset, substituteLength, printOffset, printLength;
        wchar_t path[1024];
    } record{};

    const auto native = L"\\??\\" + target.native();
    require(native.size() + 2 <= std::size(record.path), "junction target fits fixture");
    record.tag = IO_REPARSE_TAG_MOUNT_POINT;
    record.substituteLength = static_cast<USHORT>(native.size() * sizeof(wchar_t));
    record.printOffset = static_cast<USHORT>(record.substituteLength + sizeof(wchar_t));
    record.length = static_cast<USHORT>(8 + record.printOffset + sizeof(wchar_t));
    std::copy(native.begin(), native.end(), record.path);
    require(fs::create_directory(link), "create junction directory");
    KernelHandle dir(CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    require(dir.value != INVALID_HANDLE_VALUE, "open junction directory");
    DWORD returned{};
    require(DeviceIoControl(dir.value, FSCTL_SET_REPARSE_POINT, &record, 8u + record.length, nullptr, 0, &returned,
                            nullptr) != FALSE,
            "set junction reparse point");
#else
    fs::create_directory_symlink(target, link);
#endif
}

void pathContracts() {
#ifdef _WIN32
    constexpr auto directory = LR"(C:\fixture\資料)";
    constexpr auto expected = LR"(C:\fixture\資料\音🎵.曲)";
    for (auto root : {LR"(C:\)", LR"(\\server\share)"}) {
        const std::wstring folder = joinPath(root, L"folder");
        const auto leaf = joinPath(folder, L"entry");
        require(parentPath(leaf) == folder && parentPath(folder) == root && pathRoot(leaf) == root &&
                    parentPath(root) == root && fileName(root).empty(),
                "Drive and UNC ancestry stop at their roots");
    }
    require(parentPath(LR"(\\server\share\)") == LR"(\\server\share)" && fileName(LR"(\\server\share\)").empty(),
            "A trailing separator at a UNC share cannot expose the server as parent");
    for (auto path : {L"", L"relative", L"C:relative", LR"(\relative)", LR"(1:\folder)", LR"(\\server)",
                      LR"(\\server\)", LR"(\\server\\folder)", LR"(\\server\.\folder)", LR"(\\server\..\folder)",
                      LR"(\\?\C:\folder)", LR"(\\?\UNC\server\share)", LR"(\\.\pipe\name)"})
        require(pathRoot(path).empty(), "Only absolute drive and UNC share paths have a root");
    require(parentPath(LR"(C:\profiles/mixed)") == LR"(C:\profiles)" &&
                fileName(LR"(\\server\share/folder\entry)") == L"entry" &&
                pathRoot(LR"(\\server\share/folder)") == LR"(\\server\share)",
            "Windows paths accept both separators");
    for (auto child : {LR"(\entry)", L"/entry"})
        require(joinPath(LR"(C:\profiles)", child) == LR"(C:\profiles\entry)",
                "A child with one leading separator stays under its parent");
    for (auto child : {L"D:/absolute/entry", LR"(\\server\share\entry)"})
        require(joinPath(LR"(C:\profiles)", child) == child, "A fully qualified child replaces the parent");
#else
    constexpr auto directory = L"/fixture/資料";
    constexpr auto expected = L"/fixture/資料/音🎵.曲";
    require(parentPath(L"/profiles") == L"/" && parentPath(L"/") == L"/" && fileName(L"/").empty() &&
                joinPath(L"/profiles", L"/tmp") == L"/tmp",
            "Absolute POSIX children and parents retain their root");
#endif
    const auto path = joinPath(directory, L"音🎵.曲");
    require(path == expected && parentPath(path) == directory && fileName(path) == L"音🎵.曲" &&
                fileExtension(path) == L".曲",
            "Join, parent, filename and extension preserve Unicode");
    require(fileExtension(joinPath(directory, L".codex")).empty() &&
                fileExtension(joinPath(directory, L".credentials.json")) == L".json" &&
                fileExtension(L"..").empty(),
            "A dotfile extension starts at a subsequent dot");
}

#ifdef _WIN32
WorkerQueue::Job* receiveWorkerMessage(HWND window) {
    const auto deadline = steadyMillis() + 5000;
    for (;;) {
        MSG message{};
        if (PeekMessageW(&message, window, WorkerQueue::finishedMessage, WorkerQueue::finishedMessage, PM_REMOVE))
            return reinterpret_cast<WorkerQueue::Job*>(message.lParam);
        const auto now = steadyMillis();
        if (now >= deadline) throw std::runtime_error("Timed out waiting for typed worker");
        MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(deadline - now), QS_POSTMESSAGE);
    }
}

#endif
} // namespace

void rpcFraming() {
    RpcHandshake rpc{"hello", [](const Json&, const std::wstring&) { return "request"; }};
    int sent = 0;
    const auto send = [&](std::string line) {
        ++sent;
        return line == "request";
    };
    ProcessOutput output{ProcessMode::Usage, &rpc};
    const auto consume = [&](std::string_view chunk) { return output.consume(chunk, {}, send); };
    require(consume("not JSON\n{\"id\":2,\"result\":{}}\n{\"id\":1,") && output.expected == 1 && !output.result &&
                !sent && output.bytes == "{\"id\":1,",
            "retain only incomplete RPC line");
    require(consume("\"result\":{}}\n{\"id\":1,\"result\":{}}\n{\"id\":2,\"method\":\"notice\"}\n") &&
                output.expected == 2 && !output.result && sent == 1,
            "duplicate initialize cannot dispatch twice");
    require(consume("{\"id\":2,\"result\":{\"ok\":true}}\n") && output.result == R"({"ok":true})" && sent == 1,
            "only matching RPC result completes the request");
    constexpr std::string_view wire = "{\"id\":1,\"result\":{}}\r\n{\"id\":2,\"result\":{\"name\":\"音🎵\"}}\n";
    for (size_t split = 0; split < wire.size(); ++split) {
        output = {ProcessMode::Usage, &rpc};
        sent = 0;
        require(consume(wire.substr(0, split)) && !output.result && consume(wire.substr(split)) &&
                    output.result == R"({"name":"音🎵"})" && sent == 1,
                "every split of a two-reply UTF-8 stream delivers the same result");
    }
    const std::string limit(4u * 1024 * 1024, 'x');
    output = {ProcessMode::Usage, nullptr};
    require(consume(limit) && !consume("x") && output.bytes == limit, "pending stdout is capped before appending");
    output = {ProcessMode::Login, nullptr};
    require(consume(limit) && consume("x") && output.bytes.empty(), "login stdout is drained without retention");
    output = {ProcessMode::Usage, &rpc};
    require(consume(limit) && !consume("\n"), "an unfinished RPC line must obey the same pending byte cap");
    const auto maxLineBody = std::string_view(limit).substr(0, limit.size() - 1);
    for (bool coalesced : {false, true}) {
        output = {ProcessMode::Usage, &rpc};
        sent = 0;
        require(consume(maxLineBody) && (coalesced ? consume("\nx") : consume("\n") && consume("x")) &&
                    output.bytes == "x" && consume("\n") && consume(wire) && sent == 1 && output.result,
                "a 4 MiB line including LF accepts the next byte in either pipe read");
        output = {ProcessMode::Usage, &rpc};
        require(consume(maxLineBody) && !(coalesced ? consume("x\n") : consume("x") && consume("\n")),
                "one extra byte before LF exceeds the line cap for both read splits");
    }
    output = {ProcessMode::Usage, nullptr};
    require(consume(maxLineBody) && !consume("\nx"), "a newline cannot reset the non-RPC output cap");
    const auto answer = std::string(R"({"text":")") + std::string(16384, 'x') + R"("})";
    const auto replies = "{\"id\":1,\"result\":{}}\n{\"id\":2,\"result\":" + answer + "}\n";
    auto pending = std::string_view(replies);
    output = {ProcessMode::Usage, &rpc};
    sent = 0;
    for (size_t length : {1u, 8192u, 31u, 8192u}) {
        require(consume(pending.substr(0, length)) && !output.result,
                "uneven pipe reads preserve a partial reply");
        pending.remove_prefix(length);
    }
    require(consume(pending) && output.result == answer && sent == 1 && output.bytes.empty(),
            "a growing RPC line keeps the exact result across short and full pipe reads");
    output = {ProcessMode::Usage, &rpc};
    sent = 0;
    require(!consume("{\"id\":1,\"error\":{},\"result\":{}}\n") && !sent && !output.result &&
                output.failure == ProcessStatus::Failed,
            "a matching RPC error cannot authorize a follow-up");
    output = {ProcessMode::Usage, &rpc};
    require(consume("malformed\n") && output.finish(true).status == ProcessStatus::InvalidData &&
                output.finish(false).status == ProcessStatus::Failed,
            "incomplete RPC on a clean exit differs from a process failure");
    require(!consume("{\"id\":1,\"result\":[]}\n") && output.failure == ProcessStatus::InvalidData && !sent,
            "a malformed RPC result never authorizes a follow-up");

    for (auto length : {RpcHandshake::lineCapacity - 1, RpcHandshake::lineCapacity}) {
        rpc.next = [length](const Json&, const std::wstring&) { return std::string(length, 'x'); };
        output = {ProcessMode::Usage, &rpc};
        sent = 0;
        const bool ok = output.consume(wire, {}, [&](const std::string& request) {
            ++sent;
            return request.size() == length;
        });
        const bool fits = length < RpcHandshake::lineCapacity;
        require(ok == fits && sent == int(fits) && output.result.has_value() == fits,
                "a follow-up must leave room for the newline before any bytes are sent");
    }
}

void jsonRoundTrip() {
    auto doc = Json::parse(R"({"values":[null,true,false,-7.50e+21,"\u0000\n\uD83D\uDCAB"],"a":[]})");
    auto encoded = doc.dump();
    require(doc["values"].items()[4].value == std::string("\0\n\xf0\x9f\x92\xab", 6), "JSON escape decoding");
    require(doc["values"].items()[3].value == "-7.50e+21", "unknown number precision");
    require(Json::parse(encoded).dump() == encoded, "DOM round trip");
    constexpr auto members = R"({"a":false,"a":true,"b":null,"c":[{"d":"text"}]})";
    const auto parsed = Json::parse(members);
    require(parsed.dump() == members && parsed["a"].flag() && parsed.contains("b") &&
                parsed["c"].items().size() == 1 && parsed["c"].items()[0]["d"].text() == "text",
            "retain member names, duplicates and lookup order");
    for (const auto key : {"a", "b", "c", "missing"}) {
        auto reference = parsed;
        reference.set(key, parsed["c"]);
        require(parsed.replacing(key, parsed["c"]).dump() == reference.dump() && parsed.dump() == members,
                "replacing preserves order and earlier duplicate keys without mutating its source");
    }
    rejects([&] { parsed["c"].replacing("a", {}); }, "cannot replace an object member on an array");
    for (const auto& [value, spelling] : {std::pair{0., "0"},
                                          {-0., "-0"},
                                          {-1., "-1"},
                                          {1.25, "1.25"},
                                          {1e16, "10000000000000000"},
                                          {std::nextafter(1e17, 0.), "99999999999999984"},
                                          {-1e17, "-1e+17"}})
        require(Json::num(value).dump() == spelling, "fixed and exponential numeric wire spelling");
}

void invalidJson() {
    constexpr auto file = "\xef\xbb\xbf{\"key\":[{}]}";
    require(Json::parseFileBytes(file)["key"].items().size() == 1, "file-backed JSON accepts the UTF-8 BOM");
    rejects([&] { Json::parse(file); }, "wire JSON must not accept file-only prefixes");
    for (auto* bad : {"01", "1.", "-.5", "1E", "null true", "nul", "falsex", "truE", "[1,]", "{\"a\":1,}",
                      "\"\\udc00\"", "\"\\ud800!\"", "\"\xc0\x80\"", "\"\xed\xa0\x80\""})
        rejects([&] { Json::parse(bad); }, "accepted malformed JSON");
    for (int depth : {127, 128, 129}) {
        const auto nested = std::string(depth, '[') + "null" + std::string(depth, ']');
        if (depth > 128)
            rejects([&] { Json::parse(nested); }, "depth limit");
        else
            require(Json::parse(nested).dump() == nested, "valid JSON nesting through depth 128");
    }
    // The ASCII fast path must stop before a control, delimiter or truncated UTF-8 scalar.
    const std::string prefix(256, 'a');
    for (int byte = 0; byte < 256; ++byte) {
        const auto payload = prefix + static_cast<char>(byte);
        const auto wire = "\"" + payload + "\\n\"";
        if (byte == '\\')
            require(Json::parse(wire).value == payload + 'n', "escaped backslash followed by n");
        else if (byte < 32 || byte == '"' || byte >= 128)
            rejects([&] { Json::parse(wire); }, "unescaped delimiter, control or truncated scalar");
        else
            require(Json::parse(wire).value == payload + '\n', "ASCII span adjacent to escape");
    }
    for (unsigned code : {0u, 127u, 128u, 2047u, 2048u, 0xd7ffu, 0xe000u, 0xffffu, 0x10000u, 0x10ffffu}) {
        std::string text = prefix;
        appendUtf8Scalar(text, code);
        text += "\"\\\n";
        require(Json::parse(Json::str(text).dump()).value == text && wideToUtf8(utf8ToWide(text)) == text,
                "UTF-8 scalar boundaries round-trip through JSON and native text");
    }
}

void configRoundTrip() {
    Fixture files;
    Json legacy = Json::parse(
        R"({"accounts":[],"autoUpdateClis":true,"lastCliUpdateUtc":"2030-01-12T05:12:01Z","left":-28.25,"future":{"x":[0,1e900,"🎵"]}})");
#ifdef _WIN32
    constexpr auto startup = "startWithWindows", foreignStartup = "launchAtLogin";
#else
    constexpr auto startup = "launchAtLogin", foreignStartup = "startWithWindows";
#endif
    legacy.setFlag(startup, true);
    legacy.setString(foreignStartup, "untouched");
    Json accountRecord = Json::object();
    accountRecord.set("provider", Json::str("codex"));
    accountRecord.set("profileDir", Json::str(wideToUtf8(files.profile.wstring())));
    accountRecord.set("futureId", Json::str("keep"));
    Json accounts = Json::array();
    accounts.push(accountRecord);
    accounts.push(Json::parse(R"({"provider":"antigravity","profileDir":""})"));
    legacy.set("accounts", std::move(accounts));
    writeFileAtomic(files.config, legacy.dump());
    AppConfig settings = loadConfigFile(files.config);
    require(settings.launchAtStartup, "read this platform's startup preference");
    settings.launchAtStartup = false;
    require(settings.theme == "auto" && settings.alwaysOnTop && !settings.hidden && settings.left == -28.25 &&
                !settings.top,
            "legacy defaults");
    std::reverse(settings.rows.begin(), settings.rows.end());
    settings.theme = "light";
    settings.style = DisplayStyle::Compact;
    saveConfigFile(files.config, settings);
    auto saved = Json::parse(readFileBytes(files.config));
    require(!saved[startup].flag(true) && saved[foreignStartup].text() == "untouched",
            "persist startup preference while preserving the other platform's key");
    require(saved["future"].dump() == legacy["future"].dump() && saved["autoUpdateClis"].flag() &&
                saved["lastCliUpdateUtc"].value == legacy["lastCliUpdateUtc"].value,
            "preserve unknown settings");
    require(saved["accounts"].items()[1]["futureId"].text() == "keep" &&
                loadConfigFile(files.config).rows[0].account.provider == ProviderKind::Antigravity,
            "nested data follows reordered account");
    require(loadConfigFile(files.config).isCompact() && loadConfigFile(files.config).theme == "light",
            "saved view preferences");
    for (auto theme : {"auto", "dark", "light", "unknown"}) {
        saved.set("theme", Json::str(theme));
        writeFileAtomic(files.config, saved.dump());
        const auto config = loadConfigFile(files.config);
        require(config.theme == (std::string_view(theme) == "unknown" ? "auto" : theme),
                "persist and normalize theme choices");
    }
}

void opacityPreference() {
    require(parseConfigJson("{}").opacity == 88, "legacy configs default to 88% opacity");

    struct Example {
        const char* value;
        int expected;
    };

    for (const auto& [value, expected] :
         {Example{"0", 0}, Example{"50", 50}, Example{"88", 88}, Example{"100", 100}, Example{"-10", 0},
          Example{"150", 100}, Example{"49.5", 50}, Example{"49.49", 49}, Example{"1e50", 100},
          Example{"1e900", 88}, Example{"null", 88}, Example{R"("50")", 88}}) {
        const auto config = parseConfigJson(std::string(R"({"future":7,"opacity":)") + value + "}");
        require(config.opacity == expected, "read rounded, bounded numeric opacity");
        const auto saved = serializeConfigJson(config);
        require(saved["opacity"].number(-1) == expected && saved["future"].number() == 7 &&
                    parseConfigJson(saved.dump()).opacity == expected,
                "round-trip opacity and unknown settings");
    }
}

void compactCompatibility() {
    Fixture files;

    struct Example {
        const char* document;
        bool compact;
    };

    for (const auto& example :
         {Example{R"({})", false}, Example{R"({"collapsed":true})", true},
          Example{R"({"skin":"card","collapsed":true})", true},
          Example{R"({"skin":"radial","collapsed":true})", true},
          Example{R"({"skin":"radial","collapsed":false})", false}, Example{R"({"skin":"radial"})", false},
          Example{R"({"skin":null,"collapsed":true})", true},
          Example{R"({"skin":{"future":["keep"]},"collapsed":"true"})", false}}) {
        auto fixture = Json::parse(example.document);
        fixture.set("future", Json::parse(R"({"layout":["keep",42]})"));
        fixture.set("accounts", Json::parse(R"([{"provider":"antigravity","profileDir":"","futureId":"keep"}])"));
        writeFileAtomic(files.config, fixture.dump());
        AppConfig settings = loadConfigFile(files.config);
        require(settings.isCompact() == example.compact && settings.rows.size() == 1 &&
                    settings.rows.front().account.provider == ProviderKind::Antigravity,
                "load the mode and account independently of the legacy skin value");
        saveConfigFile(files.config, settings);
        const auto saved = Json::parse(readFileBytes(files.config));
        require(saved["collapsed"].kind == Json::Boolean && saved["collapsed"].flag() == example.compact,
                "save the compact preference as a collapsed boolean");
        const auto hasLegacyKey = [](const Json& json) { return json.contains("skin"); };
        require(hasLegacyKey(saved) == hasLegacyKey(fixture) && saved["skin"].dump() == fixture["skin"].dump() &&
                    saved["future"].dump() == fixture["future"].dump() &&
                    saved["accounts"].dump() == fixture["accounts"].dump(),
                "mode save preserves accounts and unknown fields without creating a legacy key");
        require(loadConfigFile(files.config).isCompact() == example.compact, "reload the saved mode");
    }
    const auto taskbarOnly = parseConfigJson(R"({"taskbar":true,"collapsed":true,"taskbarOffset":142.5})");
    require(taskbarOnly.isDocked() && !taskbarOnly.isCompact() && taskbarOnly.style == DisplayStyle::Taskbar &&
                taskbarOnly.taskbarOffset == 142.5,
            "taskbar display style takes precedence, stays mutually exclusive with compact, and loads offset");
    const auto savedTaskbar = serializeConfigJson(taskbarOnly);
    require(savedTaskbar["taskbar"].flag() && !savedTaskbar["collapsed"].flag() &&
                savedTaskbar["taskbarOffset"].number() == 142.5,
            "taskbar style and offset serialize cleanly without compact");
    auto reloadedTaskbar = parseConfigJson(savedTaskbar.dump());
    require(reloadedTaskbar.style == DisplayStyle::Taskbar && reloadedTaskbar.taskbarOffset == 142.5,
            "taskbar style and offset round-trip");
    reloadedTaskbar.setDisplayStyle(DisplayStyle::Normal);
    const auto savedNormal = serializeConfigJson(reloadedTaskbar);
    require(!savedNormal["taskbar"].flag() && !savedNormal["collapsed"].flag() &&
                parseConfigJson(savedNormal.dump()).style == DisplayStyle::Normal,
            "switching back to normal persists taskbar=false");
}

void legacyClaudeProfiles() {
    Fixture files;
    const auto local = defaultProfileDir(ProviderKind::Claude);
    auto accounts = Json::parse(R"([{"Provider":"Claude","ProfileDir":"","futureId":7},
        {"provider":"antigravity","profileDir":""},{"provider":"claude","profileDir":""}])");
    auto entries = accounts.items();
    entries[0].setString("ProfileDir", wideToUtf8(files.profile.wstring()));
    entries[2].setString("profileDir", wideToUtf8(local));
    accounts.push(entries[0]);
    auto legacy = Json::object();
    legacy.set("accounts", accounts);
    writeFileAtomic(files.config, legacy.dump());
    auto config = loadConfigFile(files.config);
    require(config.rows.size() == 2 && config.rows.front().account == AccountSpec{ProviderKind::Claude, local} &&
                config.rows.back().account.provider == ProviderKind::Antigravity,
            "legacy Claude profiles collapse to the desktop account in their first slot");
    saveConfigFile(files.config, config);
    const auto saved = Json::parse(readFileBytes(files.config));
    require(saved["accounts"].items().size() == 2 && saved["accounts"].items()[0]["futureId"].number() == 7 &&
                saved["accounts"].items()[0]["profileDir"].text() == wideToUtf8(local) &&
                loadConfigFile(files.config).rows.size() == 2,
            "Claude migration survives settings save and reload");
    accounts.items()[2].setString("profileDir", wideToUtf8((files.root / L"outside").wstring()));
    legacy.set("accounts", accounts);
    writeFileAtomic(files.config, legacy.dump());
    rejects([&] { loadConfigFile(files.config); }, "migration validates even discarded Claude profiles");
}

void invalidProfile() {
    Fixture files;
    require(ownedProfilePath(files.root.wstring(), files.profile.wstring()), "fresh owned profile");
    require(
        !ownedProfilePath(files.root.wstring(), (files.root / L"unrelated" / files.profile.filename()).wstring()),
        "reject external directory");
    require(!ownedProfilePath(files.root.wstring(), (files.root / L"profiles" / L"default").wstring()),
            "reject non-GUID directory");
    auto dir = files.root / L"profiles";
    fs::create_directory(dir);
    auto external = files.root / L"external";
    fs::create_directory(external);
    {
        makeJunction(files.profile, external);

        struct JunctionCleanup {
            const fs::path& link;

            ~JunctionCleanup() {
                std::error_code ignored;
                fs::remove(link, ignored);
            }
        } junction{files.profile};

        require(fs::equivalent(files.profile, external), "fixture junction resolves to its synthetic target");
        require(!ownedProfilePath(files.root.wstring(), files.profile.wstring()) &&
                    !isSafeIsolatedPath((files.profile / L"auth.json").wstring()),
                "refuse linked ancestor");
        Json accountRecord = Json::object();
        accountRecord.set("provider", Json::str("codex"));
        accountRecord.set("profileDir", Json::str(wideToUtf8(files.profile.wstring())));
        Json accounts = Json::array();
        accounts.push(std::move(accountRecord));
        Json config = Json::object();
        config.set("accounts", std::move(accounts));
        writeFileAtomic(files.config, config.dump());
        rejects([&] { loadConfigFile(files.config); }, "reject reparse-point account in config");
    }
    writeFileAtomic(files.config, R"({"accounts":[{"provider":"antigravity","profileDir":"unexpected"}]})");
    rejects([&] { loadConfigFile(files.config); }, "refuse malformed local provider path");
    writeFileAtomic(
        files.config,
        R"({"accounts":[{"provider":"antigravity","profileDir":""},{"provider":"antigravity","profileDir":""}]})");
    rejects([&] { loadConfigFile(files.config); }, "reject duplicate local provider");
}

void cacheCompatibility() {
    Fixture files;
    auto path = (files.root / L"cache.json").wstring();
    AppConfig settings;
    settings.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
    writeFileAtomic(
        path,
        R"([{"Account":{"Provider":2,"ProfileDir":""},"Windows":[{"Name":"Gemini Week","UsedPercent":40.5,"ResetsAt":"2030-01-02T01:00:00.1234567+01:00"}],"Tier":"Ultra","Email":"demo@example.com","FetchedAt":"2030-01-01T00:00:00Z","Resets":{"Count":1,"Expiries":["2030-01-21T00:00:00Z"]}}])");
    loadCacheFile(path, settings);
    const auto& quota = settings.rows[0].quota;
    require(quota.tier == "Ultra" && quota.fetchedEpoch == 1893456000 && quota.windows.size() == 1 &&
                quota.windows[0].resetEpoch == 1893542400 && quota.resetExpiries.size() == 1 &&
                quota.savedResets == 1,
            "read legacy cache");
    require(!isQuotaStale(quota, quota.fetchedEpoch + 900) && isQuotaStale(quota, quota.fetchedEpoch + 901),
            "fifteen minute freshness");
    auto extreme = quota;
    extreme.fetchedEpoch = INT64_MIN;
    require(isQuotaStale(extreme, INT64_MAX) && !isQuotaStale(extreme, INT64_MIN + 900) &&
                isQuotaStale(extreme, INT64_MIN + 901),
            "sample ages span the signed clock endpoints without wrapping");
    extreme.fetchedEpoch = INT64_MAX;
    require(!isQuotaStale(extreme, INT64_MIN), "a future sample has zero elapsed time");
    settings.rows[0].quota.error = "Authorization: Bearer secret-access Cookie: secret-cookie <html>raw</html>";
    settings.rows[0].quota.codexAccountId = "secret-id";
    saveCacheFile(path, settings);
    const auto bytes = readFileBytes(path);
    require(bytes.find("secret-") == bytes.npos && bytes.find("Authorization") == bytes.npos &&
                bytes.find("<html>") == bytes.npos,
            "transient errors and live IDs never enter the cache");
    auto written = Json::parse(readFileBytes(path));
    require(written.items()[0]["Account"]["Provider"].number(-1) == 2 &&
                written.items()[0]["Account"]["ProfileDir"].kind == Json::String,
            "legacy cache write shape");
    const auto& entry = written.items()[0];
    require(entry["Tier"].text() == "Ultra" && entry["Email"].text() == "demo@example.com" &&
                entry["FetchedAt"].text() == "2030-01-01T00:00:00Z" &&
                entry["Windows"].items()[0]["UsedPercent"].number() == 40.5 &&
                entry["Windows"].items()[0]["ResetsAt"].text() == "2030-01-02T00:00:00Z" &&
                entry["Resets"]["Count"].number() == 1 &&
                entry["Resets"]["Expiries"].items()[0].text() == "2030-01-21T00:00:00Z",
            "legacy cache value round trip");
    written.items()[0].set("Account", Json::parse(R"({"provider":"antigravity","profileDir":""})"));
    writeFileAtomic(path, written.dump());
    settings.rows[0].quota = {};
    loadCacheFile(path, settings);
    require(settings.rows[0].quota.email == "demo@example.com", "read camel-case cache account");
    auto& metadata = settings.rows[0].quota;
    metadata.email = "next=alias+work@example.test";
    metadata.tier = "Plan Basic FIXTURE_ONLY";
    metadata.windows.emplace_back("Spare Bearer FIXTURE_ONLY 5h", 20, 0);
    saveCacheFile(path, settings);
    const auto sanitized = readFileBytes(path);
    require(sanitized.find("FIXTURE_ONLY") == sanitized.npos &&
                sanitized.find("next=alias+work@example.test") != sanitized.npos &&
                formatTraySummary(settings.rows).find(L"FIXTURE_ONLY") == std::wstring::npos,
            "cache and tray independently reject unsafe labels without removing aliases");
    auto poisoned = Json::parse(sanitized);
    auto& record = poisoned.items()[0];
    record.setString("Tier", "Spare bEaReR FIXTURE_ONLY");
    record.set("Windows", Json::parse(R"([{"Name":"Gemini Week","UsedPercent":40},
                                       {"Name":"Spare Basic FIXTURE_ONLY 5h","UsedPercent":50}])"));
    metadata = {};
    applyCacheJson(poisoned.dump(), settings);
    require(metadata.email == "next=alias+work@example.test" && metadata.tier.empty() &&
                metadata.windows.size() == 1 && metadata.windows.front().name == "Gemini Week" &&
                formatTraySummary(settings.rows).find(L"FIXTURE_ONLY") == std::wstring::npos,
            "unsafe legacy metadata never enters the visible snapshot");
    settings.rows.clear();
    saveCacheFile(path, settings);
    require(Json::parse(readFileBytes(path)).items().empty(), "evict deleted accounts");
}

namespace {
void persistenceFaults() {
    Fixture files;
    const auto cache = (files.root / "cache.json").wstring();
    AppConfig config;
    config.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
    auto& quota = config.rows.front().quota;
    quota.fetchedEpoch = 1893456000;
    quota.windows.emplace_back("Gemini Week", 42, 0);
    saveConfigFile(files.config, config);
    saveCacheFile(cache, config);
    const auto settingsBytes = readFileBytes(files.config), cacheBytes = readFileBytes(cache);
    files.write("accounts.json.bak", settingsBytes);
    files.write("cache.json.bak", cacheBytes);
    const auto checkBackups = [&] {
        require(readFileBytes(files.config + L".bak") == settingsBytes &&
                    readFileBytes(cache + L".bak") == cacheBytes,
                "failed operation changed a backup");
    };

    for (const auto& damage :
         {std::string{}, std::string("{bad}"), std::string("\0\xff\x80", 3), std::string("truncated")}) {
        const auto brokenSettings =
            damage == "truncated" ? settingsBytes.substr(0, settingsBytes.size() - 1) : damage;
        const auto brokenCache = damage == "truncated" ? cacheBytes.substr(0, cacheBytes.size() - 1) : damage;
        files.write("accounts.json", brokenSettings);
        files.write("cache.json", brokenCache);
        rejects([&] { loadConfigFile(files.config); }, "damaged settings silently accepted");
        loadCacheFile(cache, config);
        require(serializeCacheJson(config) == cacheBytes && readFileBytes(files.config) == brokenSettings &&
                    readFileBytes(cache) == brokenCache,
                "damaged input clobbered live state or changed on read");
        checkBackups();
    }

    // Restore explicitly. The loader never owns or rewrites a user's backup.
    files.write("accounts.json", readFileBytes(files.config + L".bak"));
    files.write("cache.json", readFileBytes(cache + L".bak"));
    auto restored = loadConfigFile(files.config);
    loadCacheFile(cache, restored);
    require(serializeCacheJson(restored) == cacheBytes, "reopen after recovery");
    config.opacity = 7;
    quota.windows.front().usedPercent = 88;

#ifdef _WIN32
    for (const auto& path : {files.config, cache}) {
        require(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY), "make destination read-only");
        for (int attempt = 0; attempt < 2; ++attempt) {
            rejects(
                [&] {
                    if (path == files.config)
                        saveConfigFile(path, config);
                    else
                        saveCacheFile(path, config);
                },
                "read-only publish must fail");
            require(config.original->dump() == settingsBytes && readFileBytes(files.config) == settingsBytes &&
                        readFileBytes(cache) == cacheBytes,
                    "failed save advanced a snapshot");
            checkBackups();
        }
        require(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL), "restore destination attributes");
    }
    require(std::distance(fs::directory_iterator(files.root), fs::directory_iterator{}) == 4,
            "failed save leaked a sibling");
#endif
    const auto directory = files.root / "blocked";
#ifdef _WIN32
    // A directory's read-only attribute does not prevent creation. Deny FILE_ADD_FILE on this fixture only.
    PSECURITY_DESCRIPTOR descriptor{};
    require(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(D;;0x2;;;WD)(A;;FA;;;OW)", SDDL_REVISION_1,
                                                                 &descriptor, nullptr),
            "create temporary directory permissions");
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const auto created = CreateDirectoryW(directory.c_str(), &attributes);
    LocalFree(descriptor);
    require(created, "create unwritable directory");
    Variable temp(L"TMP", directory);
    require(fs::equivalent(temporaryDirectory(), directory), "temporary path escaped the fixture");
#else
    files.write("blocked", "not a directory");
#endif
    rejects([&] { saveConfigFile((directory / "accounts.json").wstring(), config); }, "unwritable temp settings");
    rejects([&] { saveCacheFile((directory / "cache.json").wstring(), config); }, "unwritable temp cache");
    require(config.original->dump() == settingsBytes && readFileBytes(files.config) == settingsBytes &&
                readFileBytes(cache) == cacheBytes,
            "temporary failure changed prior state");
    saveConfigFile(files.config, config);
    saveCacheFile(cache, config);
    auto reopened = loadConfigFile(files.config);
    loadCacheFile(cache, reopened);
    require(reopened.opacity == 7 && serializeCacheJson(reopened) == serializeCacheJson(config),
            "retry did not publish both complete documents");
    checkBackups();
}
} // namespace

void atomicWrite() {
    persistenceFaults();
    Fixture files;
    writeFileAtomic(files.config, "previous");
    {
#ifdef _WIN32
        KernelHandle lock(CreateFileW(files.config.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
        require(lock.value != INVALID_HANDLE_VALUE, "fixture lock");
        rejects([&] { writeFileAtomic(files.config, "overwrite"); }, "replacement must honor sharing");
#else
        auto link = files.root / "linked.json";
        fs::create_symlink(files.config, link);
        rejects([&] { writeFileAtomic(link.wstring(), "overwrite"); }, "replacement must reject a symlink");
        fs::remove(link);
#endif
    }
    require(readFileBytes(files.config) == "previous", "failed replace kept old data");
    require(std::distance(fs::directory_iterator(files.root), fs::directory_iterator{}) == 1,
            "clean failed temporary");
    const std::string first(64000, 'a'), second(64000, 'b');
    for (int iteration = 0; iteration < 32; ++iteration) {
        std::promise<void> ready, start;
        auto workerReady = ready.get_future();
        auto startWriting = start.get_future();
        auto another = std::async(std::launch::async, [&] {
            ready.set_value();
            startWriting.wait();
            writeFileAtomic(files.config, first);
        });
        workerReady.wait();
        start.set_value();
        writeFileAtomic(files.config, second);
        another.get();
        const auto data = readFileBytes(files.config);
        require(data == first || data == second, "concurrent writes keep one complete result");
    }
    require(std::distance(fs::directory_iterator(files.root), fs::directory_iterator{}) == 1,
            "concurrent writes leave no temporary files");
}

void filesystemContracts() {
    Fixture files;
    const auto root = parentPath(files.config);
    const auto tree = joinPath(root, L"tree");
    const auto directory = joinPath(tree, L"資料🎵");
    const auto file = joinPath(directory, L"音.曲");
    createDirectories(tree);
    require(createNewDirectory(directory), "create a Unicode directory");
    writeFileAtomic(file, "123");
    require(directoryExists(directory) && !fileExists(directory) && fileExists(file) && !directoryExists(file) &&
                fileSize(file) == 3,
            "query Unicode file and directory paths");
    rejects([&] { fileSize(directory); }, "reject size of a directory");

    const auto nulSuffix = std::wstring(1, L'\0') + L"suffix";
    for (const auto& invalid :
         {std::wstring{}, file + nulSuffix, directory + nulSuffix, file + static_cast<wchar_t>(0xd800)}) {
        require(!fileExists(invalid) && !directoryExists(invalid), "reject invalid paths for queries");
        rejects([&] { fileSize(invalid); }, "reject invalid paths for size");
    }
#ifdef _WIN32
    for (const auto& invalid : {std::wstring(L"relative"), directory + nulSuffix}) {
        rejects([&] { createDirectories(invalid); }, "reject invalid directory tree paths");
        rejects([&] { createNewDirectory(invalid); }, "reject invalid new directory paths");
    }
#endif
    removeTemporaryTree(tree + nulSuffix);
    removeTemporaryTree(joinPath(joinPath(tree, L"."), L"資料🎵"));
    removeTemporaryTree(joinPath(joinPath(directory, L".."), L"資料🎵"));
    require(fileExists(file), "NUL and dot components cannot redirect cleanup");

    const auto target = joinPath(root, L"target");
    const auto sentinel = joinPath(target, L"keep");
    writeFileAtomic(sentinel, "retained");
    makeJunction(files.root / "tree" / "link", files.root / "target");
    removeTemporaryTree(joinPath(joinPath(tree, L"link"), L"keep"));
    removeTemporaryTree(tree);
    require(!directoryExists(tree) && readFileBytes(sentinel) == "retained",
            "cleanup removes the tree and its link without touching the linked target");
}

void isolatedOptions() {
    Fixture files;
    const auto parse = [](std::vector<std::wstring> args) {
        std::vector<wchar_t*> pointers;
        for (auto& arg : args)
            pointers.push_back(arg.data());
        return parseAppOptions(static_cast<int>(pointers.size()), pointers.data());
    };
    rejects([&] { parse({L"q", L"--isolated"}); }, "isolated startup requires a config path");
    rejects([&] { parse({L"q", L"--config", files.config}); }, "custom config requires isolated startup");
#ifdef _WIN32
    const auto options = parse({L"q", L"--config", files.config, L"--isolated", L"--no-tray"});
    require(options.isolated && options.noTray && options.config == files.config,
            "parse isolated config and tray flags");
    const auto cache = joinPath(parentPath(files.config), L"CACHE.JSON");
    rejects([&] { parse({L"q", L"--isolated", L"--config", cache}); }, "reject the isolated cache as a config");
#endif
}

void timestampsAndLabels() {
    require(formatIsoTimestamp(parseIsoTimestamp("2030-01-01T01:01:45.123+01:00")) == "2030-01-01T00:01:45Z",
            "offset timestamp");
    require(parseIsoTimestamp("2030-02-30T10:00:00Z") == 0 && parseIsoTimestamp("2030-02-01T10:00:00+2:00") == 0,
            "reject invalid time");
    AppConfig settings;
    AccountRow first{{ProviderKind::Codex, {}}, {}};
    first.quota.email = "Studio@example.com";
    settings.rows.push_back(first);
    require(shortAccountLabel(settings.rows, 0) == "Studio", "unique local-part label");
    AccountRow second{{ProviderKind::Claude, {}}, {}};
    second.quota.email = "studio@work.dev";
    settings.rows.push_back(second);
    require(shortAccountLabel(settings.rows, 0) == "Studio@example.com" &&
                shortAccountLabel(settings.rows, 1) == "studio@work.dev",
            "ambiguous local parts");
    settings.rows[1].account.provider = ProviderKind::Antigravity;
    settings.rows[1].quota.email = "studio@EXAMPLE.com";
    require(shortAccountLabel(settings.rows, 0) == "Studio" && shortAccountLabel(settings.rows, 1) == "studio",
            "the same address on two providers keeps its short label");
}

void themePreference() {
    AppConfig settings;
    require(settings.lightTheme(true) && !settings.lightTheme(false), "Auto follows app theme");
    settings.theme = "dark";
    require(!settings.lightTheme(true), "Dark overrides light system");
    settings.theme = "light";
    require(settings.lightTheme(false), "Light overrides dark system");
}

void coreContracts() {
    const std::string unicode = "A\xE6\x97\xA5\xF0\x9F\x8E\xB5";
    const auto wide = utf8ToWide(unicode);
    require(wideToUtf8(wide) == unicode && wide.size() == (sizeof(wchar_t) == 2 ? 4 : 3),
            "UTF-8 and UTF-16 supplementary round trip");
    try {
        utf8ToWide("\xed\xa0\x80");
        throw std::logic_error("Accepted UTF-8 encoded surrogate");
    } catch (const std::runtime_error&) {
    }
    try {
        wideToUtf8(std::wstring(1, static_cast<wchar_t>(0xd800)));
        throw std::logic_error("Accepted unpaired UTF-16 surrogate");
    } catch (const std::runtime_error&) {
    }
    pathContracts();
    const auto ids = parseConfigJson(R"({"accounts":[{"provider":0,"profileDir":"c"},
        {"Provider":1,"ProfileDir":"p"},{"provider":2,"profileDir":""}]})");
    const auto keyed = serializeConfigJson(ids);
    const auto& entries = keyed["accounts"].items();
    require(entries.size() == 3 && ids.rows[0].account.provider == ProviderKind::Codex &&
                ids.rows[1].account.provider == ProviderKind::Claude &&
                ids.rows[2].account.provider == ProviderKind::Antigravity &&
                entries[0]["provider"].stringView() == "codex" &&
                entries[1]["provider"].stringView() == "claude" &&
                entries[2]["provider"].stringView() == "antigravity",
            "Numeric cache IDs and legacy provider spellings map to stable modern keys");
    const auto raw =
        R"({"compact": true, "future": 123, "accounts": [{"provider":"antigravity","profileDir":"","extra":9}]})";
    auto config = parseConfigJson(raw);
    require(config.isCompact() && config.rows.size() == 1 && config.autoUpdateApp, "Compatibility fixture");
    config.style = DisplayStyle::Normal;
    const auto serialized = serializeConfigJson(config);
    require(!serialized["collapsed"].flag(true) && !serialized["compact"].flag(true) &&
                serialized["future"].number() == 123 &&
                serialized["accounts"].items().front()["extra"].number() == 9,
            "Mode and unknown fields persist");
    constexpr int64_t now = 200000;
    require(formatCountdown(now + 17280, now) == L"4h48m" && formatCountdown(now, now) == L"due" &&
                remainingPercent({"5h", 12.4, now}) == 88,
            "Quota countdown and remaining percentage");
    require(formatCountdown(INT64_MAX, INT64_MIN) == L"213503982334601d07h" &&
                formatCountdown(INT64_MAX, INT64_MAX - 59) == L"<1m" &&
                formatCountdown(INT64_MAX, INT64_MAX - 60) == L"1m",
            "countdowns use the entire unsigned duration between signed clock readings");

    Json number(Json::Number);
    for (auto token : {"12abc", "junk", "", "1e900", "1e-400", "inf", "nan"}) {
        number.value = token;
        require(number.number(42) == 42, "Invalid or out-of-range number returns the supplied fallback");
    }
    number.value = "-0.0";
    require(number.number(42) == 0.0 && std::signbit(number.number(42)), "Negative decimal zero retains its sign");

    const auto roundTrips = [](uint64_t bits) {
        const auto value = std::bit_cast<double>(bits);
        const auto parsed = Json::parse(Json::num(value).dump());
        return std::bit_cast<uint64_t>(parsed.number()) == bits;
    };
    require(roundTrips(0x8000000000000000) && roundTrips(1) && roundTrips(0x0010000000000000) &&
                roundTrips(0x7fefffffffffffff),
            "Signed zero and minimum and maximum finite binary64 values");
    uint64_t sample = 0x5e3ce5a814fbd39d;
    for (int i = 0; i < 2048;) {
        sample = sample * 6364136223846793005ULL + 1442695040888963407ULL;
        if (std::isfinite(std::bit_cast<double>(sample))) {
            require(roundTrips(sample), "Binary64 decimal round trip");
            ++i;
        }
    }
}

#ifdef _WIN32
void typedWorker() {
    const HWND window =
        CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    require(window != nullptr, "Worker message window");

    struct Cleanup {
        HWND window;

        ~Cleanup() { DestroyWindow(window); }
    } cleanup{window};

    WorkerQueue queue;
    const auto home = joinPath(temporaryDirectory(), L"quota-worker-" + randomPathId());
    const AccountSpec invalid{ProviderKind::Codex, joinPath(home, L"outside")};
    queue.start(window, FetchResult{invalid, home, false, false, {}});
    require(queue.fetching() && queue.fetching(invalid) && !queue.fetching({invalid.provider, home}) &&
                queue.mergeRefresh(invalid, true),
            "query and merge a refresh while queued");
    auto message = queue.finish(receiveWorkerMessage(window));
    auto* result = message ? std::get_if<FetchResult>(&*message) : nullptr;
    require(result && result->repeatManual && result->quota.error == "Invalid profile" && queue.empty() &&
                !queue.fetching(invalid),
            "Finished fetch result lands in typed variant");
    require(!queue.finish(nullptr), "Unknown completion is ignored");

    const auto failPost = [](HWND, UINT, WPARAM, LPARAM) -> BOOL { return FALSE; };
    const auto recover = [&]() -> WorkerResult {
        const auto deadline = steadyMillis() + 5000;
        while (steadyMillis() < deadline) {
            if (auto completed = queue.finishFailed()) return std::move(*completed);
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_TIMER);
        }
        throw std::runtime_error("Timed out recovering a failed worker post");
    };
    queue.start(window, FetchResult{invalid, home, false, false, {}}, failPost);
    const auto failed = std::get<FetchResult>(recover());
    require(failed.quota.error == "Invalid profile" && queue.empty() && !queue.mergeRefresh(invalid, true) &&
                !queue.finishFailed(),
            "A lost fetch completion hands off once and releases the account for another request");

    // Hold a live posted pointer through several failed handoffs. Thread exit alone cannot release it.
    queue.start(window, FetchResult{invalid, home, true, false, {}});
    auto* posted = receiveWorkerMessage(window);
    const std::vector<std::string> ids{"first", "second", "third"};
    for (const auto& id : ids)
        queue.start(window, ConsumeResetTask{{ProviderKind::Claude, {}}, {}, id}, failPost);
    std::vector<std::string> delivered;
    for (size_t i = 0; i < ids.size(); ++i)
        delivered.push_back(std::get<ConsumeResetTask>(recover()).expectedAccountId);
    require(std::ranges::is_permutation(delivered, ids) && !queue.finishFailed() && queue.fetching(invalid),
            "Persistent post failures hand off each result once without taking a posted fetch");
    message = queue.finish(posted);
    require(message && std::get<FetchResult>(*message).manual && queue.empty() && !queue.finishFailed() &&
                !KillTimer(window, WorkerQueue::drainTimer),
            "Only the posted message takes its result and the last job stops the drain timer");

    // Hold the sign-in gate so cancellation is tested while the task is pending.
    auto hold = providerGate(ProviderKind::Codex, {});
    require(hold.owns_lock(), "Hold the provider gate until the pending sign-in observes cancellation");
    queue.start(window, AddAccountResult{invalid, home, true, {}, false, false, {}});
    queue.cancelSignIn();
    message = queue.finish(receiveWorkerMessage(window));
    const auto* add = message ? std::get_if<AddAccountResult>(&*message) : nullptr;
    require(add && add->cancelled && !add->success && queue.empty(),
            "Cancelling a typed sign-in wakes its worker");
}

#endif

} // namespace qg::test
