#include "ProviderFixtures.h"
#include <chrono>
#include <thread>

namespace qg::test {
namespace {
struct OAuthFixture {
    int usage = 0, exchanges = 0, details = 0;
};
OAuthFixture oauth;
int64_t antigravityEpoch = 100000;
int64_t testEpoch() {
    return antigravityEpoch;
}

provider::Reply fakeOAuth(const wchar_t* host, const std::wstring& path, const std::wstring& headers,
                          const std::string& body, CancelToken) {
    const std::wstring_view domain = host;
    if (path == L"/oauth/token") {
        require(domain == L"auth.openai.com", "refresh transport host");
        require(Json::parse(body)["refresh_token"].text() == "fixture-refresh", "refresh uses profile token");
        require(++oauth.exchanges == 1, "at most one refresh exchange");
        return {
            200,
            Json::parse(
                R"({"access_token":"fixture-renewed","refresh_token":"fixture-replacement","expires_in":3600})")};
    }
    require(domain == L"chatgpt.com" && body.empty(),
          "usage transport host and method");
    if (path == L"/backend-api/wham/rate-limit-reset-credits") {
        require(++oauth.details == 1 && headers.find(L"Bearer fixture-renewed") != headers.npos,
              "credit detail uses renewed token");
        return {200, Json::parse(R"({"available_count":2,"credits":[
            {"status":"available","expires_at":"2030-02-01T00:00:00Z"},
            {"status":"consumed","expires_at":"2030-01-01T00:00:00Z"},
            {"status":"available","expires_at":"2030-01-03T00:00:00Z"},
            {"status":"available","expires_at":"invalid"}]})")};
    }
    require(path == L"/backend-api/wham/usage", "usage API path");
    if (++oauth.usage == 1) {
        require(headers.find(L"Bearer fixture-expired") != headers.npos, "initial usage uses existing token");
        return {401, {}};
    }
    require(oauth.usage == 2 && headers.find(L"Bearer fixture-renewed") != headers.npos, "retry uses renewed token");
    return {200, Json::parse(R"({"rate_limit":{"primary_window":{"used_percent":70}},
        "rate_limit_reset_credits":{"available_count":3}})")};
}
} // namespace
void oauthTests() {
    FileFixture t;
    Variable profile(L"USERPROFILE", t.root / L"user");
    constexpr auto filename = L"auth.json";
    constexpr auto auth = R"({"tokens":{"access_token":"fixture-expired","refresh_token":"fixture-refresh","account_id":"fixture-account"},"future":true})";
    const AccountSpec defaults{ProviderKind::Codex, defaultProfileDir(ProviderKind::Codex)};
    writeFileAtomic(joinPath(defaults.profileDir, filename), auth);
    oauth = {};
    const auto expired = provider::fetchOAuth(defaults, t.root, {}, fakeOAuth);
    require(expired.error == "Login expired — re-login" && oauth.usage == 1 && oauth.exchanges == 0 &&
              readFileBytes(joinPath(defaults.profileDir, filename)) == auth,
          "401 never refreshes or writes a default profile");
    const AccountSpec owned{ProviderKind::Codex, (t.root / L"profiles/00112233445566778899aabbccddeeff").native()};
    writeFileAtomic(joinPath(owned.profileDir, filename), auth);
    oauth = {};
    const auto quota = provider::fetchOAuth(owned, t.root, {}, fakeOAuth);
    const auto saved = Json::parse(readFileBytes(joinPath(owned.profileDir, filename)));
    require(quota.error.empty() && oauth.usage == 2 && oauth.exchanges == 1 && saved["future"].flag(),
          "401 refreshes, persists and retries once for an owned profile");
    require(saved["tokens"]["refresh_token"].text() == "fixture-replacement", "persist replacement refresh token");
    require(oauth.details == 1 && quota.savedResets == 2 &&
              quota.resetExpiries == std::vector<int64_t>{1893628800, 1896134400},
          "valid available Codex credit expiries are sorted");
    require(readFileBytes(joinPath(defaults.profileDir, filename)) == auth,
          "owned refresh leaves synthetic default profile byte-for-byte intact");
}
void desktopHistoryTests() {
    FileFixture t;
    Variable profile(L"USERPROFILE", t.root / L"user"), local(L"LOCALAPPDATA", t.root / L"local"),
        roaming(L"APPDATA", t.root / L"roaming"), searchPath(L"PATH", t.root / L"bin");
    AccountSpec defaults{ProviderKind::Claude, defaultProfileDir(ProviderKind::Claude)};
    const auto file = t.root / L"roaming/Claude/plan-usage-history.json";
    const auto packaged =
        t.root / L"local/Packages/Claude_fixture/LocalCache/Roaming/Claude/plan-usage-history.json";
    const auto migrated = t.root / L"local/Claude-Data/claude_fixture/plan-usage-history.json";
    const auto credential = joinPath(defaults.profileDir, L".credentials.json");
    writeFileAtomic(credential, "synthetic unreadable credential");
    struct Locked {
        HANDLE file;
        ~Locked() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
    } locked{CreateFileW(credential.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr)};
    require(locked.file != INVALID_HANDLE_VALUE, "lock synthetic Claude credentials against readers");
    require(!canImport(defaults) && addDefault(defaults, t.root).error == "Open Claude Desktop to add Claude.",
          "a CLI profile alone cannot add Claude Desktop");
    require(provider::fetchOAuth(defaults, t.root, {}, [](const wchar_t*, const std::wstring&, const std::wstring&,
                                                       const std::string&, CancelToken) -> provider::Reply {
              throw std::runtime_error("unexpected OAuth call for Claude");
          }).error == "Invalid profile", "Claude cannot use the OAuth transport");
    writeFileAtomic(t.root / L"user/.claude.json", R"({"oauthAccount":{"emailAddress":"fixture@example.test"}})");
    for (const auto& marker : {file.parent_path() / L"config.json", packaged.parent_path() / L"config.json",
                               migrated.parent_path() / L"config.json",
                               file.parent_path() / L"claude_desktop_config.json"}) {
        writeFileAtomic(marker, "{}");
        const auto added = addDefault(defaults, t.root);
        const auto empty = fetchQuota(defaults, t.root, false, {});
        require(provider::findProviderCli(ProviderKind::Claude).empty() && canImport(defaults) && added.success &&
                  added.account.profileDir == defaults.profileDir && empty.windows.empty() &&
                  empty.error == "Open Claude Desktop to refresh" && empty.email == "fixture@example.test",
              "Claude Desktop config alone supports discovery, add and refresh guidance");
        fs::remove(marker);
    }
    auto writeHistory = [](const fs::path& path, int version, int64_t ago, int weekly) {
        auto history = Json::parse(R"({"samples":[{"org":"fixture","u":{"fh":14}}]})");
        history.set("version", Json::num(version));
        auto entry = history["samples"].items().front();
        entry.set("t", Json::num(static_cast<double>((nowEpochSeconds() - ago) * 1000)));
        entry.set("u", Json::parse("{\"fh\":14,\"sd\":" + std::to_string(weekly) + "}"));
        auto samples = Json::array();
        samples.push(std::move(entry));
        history.set("samples", std::move(samples));
        writeFileAtomic(path, history.dump());
    };
    writeHistory(file, 1, 120, 20);
    require(fetchQuota(defaults, t.root, false, {}).windows.size() == 2,
          "Claude reads v1 roaming history");
    writeHistory(packaged, 2, 30, 30);
    auto q = fetchQuota(defaults, t.root, false, {});
    require(q.windows.size() == 2 && q.windows[0].name == "5h" && q.windows[0].usedPercent == 14 &&
              q.windows[1].name == "Week" && q.windows[1].usedPercent == 30, "newer packaged v2 history wins");
    writeHistory(migrated, 2, 10, 40);
    q = fetchQuota(defaults, t.root, false, {});
    require(q.windows.size() == 2 && q.windows[0].name == "5h" && q.windows[0].usedPercent == 14 &&
              q.windows[1].name == "Week" && q.windows[1].usedPercent == 40,
          "newer Claude-Data v2 history wins");
    writeHistory(file, 1, 7250, 20);
    writeHistory(packaged, 2, 7300, 30);
    writeHistory(migrated, 2, 7350, 40);
    q = fetchQuota(defaults, t.root, false, {});
    require(q.windows.empty() && q.error == "Open Claude Desktop to refresh",
          "desktop fallback shows stale guidance");
}
void antigravityTests() {
    FileFixture t;
    Variable profile(L"USERPROFILE", t.root), local(L"LOCALAPPDATA", t.root / L"local"),
        roaming(L"APPDATA", t.root / L"roaming"), searchPath(L"PATH", t.root / L"bin");
    fs::create_directory(t.root / L"bin");
    const AccountSpec desktop{ProviderKind::Antigravity, {}};
    require(!canImport(desktop) && addDefault(desktop, t.root).error == "Open Antigravity Desktop or install agy.",
          "missing Antigravity Desktop and CLI gives add guidance");
    for (const auto marker : {L"local/Programs/Antigravity/Antigravity.exe", L"roaming/Antigravity/app_storage.json",
                              L"local/Antigravity/app_storage.json", L".gemini/antigravity/antigravity_state.pbtxt"}) {
        writeFileAtomic(t.root / marker, "synthetic marker");
        require(canImport(desktop) && addDefault(desktop, t.root).success &&
                  fetchQuota(desktop, t.root, false, {}).error == "Open Antigravity Desktop to refresh",
              "closed Antigravity Desktop supports discovery and add before its daemon starts");
        fs::remove(t.root / marker);
    }
    daemonFetch(t.root);
    const auto hub = t.root / L".gemini/antigravity/daemon/hub_fixture.json";
    auto stopped = Json::parse(readFileBytes(hub));
    stopped.set("pid", Json::num(0));
    writeFileAtomic(hub, stopped.dump());
    require(canImport(desktop) && fetchQuota(desktop, t.root, false, {}).error == "Open Antigravity Desktop to refresh",
          "a stale registration permits import and refresh waits for a live daemon");
    fs::remove(hub);
    auto agy = t.root / L"bin/agy.cmd";
    writeFileAtomic(
        agy,
        "@echo off\r\nif \"%1\"==\"acp\" goto tier\r\n"
        "type \"%~dp0usage.json\"\r\nexit /b 0\r\n"
        ":tier\r\necho x>>\"%~dp0tier-count.txt\"\r\nif exist \"%~dp0offline\" exit /b 3\r\nset /p req=\r\n"
        "echo {\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}\r\nset /p req=\r\n"
        "echo "
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"_meta\":{\"antigravity\":{\"tier\":{\"id\":\"g1-ultra-tier\"}"
        "}}}}\r\n");
    const auto usagePath = t.root / L"bin/usage.json";
    writeFileAtomic(usagePath, R"({"status":"ERROR"})");
    require(!canImport(desktop), "an unauthenticated agy CLI does not permit import");
    auto usage = Json::parse(R"({"status":"SUCCESS","command":{"name":"usage","data":{"email":"fixture@example.test",
        "groups":[{"name":"Gemini Models","buckets":[{"window":"5h","remaining_fraction":0.8}]}]}}})");
    writeFileAtomic(usagePath, usage.dump());
    require(canImport(desktop), "signed-in CLI without Desktop permits import");
    const auto fallback = provider::fetchAntigravity(false, {}, testEpoch);
    require(fallback.windows.size() == 1 && fallback.windows[0].name == "Gemini 5h" && fallback.tier == "Ultra" &&
              fallback.email == "fixture@example.test",
          "daemon absent falls back to usage and ACP");
    const auto count = t.root / L"bin/tier-count.txt";
    auto first = readFileBytes(count);
    antigravityEpoch += 21599;
    require(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" && readFileBytes(count) == first,
          "background tier cache remains valid just before six hours");
    ++antigravityEpoch;
    require(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > first.size(),
          "background lookup refreshes after six hours");
    first = readFileBytes(count);
    writeFileAtomic(t.root / L"bin/offline", "1");
    require(provider::fetchAntigravity(true, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > first.size(),
          "manual lookup bypasses fresh cache and retains tier across failure");
    auto attempts = readFileBytes(count);
    fs::remove(t.root / L"bin/offline");
    require(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > attempts.size(),
          "next background lookup retries transient tier failure");
    attempts = readFileBytes(count);
    auto command = usage["command"], data = command["data"];
    data.setString("email", "");
    command.set("data", std::move(data));
    usage.set("command", std::move(command));
    writeFileAtomic(usagePath, usage.dump());
    require(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > attempts.size(),
          "unidentified CLI session fetches its own tier");
    writeFileAtomic(t.root / L"bin/offline", "1");
    require(provider::fetchAntigravity(false, {}, testEpoch).tier.empty(),
          "a subsequent anonymous account never inherits the previous session's tier");
}


void resetMenuFixture(const std::wstring&, const AccountSpec&);

void providerLoginTests() {
    FileFixture t;
    Variable profile(L"USERPROFILE", t.root), path(L"PATH", t.root / L"bin"), local(L"LOCALAPPDATA", t.root / L"local"),
        roaming(L"APPDATA", t.root / L"roaming"), codexHome(L"CODEX_HOME", t.root / L"unselected"),
        openAIKey(L"OPENAI_API_KEY", L"synthetic-key"), codexKey(L"CODEX_API_KEY", L"synthetic-key");
    fs::create_directory(t.root / L"bin");
    const auto fake = t.root / L"bin" / L"codex.cmd";
    writeFileAtomic(fake, "@echo off\r\nif /i \"%CD%\" neq \"%CODEX_HOME%\" exit /b 1\r\nif /i \"%1\" neq "
                          "\"login\" exit /b 2\r\necho ok>success.txt\r\n");
    AccountSpec a{ProviderKind::Codex, (t.root / L"profiles" / L"00112233445566778899aabbccddeeff").native()};
    require(login(a, t.root, {}) && fs::exists(joinPath(a.profileDir, L"success.txt")), "isolated Codex login home");
    require(!login({ProviderKind::Codex, (t.root / L".codex").native()}, t.root, {}), "refuse default login write");
    writeFileAtomic(joinPath(a.profileDir, L"auth.json"), R"({"tokens":{"account_id":"acct_fixture"}})");
    writeFileAtomic(
        fake, "@echo off\r\nif /i \"%CD%\" neq \"%CODEX_HOME%\" exit /b 1\r\n"
              "if defined OPENAI_API_KEY exit /b 1\r\nif defined CODEX_API_KEY exit /b 1\r\n"
              "set \"QG_FIXTURE_FILE_STORE=\"\r\n"
              "if \"%*\"==\"-c cli_auth_credentials_store=file app-server --listen stdio://\" set \"QG_FIXTURE_FILE_STORE=1\"\r\n"
              "if not defined QG_FIXTURE_FILE_STORE if \"%*\" neq \"app-server --listen stdio://\" exit /b 2\r\n"
              "\"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive "
              "-ExecutionPolicy Bypass -File \"%~dp0rpc-fixture.ps1\"\r\n");
    writeFileAtomic(t.root / L"bin/rpc-fixture.ps1",
                    R"ps($ErrorActionPreference = 'Stop'
$hello = [Console]::ReadLine() | ConvertFrom-Json
if ($hello.id -ne 1 -or $hello.method -ne 'initialize') { exit 3 }
if ([IO.File]::Exists('swap-on-initialize')) {
    [IO.File]::WriteAllText('auth.json', [IO.File]::ReadAllText('swap-on-initialize'))
}
[Console]::WriteLine('{"id":1,"result":{}}')
$ready = [Console]::ReadLine() | ConvertFrom-Json
$line = [Console]::ReadLine()
$request = $line | ConvertFrom-Json
if ($ready.method -ne 'initialized' -or $request.id -ne 2) { exit 4 }
if ($request.method -eq 'account/rateLimitResetCredit/consume') {
    if ($env:QG_FIXTURE_FILE_STORE -ne '1') { exit 6 }
    [IO.File]::AppendAllText('reset-calls', $line + [Environment]::NewLine)
    [Console]::WriteLine([IO.File]::ReadAllText('reset-reply'))
} elseif ($request.method -eq 'account/rateLimits/read') {
    if ($env:QG_FIXTURE_FILE_STORE) { exit 6 }
    if ([IO.File]::Exists('reset-calls')) {
        [Console]::WriteLine('{"id":2,"result":{"rateLimits":{"primary":{"usedPercent":0,"windowDurationMins":300}},"rateLimitResetCredits":{"availableCount":1},"accountId":"acct_fixture"}}')
    } else {
        [Console]::WriteLine('{"id":2,"result":{"rateLimits":{"primary":{"usedPercent":15,"windowDurationMins":300,"resetsAt":2000000000},"secondary":{"usedPercent":30,"windowDurationMins":10080},"planType":"pro"},"accountId":"acct_fixture"}}')
    }
} else { exit 5 }
)ps");
    const auto quota = provider::fetchCodexCli(a, t.root, {});
    require(quota && quota->windows.size() == 2 && quota->windows[0].name == "5h" &&
              quota->windows[0].usedPercent == 15 && quota->windows[1].name == "Week" && quota->tier == "Pro",
          "read rate limits over the isolated Codex CLI's JSON-RPC pipes");
    require(!provider::fetchCodexCli({ProviderKind::Codex, (t.root / L".codex").native()}, t.root, {}),
          "refuse to start a read for the default Codex profile");
    require(provider::findProviderCli(ProviderKind::Codex) == fake, "only the fixture CLI can run");
    resetMenuFixture(t.root, a);
    codexResetTests(t.root, a, fake);
    writeFileAtomic(fake, "@echo off\r\necho ready>running.txt\r\n\"%SystemRoot%\\System32\\ping.exe\" -n 20 "
                          "127.0.0.1 >nul\r\necho late>finished.txt\r\n");
    bool signedIn = true;
    CancelSource cancelLogin;
    std::jthread loginThread([&] { signedIn = login(a, t.root, cancelLogin.token()); });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!fs::exists(joinPath(a.profileDir, L"running.txt")) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    cancelLogin.requestStop();
    loginThread.join();
    require(!signedIn && fs::exists(joinPath(a.profileDir, L"running.txt")) &&
              !fs::exists(joinPath(a.profileDir, L"finished.txt")),
          "cancel running login");
}

} // namespace qg::test
