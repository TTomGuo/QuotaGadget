#include "ProviderFixtures.h"
#include <chrono>
#include <thread>

namespace qg::test {

void resetMenuFixture(const std::wstring&, const AccountSpec&);

void providerLoginTests() {
    Temporary t;
    Variable profile(L"USERPROFILE", t.dir), path(L"PATH", t.dir / L"bin"), local(L"LOCALAPPDATA", t.dir / L"local"),
        roaming(L"APPDATA", t.dir / L"roaming"), codexHome(L"CODEX_HOME", t.dir / L"unselected"),
        openAIKey(L"OPENAI_API_KEY", L"synthetic-key"), codexKey(L"CODEX_API_KEY", L"synthetic-key");
    fs::create_directory(t.dir / L"bin");
    const auto fake = t.dir / L"bin" / L"codex.cmd";
    writeFileAtomic(fake, "@echo off\r\nif /i \"%CD%\" neq \"%CODEX_HOME%\" exit /b 1\r\nif /i \"%1\" neq "
                          "\"login\" exit /b 2\r\necho ok>success.txt\r\n");
    AccountSpec a{ProviderKind::Codex, (t.dir / L"profiles" / L"00112233445566778899aabbccddeeff").native()};
    check(login(a, t.dir, {}) && fs::exists(joinPath(a.profileDir, L"success.txt")), "isolated Codex login home");
    check(!login({ProviderKind::Codex, (t.dir / L".codex").native()}, t.dir, {}), "refuse default login write");
    writeFileAtomic(joinPath(a.profileDir, L"auth.json"), R"({"tokens":{"account_id":"acct_fixture"}})");
    writeFileAtomic(
        fake, "@echo off\r\nif /i \"%CD%\" neq \"%CODEX_HOME%\" exit /b 1\r\n"
              "if defined OPENAI_API_KEY exit /b 1\r\nif defined CODEX_API_KEY exit /b 1\r\n"
              "set \"QG_FIXTURE_FILE_STORE=\"\r\n"
              "if \"%*\"==\"-c cli_auth_credentials_store=file app-server --listen stdio://\" set \"QG_FIXTURE_FILE_STORE=1\"\r\n"
              "if not defined QG_FIXTURE_FILE_STORE if \"%*\" neq \"app-server --listen stdio://\" exit /b 2\r\n"
              "\"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive "
              "-ExecutionPolicy Bypass -File \"%~dp0rpc-fixture.ps1\"\r\n");
    writeFileAtomic(t.dir / L"bin/rpc-fixture.ps1",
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
    const auto quota = provider::fetchCodexCli(a, t.dir, {});
    check(quota && quota->windows.size() == 2 && quota->windows[0].name == "5h" &&
              quota->windows[0].usedPercent == 15 && quota->windows[1].name == "Week" && quota->tier == "Pro",
          "read rate limits over the isolated Codex CLI's JSON-RPC pipes");
    check(!provider::fetchCodexCli({ProviderKind::Codex, (t.dir / L".codex").native()}, t.dir, {}),
          "refuse to start a read for the default Codex profile");
    check(provider::findProviderCli(ProviderKind::Codex) == fake, "only the fixture CLI can run");
    resetMenuFixture(t.dir, a);
    codexResetTests(t.dir, a, fake);
    writeFileAtomic(fake, "@echo off\r\necho ready>running.txt\r\n\"%SystemRoot%\\System32\\ping.exe\" -n 20 "
                          "127.0.0.1 >nul\r\necho late>finished.txt\r\n");
    bool signedIn = true;
    CancelSource cancelLogin;
    std::jthread loginThread([&] { signedIn = login(a, t.dir, cancelLogin.token()); });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!fs::exists(joinPath(a.profileDir, L"running.txt")) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    cancelLogin.requestStop();
    loginThread.join();
    check(!signedIn && fs::exists(joinPath(a.profileDir, L"running.txt")) &&
              !fs::exists(joinPath(a.profileDir, L"finished.txt")),
          "cancel running login");
}

} // namespace qg::test
