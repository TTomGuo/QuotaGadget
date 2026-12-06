#include <winsock2.h>
#include "ProviderFixtures.h"
#include "ui/WorkerTask.h"
#include <windows.h>
#include <cstdlib>
#include <stdexcept>
#include <thread>

namespace qg::test {

#pragma comment(lib, "ws2_32.lib")

namespace {

struct Socket {
    SOCKET s;
    ~Socket() {
        if (s != INVALID_SOCKET) closesocket(s);
    }
};
bool serve(SOCKET listener, Socket& client, const char* method, const std::string& response) {
    fd_set readers;
    FD_ZERO(&readers);
    FD_SET(listener, &readers);
    timeval timeout{5, 0};
    if (select(0, &readers, nullptr, nullptr, &timeout) != 1) return false;
    client.s = accept(listener, nullptr, nullptr);
    if (client.s == INVALID_SOCKET) return false;
    DWORD ms = 4000;
    setsockopt(client.s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&ms), sizeof(ms));
    setsockopt(client.s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&ms), sizeof(ms));
    std::string request;
    char bytes[2048];
    while (request.size() < 16384 && request.find("\r\n\r\n") == request.npos) {
        int n = recv(client.s, bytes, sizeof(bytes), 0);
        if (n <= 0) return false;
        request.append(bytes, static_cast<size_t>(n));
    }
    const auto boundary = request.find("\r\n\r\n");
    const auto lengthHeader = request.find("Content-Length: ");
    if (boundary == request.npos || lengthHeader == request.npos) return false;
    const auto length = std::strtoul(request.c_str() + lengthHeader + 16, nullptr, 10);
    if (length > 8192) return false;
    while (request.size() < boundary + 4 + length) {
        const auto n = recv(client.s, bytes, sizeof(bytes), 0);
        if (n <= 0) return false;
        request.append(bytes, static_cast<size_t>(n));
    }
    const bool valid =
        request.starts_with(std::string("POST /exa.language_server_pb.LanguageServerService/") + method + " ") &&
        request.find("X-Codeium-Csrf-Token: synthetic-test") != request.npos &&
        request.find("Connect-Protocol-Version: 1") != request.npos;
    const auto message =
        "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " +
        std::to_string(response.size()) + "\r\n\r\n" + response;
    if (send(client.s, message.data(), static_cast<int>(message.size()), 0) != static_cast<int>(message.size()))
        return false;
    // The fixture owns both accepted sockets until the client has consumed both replies.
    return valid;
}
void daemonFetch(const fs::path& root) {
    WSADATA info{};
    check(WSAStartup(MAKEWORD(2, 2), &info) == 0, "start fixture sockets");
    struct Cleanup {
        ~Cleanup() { WSACleanup(); }
    } cleanup;
    Socket server{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(addr);
    check(server.s != INVALID_SOCKET && bind(server.s, reinterpret_cast<sockaddr*>(&addr), size) == 0 &&
              listen(server.s, 4) == 0 && getsockname(server.s, reinterpret_cast<sockaddr*>(&addr), &size) == 0,
          "loopback fixture");
    auto dir = root / L".gemini/antigravity/daemon";
    fs::create_directories(dir);
    auto hub = Json::object();
    hub.set("pid", Json::num(GetCurrentProcessId()));
    hub.set("csrfToken", Json::str("synthetic-test"));
    hub.set("httpPort", Json::num(ntohs(addr.sin_port)));
    writeFileAtomic(dir / L"hub_fixture.json", hub.dump());
    Socket first{INVALID_SOCKET}, second{INVALID_SOCKET};
    check(canImport({ProviderKind::Antigravity, {}}), "running daemon is available for import without CLI");
    bool served = false;
    std::jthread thread([&] {
        served = serve(server.s, first, "RetrieveUserQuotaSummary", R"({"response":{"groups":[{"buckets":[
            {"bucketId":"gemini-weekly","remainingFraction":1},
            {"bucketId":"gemini-5h","remainingFraction":0.5,"resetTime":"2030-01-01T00:00:00Z"},
            {"bucketId":"3p-weekly","remainingFraction":0.75},{"bucketId":"3p-5h","remainingFraction":0},{"bucketId":"3p-weekly","remainingFraction":0.9}]}]}})") &&
                 serve(server.s, second, "GetUserStatus", R"({"userStatus":{"email":"demo@example.com",
                   "planStatus":{"planInfo":{"planName":"Ultra"}},
                   "cascadeModelConfigData":{"clientModelConfigs":[{"label":"Gemini Pro","quotaInfo":{"remainingFraction":0}}]}}})");
    });
    const auto q = fetchQuota({ProviderKind::Antigravity, {}}, root.native(), false, {});
    thread.join();
    check(served && q.error.empty() && q.tier == "Ultra" && q.email == "demo@example.com" &&
              q.windows.size() == 4 && q.windows[0].name == "Gemini 5h" && q.windows[0].usedPercent == 50 &&
              q.windows[0].resetEpoch == 1893456000 && q.windows[1].name == "Gemini Week" &&
              q.windows[1].usedPercent == 0 && q.windows[2].name == "Claude 5h" &&
              q.windows[2].usedPercent == 100 && q.windows[3].name == "Claude Week" &&
              q.windows[3].usedPercent == 25,
          "daemon RPC pair and dual-pool summary precedence");
}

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
        check(domain == L"auth.openai.com", "refresh transport host");
        check(Json::parse(body)["refresh_token"].text() == "fixture-refresh", "refresh uses profile token");
        check(++oauth.exchanges == 1, "at most one refresh exchange");
        return {
            200,
            Json::parse(
                R"({"access_token":"fixture-renewed","refresh_token":"fixture-replacement","expires_in":3600})")};
    }
    check(domain == L"chatgpt.com" && body.empty(),
          "usage transport host and method");
    if (path == L"/backend-api/wham/rate-limit-reset-credits") {
        check(++oauth.details == 1 && headers.find(L"Bearer fixture-renewed") != headers.npos,
              "credit detail uses renewed token");
        return {200, Json::parse(R"({"available_count":2,"credits":[
            {"status":"available","expires_at":"2030-02-01T00:00:00Z"},
            {"status":"consumed","expires_at":"2030-01-01T00:00:00Z"},
            {"status":"available","expires_at":"2030-01-03T00:00:00Z"},
            {"status":"available","expires_at":"invalid"}]})")};
    }
    check(path == L"/backend-api/wham/usage", "usage API path");
    if (++oauth.usage == 1) {
        check(headers.find(L"Bearer fixture-expired") != headers.npos, "initial usage uses existing token");
        return {401, {}};
    }
    check(oauth.usage == 2 && headers.find(L"Bearer fixture-renewed") != headers.npos, "retry uses renewed token");
    return {200, Json::parse(R"({"rate_limit":{"primary_window":{"used_percent":70}},
        "rate_limit_reset_credits":{"available_count":3}})")};
}
AddAccountResult addDefault(const AccountSpec& account, const fs::path& home) {
    WorkerResult task = AddAccountResult{account, home.native(), true};
    executeWorkerTask(task, {});
    return std::get<AddAccountResult>(task);
}
} // namespace
void oauthTests() {
    Temporary t;
    Variable profile(L"USERPROFILE", t.dir / L"user");
    constexpr auto filename = L"auth.json";
    constexpr auto auth = R"({"tokens":{"access_token":"fixture-expired","refresh_token":"fixture-refresh","account_id":"fixture-account"},"future":true})";
    const AccountSpec defaults{ProviderKind::Codex, defaultProfileDir(ProviderKind::Codex)};
    writeFileAtomic(joinPath(defaults.profileDir, filename), auth);
    oauth = {};
    const auto expired = provider::fetchOAuth(defaults, t.dir, {}, fakeOAuth);
    check(expired.error == "Login expired — re-login" && oauth.usage == 1 && oauth.exchanges == 0 &&
              readFileBytes(joinPath(defaults.profileDir, filename)) == auth,
          "401 never refreshes or writes a default profile");
    const AccountSpec owned{ProviderKind::Codex, (t.dir / L"profiles/00112233445566778899aabbccddeeff").native()};
    writeFileAtomic(joinPath(owned.profileDir, filename), auth);
    oauth = {};
    const auto quota = provider::fetchOAuth(owned, t.dir, {}, fakeOAuth);
    const auto saved = Json::parse(readFileBytes(joinPath(owned.profileDir, filename)));
    check(quota.error.empty() && oauth.usage == 2 && oauth.exchanges == 1 && saved["future"].flag(),
          "401 refreshes, persists and retries once for an owned profile");
    check(saved["tokens"]["refresh_token"].text() == "fixture-replacement", "persist replacement refresh token");
    check(oauth.details == 1 && quota.savedResets == 2 &&
              quota.resetExpiries == std::vector<int64_t>{1893628800, 1896134400},
          "valid available Codex credit expiries are sorted");
    check(readFileBytes(joinPath(defaults.profileDir, filename)) == auth,
          "owned refresh leaves synthetic default profile byte-for-byte intact");
}
void desktopHistoryTests() {
    Temporary t;
    Variable profile(L"USERPROFILE", t.dir / L"user"), local(L"LOCALAPPDATA", t.dir / L"local"),
        roaming(L"APPDATA", t.dir / L"roaming"), searchPath(L"PATH", t.dir / L"bin");
    AccountSpec defaults{ProviderKind::Claude, defaultProfileDir(ProviderKind::Claude)};
    const auto file = t.dir / L"roaming/Claude/plan-usage-history.json";
    const auto packaged =
        t.dir / L"local/Packages/Claude_fixture/LocalCache/Roaming/Claude/plan-usage-history.json";
    const auto migrated = t.dir / L"local/Claude-Data/claude_fixture/plan-usage-history.json";
    const auto credential = joinPath(defaults.profileDir, L".credentials.json");
    writeFileAtomic(credential, "synthetic unreadable credential");
    struct Locked {
        HANDLE file;
        ~Locked() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
    } locked{CreateFileW(credential.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr)};
    check(locked.file != INVALID_HANDLE_VALUE, "lock synthetic Claude credentials against readers");
    check(!canImport(defaults) && addDefault(defaults, t.dir).error == "Open Claude Desktop to add Claude.",
          "a CLI profile alone cannot add Claude Desktop");
    check(provider::fetchOAuth(defaults, t.dir, {}, [](const wchar_t*, const std::wstring&, const std::wstring&,
                                                       const std::string&, CancelToken) -> provider::Reply {
              throw std::runtime_error("unexpected OAuth call for Claude");
          }).error == "Invalid profile", "Claude cannot use the OAuth transport");
    writeFileAtomic(t.dir / L"user/.claude.json", R"({"oauthAccount":{"emailAddress":"fixture@example.test"}})");
    for (const auto& marker : {file.parent_path() / L"config.json", packaged.parent_path() / L"config.json",
                               migrated.parent_path() / L"config.json",
                               file.parent_path() / L"claude_desktop_config.json"}) {
        writeFileAtomic(marker, "{}");
        const auto added = addDefault(defaults, t.dir);
        const auto empty = fetchQuota(defaults, t.dir, false, {});
        check(provider::findProviderCli(ProviderKind::Claude).empty() && canImport(defaults) && added.success &&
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
    check(fetchQuota(defaults, t.dir, false, {}).windows.size() == 2,
          "Claude reads v1 roaming history");
    writeHistory(packaged, 2, 30, 30);
    auto q = fetchQuota(defaults, t.dir, false, {});
    check(q.windows.size() == 2 && q.windows[0].name == "5h" && q.windows[0].usedPercent == 14 &&
              q.windows[1].name == "Week" && q.windows[1].usedPercent == 30, "newer packaged v2 history wins");
    writeHistory(migrated, 2, 10, 40);
    q = fetchQuota(defaults, t.dir, false, {});
    check(q.windows.size() == 2 && q.windows[0].name == "5h" && q.windows[0].usedPercent == 14 &&
              q.windows[1].name == "Week" && q.windows[1].usedPercent == 40,
          "newer Claude-Data v2 history wins");
    writeHistory(file, 1, 7250, 20);
    writeHistory(packaged, 2, 7300, 30);
    writeHistory(migrated, 2, 7350, 40);
    q = fetchQuota(defaults, t.dir, false, {});
    check(q.windows.empty() && q.error == "Open Claude Desktop to refresh",
          "desktop fallback shows stale guidance");
}
void antigravityTests() {
    Temporary t;
    Variable profile(L"USERPROFILE", t.dir), local(L"LOCALAPPDATA", t.dir / L"local"),
        roaming(L"APPDATA", t.dir / L"roaming"), searchPath(L"PATH", t.dir / L"bin");
    fs::create_directory(t.dir / L"bin");
    const AccountSpec desktop{ProviderKind::Antigravity, {}};
    check(!canImport(desktop) && addDefault(desktop, t.dir).error == "Open Antigravity Desktop or install agy.",
          "missing Antigravity Desktop and CLI gives add guidance");
    for (const auto marker : {L"local/Programs/Antigravity/Antigravity.exe", L"roaming/Antigravity/app_storage.json",
                              L"local/Antigravity/app_storage.json", L".gemini/antigravity/antigravity_state.pbtxt"}) {
        writeFileAtomic(t.dir / marker, "synthetic marker");
        check(canImport(desktop) && addDefault(desktop, t.dir).success &&
                  fetchQuota(desktop, t.dir, false, {}).error == "Open Antigravity Desktop to refresh",
              "closed Antigravity Desktop supports discovery and add before its daemon starts");
        fs::remove(t.dir / marker);
    }
    daemonFetch(t.dir);
    const auto hub = t.dir / L".gemini/antigravity/daemon/hub_fixture.json";
    auto stopped = Json::parse(readFileBytes(hub));
    stopped.set("pid", Json::num(0));
    writeFileAtomic(hub, stopped.dump());
    check(canImport(desktop) && fetchQuota(desktop, t.dir, false, {}).error == "Open Antigravity Desktop to refresh",
          "a stale registration permits import and refresh waits for a live daemon");
    fs::remove(hub);
    auto agy = t.dir / L"bin/agy.cmd";
    writeFileAtomic(
        agy,
        "@echo off\r\nif \"%1\"==\"acp\" goto tier\r\n"
        "type \"%~dp0usage.json\"\r\nexit /b 0\r\n"
        ":tier\r\necho x>>\"%~dp0tier-count.txt\"\r\nif exist \"%~dp0offline\" exit /b 3\r\nset /p req=\r\n"
        "echo {\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}\r\nset /p req=\r\n"
        "echo "
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"_meta\":{\"antigravity\":{\"tier\":{\"id\":\"g1-ultra-tier\"}"
        "}}}}\r\n");
    const auto usagePath = t.dir / L"bin/usage.json";
    writeFileAtomic(usagePath, R"({"status":"ERROR"})");
    check(!canImport(desktop), "an unauthenticated agy CLI does not permit import");
    auto usage = Json::parse(R"({"status":"SUCCESS","command":{"name":"usage","data":{"email":"fixture@example.test",
        "groups":[{"name":"Gemini Models","buckets":[{"window":"5h","remaining_fraction":0.8}]}]}}})");
    writeFileAtomic(usagePath, usage.dump());
    check(canImport(desktop), "signed-in CLI without Desktop permits import");
    const auto fallback = provider::fetchAntigravity(false, {}, testEpoch);
    check(fallback.windows.size() == 1 && fallback.windows[0].name == "Gemini 5h" && fallback.tier == "Ultra" &&
              fallback.email == "fixture@example.test",
          "daemon absent falls back to usage and ACP");
    const auto count = t.dir / L"bin/tier-count.txt";
    auto first = readFileBytes(count);
    antigravityEpoch += 21599;
    check(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" && readFileBytes(count) == first,
          "background tier cache remains valid just before six hours");
    ++antigravityEpoch;
    check(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > first.size(),
          "background lookup refreshes after six hours");
    first = readFileBytes(count);
    writeFileAtomic(t.dir / L"bin/offline", "1");
    check(provider::fetchAntigravity(true, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > first.size(),
          "manual lookup bypasses fresh cache and retains tier across failure");
    auto attempts = readFileBytes(count);
    fs::remove(t.dir / L"bin/offline");
    check(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > attempts.size(),
          "next background lookup retries transient tier failure");
    attempts = readFileBytes(count);
    auto command = usage["command"], data = command["data"];
    data.setString("email", "");
    command.set("data", std::move(data));
    usage.set("command", std::move(command));
    writeFileAtomic(usagePath, usage.dump());
    check(provider::fetchAntigravity(false, {}, testEpoch).tier == "Ultra" &&
              readFileBytes(count).size() > attempts.size(),
          "unidentified CLI session fetches its own tier");
    writeFileAtomic(t.dir / L"bin/offline", "1");
    check(provider::fetchAntigravity(false, {}, testEpoch).tier.empty(),
          "a subsequent anonymous account never inherits the previous session's tier");
}

} // namespace qg::test
