#ifdef _WIN32
#include <winsock2.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "ProviderFixtures.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <random>
#include <set>

namespace qg::test {
namespace {
struct CodexProbe {
    HttpReply usage, refresh;
    int requests{}, exchanges{}, launches{};
    std::optional<AccountQuota> fallback;
};

void codexDiagnostics() {
    FileFixture files;
    const auto home = files.root.wstring();
    const AccountSpec owned{ProviderKind::Codex, joinPath(home, L"profiles/0123456789abcdef0123456789abcdef")};
    const auto path = joinPath(owned.profileDir, L"auth.json");
    static CodexProbe probe;
    probe = {};
    const auto send = [](const wchar_t*, const std::wstring& url, const std::wstring&, const std::string&,
                         CancelToken) {
        if (url == L"/oauth/token") {
            ++probe.exchanges;
            return probe.refresh;
        }
        ++probe.requests;
        return probe.usage;
    };
    const auto cli = [](const AccountSpec&, const std::wstring&, CancelToken) {
        ++probe.launches;
        return probe.fallback;
    };
    const auto fetch = [&] { return provider::fetchOAuth(owned, home, {}, send, cli); };
    require(fetch().error == "Sign in to load quota", "missing auth file");
    for (const auto bytes : {"{broken", "[]", R"({"tokens":"invalid"})",
                             R"({"tokens":{"access_token":false,"account_id":"fixture"}})",
                             R"({"tokens":{"access_token":"secret\r\nCookie: raw","account_id":"fixture"}})"}) {
        writeFileAtomic(path, bytes);
        require(fetch().error == "Invalid profile", "corrupt auth file or invalid header material");
    }
    writeFileAtomic(path, "{}");
    require(fetch().error == "Sign in to load quota" && !probe.requests && !probe.launches,
            "absent credentials never launch a CLI");
    constexpr auto auth =
        R"({"tokens":{"access_token":"secret-access","refresh_token":"secret-refresh","account_id":"secret-id"}})";
    constexpr auto body =
        R"({"message":"<html>Cookie: secret-cookie Authorization: Bearer secret-access</html>"})";
    writeFileAtomic(path, auth);
    const auto check = [&](HttpReply reply, std::string_view expected, bool refresh, bool fallback) {
        probe = {};
        probe.usage = refresh ? HttpReply{401, {}} : reply;
        probe.refresh = refresh ? reply : HttpReply{};
        probe.fallback = provider::failed("codex CLI not found");
        const auto quota = fetch();
        require(quota.windows.empty() && quota.error == expected && probe.requests == 1 &&
                    probe.exchanges == int(refresh) && probe.launches == int(fallback) &&
                    readFileBytes(path) == auth,
                "specific Codex failure, bounded fallback and unchanged profile");
        const AccountRow row{owned, quota};
        const auto detail = freshnessDetail({&row, 1}, {});
        require(detail.find(utf8ToWide(expected)) != detail.npos && detail.find(L"secret") == detail.npos &&
                    detail.find(L"Authorization") == detail.npos && detail.find(L"<html>") == detail.npos,
                "only local reasons reach the detail banner");
    };
    for (const auto code : {400ul, 401ul, 403ul, 404ul, 429ul, 500ul, 503ul}) {
        const auto reply = RawHttpReply{code, body}.json();
        require(reply.status == code && reply.data.kind == Json::Null, "discard HTTP error bodies");
        if (code != 401)
            check(reply,
                  code == 403   ? "Login expired — re-login"
                  : code == 429 ? "Rate limited — try again later"
                  : code >= 500 ? "Service error (HTTP " + std::to_string(code) + ")"
                                : "Request failed (HTTP " + std::to_string(code) + ")",
                  false, code != 403 && code != 429);
        check(reply,
              code >= 500   ? "Token refresh failed (HTTP " + std::to_string(code) + ")"
              : code == 404 ? "Token refresh failed (HTTP 404)"
              : code == 429 ? "Rate limited — try again later"
                            : "Login expired — re-login",
              true, false);
    }
    for (const auto bytes : {"", "<html>secret</html>", "{", "null", "[]", "{}", body}) {
        const auto reply = RawHttpReply{200, bytes}.json();
        check(reply, "Unexpected response format", false, true);
        check(reply, "Unexpected response format", true, false);
    }
    for (const auto error : {HttpFailure::Network, HttpFailure::Timeout}) {
        const auto reply = RawHttpReply::failed(error).json();
        check(reply, error == HttpFailure::Network ? "Network error — check connection" : "Request timed out",
              false, true);
        check(reply,
              error == HttpFailure::Network ? "Network error — check connection" : "Token refresh timed out", true,
              false);
    }
    check(RawHttpReply::failed(HttpFailure::Cancelled).json(), "Refresh cancelled", false, false);
    CancelSource cancelled;
    cancelled.requestStop();
    require(loopbackRequest(1, false, L"/fixture", L"", "", cancelled.token()).failure == HttpFailure::Cancelled,
            "cancel before creating a transport");
    probe = {};
    probe.usage = {401, {}};
    probe.refresh = {200, Json::parse(R"({"access_token":"replacement"})")};
    require(fetch().error == "Login expired — re-login" && probe.requests == 2 && probe.exchanges == 1 &&
                !probe.launches,
            "a second 401 is final");
    probe = {};
    probe.usage = {503, {}};
    probe.fallback.emplace().windows.emplace_back("5h", 25, 0);
    require(fetch().windows.size() == 1 && probe.launches == 1, "successful CLI replaces unavailable usage");
    writeFileAtomic(path, R"({"tokens":{"account_id":"secret-id"}})");
    for (const auto reason : {"codex CLI not found", "codex CLI timed out"}) {
        probe = {};
        probe.fallback = provider::failed(reason);
        require(fetch().error == reason && !probe.requests && probe.launches == 1, "CLI-only profile diagnostics");
    }
}

using SocketHandle = decltype(socket(AF_INET, SOCK_STREAM, 0));

struct Socket {
    SocketHandle fd = static_cast<SocketHandle>(-1);

    ~Socket() {
#ifdef _WIN32
        if (fd != INVALID_SOCKET) closesocket(fd);
#else
        if (fd >= 0) close(fd);
#endif
    }
};

bool serve(SocketHandle listener, Socket& client, std::string_view method, std::string_view response,
           unsigned status = 200) {
    fd_set readers;
    FD_ZERO(&readers);
    FD_SET(listener, &readers);
    timeval timeout{5, 0};
#ifdef _WIN32
    constexpr int nfds = 0;
    constexpr DWORD ms = 4000;
    const auto wait = reinterpret_cast<const char*>(&ms);
    const int waitSize = sizeof(ms);
#else
    const int nfds = listener + 1;
    const timeval tv{2, 0};
    const auto wait = &tv;
    const auto waitSize = sizeof(tv);
#endif
    if (select(nfds, &readers, nullptr, nullptr, &timeout) != 1) return false;
    client.fd = accept(listener, nullptr, nullptr);
    if (client.fd == static_cast<SocketHandle>(-1)) return false;
    setsockopt(client.fd, SOL_SOCKET, SO_RCVTIMEO, wait, waitSize);
    setsockopt(client.fd, SOL_SOCKET, SO_SNDTIMEO, wait, waitSize);
#ifndef _WIN32
    int one = 1;
    setsockopt(client.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    std::string request;
    char part[2048];
    auto readMore = [&] {
        const auto n = recv(client.fd, part, sizeof(part), 0);
        if (n <= 0 || request.size() + static_cast<size_t>(n) > 16384) return false;
        request.append(part, static_cast<size_t>(n));
        return true;
    };
    while (request.find("\r\n\r\n") == request.npos)
        if (!readMore()) return false;
    if (method.empty()) {
        if (!request.starts_with("GET /fixture ")) return false;
    } else {
        if (!request.starts_with("POST /exa.language_server_pb.LanguageServerService/" + std::string(method) +
                                 " "))
            return false;
        const auto body = request.find("\r\n\r\n") + 4;
        auto headers = request.substr(0, body);
        std::ranges::transform(headers, headers.begin(), [](char ch) {
            return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
        });
        constexpr std::string_view csrf = "\r\nx-codeium-csrf-token: ";
        const auto token = headers.find(csrf);
        if (token == headers.npos ||
            !std::string_view(request).substr(token + csrf.size()).starts_with("synthetic-test\r\n") ||
            headers.find("\r\nconnect-protocol-version: 1\r\n") == headers.npos)
            return false;
        constexpr std::string_view field = "\r\ncontent-length:";
        const auto length = headers.find(field);
        if (length == headers.npos) return false;
        const auto bytes = std::strtoul(headers.c_str() + length + field.size(), nullptr, 10);
        if (!bytes || bytes > 8192) return false;
        while (request.size() < body + bytes)
            if (!readMore()) return false;
    }
    // Hold the socket open without sending headers until the client's own transport deadline fires.
    if (!status) return true;
    const auto message = "HTTP/1.1 " + std::to_string(status) +
                         " Test\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                         std::to_string(response.size()) + "\r\n\r\n" + std::string(response);
    const auto size = static_cast<int>(message.size());
    return send(client.fd, message.data(), size, 0) == size;
}
} // namespace

void daemonFetch(const std::wstring& root) {
#ifdef _WIN32
    WSADATA info{};
    require(WSAStartup(MAKEWORD(2, 2), &info) == 0, "start fixture sockets");

    struct Cleanup {
        ~Cleanup() { WSACleanup(); }
    } cleanup;

    using Length = int;
    const auto pid = GetCurrentProcessId();
    constexpr auto hubPath = L".gemini/antigravity/daemon/hub_fixture.json";
#else
    using Length = socklen_t;
    const auto pid = getpid();
    constexpr auto hubPath = L"Library/Application Support/Antigravity/daemon/hub_fixture.json";
#endif
    Socket server{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#ifndef _WIN32
    addr.sin_len = sizeof(addr);
#endif
    Length size = sizeof(addr);
    require(server.fd != static_cast<SocketHandle>(-1) &&
                bind(server.fd, reinterpret_cast<sockaddr*>(&addr), size) == 0 && listen(server.fd, 4) == 0 &&
                getsockname(server.fd, reinterpret_cast<sockaddr*>(&addr), &size) == 0,
            "listen on ephemeral loopback port");
    const auto port = ntohs(addr.sin_port);
    Json hub = Json::object();
    hub.setNumber("pid", pid);
    hub.setNumber("httpPort", port);
    hub.setString("csrfToken", "synthetic-test");
    writeFileAtomic(joinPath(root, hubPath), hub.dump());
    const AccountSpec account{ProviderKind::Antigravity, {}};
    require(canImport(account), "running daemon is available for import without CLI");
    Socket get;
    auto reply = std::async(std::launch::async, [&] { return serve(server.fd, get, "", R"({"ok":true})"); });
    auto response = loopbackRequest(port, false, L"/fixture", L"", "", {});
    require(reply.get() && response.status == 200 && response.data["ok"].flag(), "read local daemon JSON");
    const auto fetch = [&](std::string_view summary, std::string_view status, unsigned code = 200) {
        Socket first, second; // Keep sockets open until the client consumes both responses.
        auto served = std::async(std::launch::async, [&] {
            return serve(server.fd, first, "RetrieveUserQuotaSummary", summary, code) &&
                   serve(server.fd, second, "GetUserStatus", status);
        });
        auto quota = fetchQuota(account, root, false, {});
        require(served.get(), "authenticated loopback RPC pair");
        return quota;
    };
    auto daemonQuota =
        fetch(R"({"response":{"groups":[{"buckets":[
        {"bucketId":"gemini-weekly","remainingFraction":1},
        {"bucketId":"gemini-5h","remainingFraction":0.5,"resetTime":"2030-01-01T00:00:00Z"},
        {"bucketId":"3p-weekly","remainingFraction":0.75},{"bucketId":"3p-5h","remainingFraction":0},
        {"bucketId":"3p-weekly","remainingFraction":0.9}]}]}})",
              R"({"userStatus":{"email":"demo@example.com","planStatus":{"planInfo":{"planName":"Ultra"}},
        "cascadeModelConfigData":{"clientModelConfigs":[{"label":"Gemini Pro","quotaInfo":{"remainingFraction":0}}]}}})");
    require(daemonQuota.error.empty() && daemonQuota.tier == "Ultra" && daemonQuota.email == "demo@example.com" &&
                daemonQuota.windows.size() == 4 && daemonQuota.windows[0].name == "Gemini 5h" &&
                daemonQuota.windows[0].usedPercent == 50 && daemonQuota.windows[0].resetEpoch == 1893456000 &&
                daemonQuota.windows[1].name == "Gemini Week" && daemonQuota.windows[1].usedPercent == 0 &&
                daemonQuota.windows[2].name == "Claude 5h" && daemonQuota.windows[2].usedPercent == 100 &&
                daemonQuota.windows[3].name == "Claude Week" && daemonQuota.windows[3].usedPercent == 25,
            "daemon RPC pair and dual-pool summary precedence");
    daemonQuota = fetch(R"({"groups":[{"buckets":[{"bucketId":"gemini-5h","remainingFraction":0.25}]}]})",
                        R"({"userStatus":{"email":"daemon@example.test"}})");
    require(daemonQuota.error.empty() && daemonQuota.email == "daemon@example.test" &&
                daemonQuota.windows.size() == 1 && daemonQuota.windows[0].name == "Gemini 5h" &&
                daemonQuota.windows[0].usedPercent == 75,
            "refresh Antigravity Desktop from the registered loopback daemon");
    constexpr auto privateBody =
        R"({"error":"<html>Authorization: Bearer secret-access Cookie: secret-cookie</html>"})";
    for (const auto code : {401u, 403u, 429u, 500u, 503u}) {
        const auto failure = fetch(privateBody, "{}", code);
        require(failure.error == (code == 401 || code == 403
                                      ? "Check agy login"
                                      : "Antigravity error (HTTP " + std::to_string(code) + ")"),
                "numeric loopback status without remote content");
    }
    require(fetch("{}", R"({"userStatus":{}})", 0).error == "Antigravity request timed out",
            "a metadata-only status cannot mask a quota RPC timeout");
    require(fetch(R"({"code":"unauthenticated","message":"secret-cookie"})", "{}").error == "Check agy login" &&
                fetch(privateBody, "{}").error == "Antigravity RPC failed" &&
                fetch("{}", "{}").error == "No quota windows returned" &&
                fetch(R"({"error":{"code":"permission_denied","message":"secret"}})", "{}").error ==
                    "Check agy login" &&
                fetch("<html>secret</html>", "{}").error == "Unexpected response format" &&
                fetch(R"({"groups":[]})", R"({"userStatus":{}})").error == "No quota windows returned",
            "RPC errors and empty quota replies retain distinct local causes");
    hub.setString("csrfToken", "");
    writeFileAtomic(joinPath(root, hubPath), hub.dump());
    require(fetchQuota(account, root, false, {}).error == "Check agy login",
            "active daemon without authentication");
    hub.setString("csrfToken", "synthetic-test");
    Socket unreachable{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    addr.sin_port = 0;
    require(bind(unreachable.fd, reinterpret_cast<sockaddr*>(&addr), size) == 0 &&
                getsockname(unreachable.fd, reinterpret_cast<sockaddr*>(&addr), &size) == 0,
            "reserve a non-listening loopback port");
    hub.setNumber("httpPort", ntohs(addr.sin_port));
    writeFileAtomic(joinPath(root, hubPath), hub.dump());
    const auto unreachableQuota = fetchQuota(account, root, false, {});
    if (unreachableQuota.error != "Antigravity server unreachable") {
        const auto transport = loopbackRequest(ntohs(addr.sin_port), false, L"/fixture", L"", "", {});
        throw std::runtime_error("active daemon on an unreachable port: " + unreachableQuota.error +
                                 " (transport failure " + std::to_string(static_cast<int>(transport.failure)) +
                                 ", HTTP " + std::to_string(transport.status) + ")");
    }

    // Run both real transports in one fetch. A parsed CLI reply can still be a failed fallback.
    hub.setNumber("httpPort", port);
    writeFileAtomic(joinPath(root, hubPath), hub.dump());
    const auto usage = joinPath(root, L"bin/paired.json");
#ifdef _WIN32
    const auto mock = joinPath(root, L"bin/agy.cmd");
    writeFileAtomic(mock, "@echo off\r\nif \"%1\"==\"acp\" exit /b 3\r\ntype \"%~dp0paired.json\"\r\n");
#else
    const auto mock = joinPath(root, L"bin/agy");
    writeFileAtomic(mock, "#!/bin/sh\n[ \"$1\" != acp ] || exit 3\n/bin/cat \"$HOME/bin/paired.json\"\n");
    require(chmod(wideToUtf8(mock).c_str(), 0700) == 0, "make paired agy fixture executable");
#endif
    require(provider::findProviderCli(ProviderKind::Antigravity) == mock, "isolated paired CLI");
    for (const auto result : {"SUCCESS", "ERROR"}) {
        writeFileAtomic(usage, std::string(R"({"status":")") + result +
                                   R"(","command":{"name":"usage","data":{"email":"linked@example.test",)"
                                   R"("userTier":{"name":"Google AI Pro"},"groups":[]}}})");
        const auto paired = [&](unsigned code, const char* summary, const char* expected) {
            const auto quota = fetch(summary, "{}", code);
            require(quota.windows.empty() && quota.email == "linked@example.test" && quota.tier == "Pro" &&
                        quota.error == expected,
                    "empty or rejected agy data preserves the daemon reason and validated fallback identity");
        };
        paired(403, privateBody, "Check agy login");
        paired(429, privateBody, "Antigravity error (HTTP 429)");
        paired(503, privateBody, "Antigravity error (HTTP 503)");
        paired(200, R"({"code":"unauthenticated"})", "Check agy login");
        paired(200, R"({"code":"deadline_exceeded"})", "Antigravity request timed out");
        paired(200, privateBody, "Antigravity RPC failed");
        paired(200, "{malformed",
               std::string_view(result) == "SUCCESS" ? "Unexpected response format" : "agy CLI failed");
    }
    writeFileAtomic(usage, R"({"status":"ERROR","error":{"code":"unauthenticated","message":"secret-cookie"}})");
    require(fetch(privateBody, "{}", 429).error == "Antigravity error (HTTP 429)",
            "a failed fallback login cannot obscure the primary HTTP rejection");
    require(fetch("{malformed", "{}").error == "Check agy login",
            "specific CLI authentication beats malformed daemon data");
    writeFileAtomic(usage, R"({"status":"SUCCESS","command":{"name":"usage","data":{"groups":[
        {"name":"Gemini Models","buckets":[{"window":"5h","remaining_fraction":-1}]}]}}})");
    require(fetch("{malformed", "{}").error == "Unexpected response format",
            "a CLI group without usable buckets cannot obscure a malformed daemon reply");
    writeFileAtomic(usage, R"({"status":"SUCCESS","command":{"name":"usage","data":{"email":"linked@example.test",
        "userTier":{"name":"Google AI Plus"},
        "groups":[{"name":"Gemini Models","buckets":[{"window":"weekly","remaining_fraction":0.5},
        {"window":"5h","remaining_fraction":0.75}]}]}}})");
    const auto recovered = fetch(privateBody, "{}", 503);
    require(recovered.error.empty() && recovered.email == "linked@example.test" && recovered.tier == "Plus" &&
                recovered.windows.size() == 2 && recovered.windows.front().name == "Gemini 5h" &&
                recovered.windows.front().usedPercent == 25 && recovered.windows.back().name == "Gemini Week",
            "a usable CLI reading wins after a daemon failure and retains the usual window order");
    fs::remove(fs::path(mock));
}

AddAccountResult addDefault(const AccountSpec& account, const std::wstring& home) {
    WorkerResult task = AddAccountResult{account, home, true, {}, false, false, {}};
    executeWorkerTask(task, {});
    return std::get<AddAccountResult>(std::move(task));
}

// The synthetic app-server records each consume request in its working directory and
// replies with that profile's fixture JSON. The caller has redirected HOME and PATH.
void codexResetTests(const std::wstring& home, const AccountSpec& owned, const std::wstring& mock) {
    require(provider::findProviderCli(ProviderKind::Codex) == mock, "only the mock Codex executable can run");
    const AccountSpec local{ProviderKind::Codex, defaultProfileDir(ProviderKind::Codex)};
    const auto defaultAuth = joinPath(local.profileDir, L"auth.json");
    writeFileAtomic(defaultAuth, R"({"tokens":{"account_id":"acct_fixture_default"}})");
    AppModel model({joinPath(home, L"accounts.json"), true});
    require(model.insertAccountRow(owned) && model.insertAccountRow(local), "isolated reset model rows");
    auto& quota = model.config.findAccount(owned)->quota;
    quota.windows.emplace_back("5h", 70, 0);
    quota.savedResets = 2;
    quota.codexAccountId = "acct_fixture";
    model.config.findAccount(local)->quota.codexAccountId = "acct_fixture_default";
    std::set<std::string> keys;
    const auto consume = [&](const AccountSpec& account, std::string_view reply, std::string_view status) {
        const auto calls = joinPath(account.profileDir, L"reset-calls");
        const auto before = fileExists(calls) ? readFileBytes(calls) : std::string{};
        writeFileAtomic(joinPath(account.profileDir, L"reset-reply"), reply);
        WorkerResult work =
            ConsumeResetTask{account, home, model.config.findAccount(account)->quota.codexAccountId};
        executeWorkerTask(work, {});
        require(std::get<ConsumeResetTask>(work).error == status, "Codex consume outcome status");
        const auto effects = model.acceptWorkerResult(work, 10);
        require(model.view.status == utf8ToWide(status), "consume status reaches the view");
        if (status.empty()) {
            require(effects.fetch.size() == 1 && effects.fetch.front() == account && effects.manual,
                    "redemption schedules an immediate selected-account refresh");
            if (account == owned) {
                WorkerResult fetch = FetchResult{effects.fetch.front(), home, effects.manual, false, {}};
                executeWorkerTask(fetch,
                                  {}); // Synthetic auth omits the access token. Only the mock CLI can respond.
                model.acceptWorkerResult(fetch, 11);
                require(quota.error.empty() && quota.codexAccountId == "acct_fixture" && quota.savedResets == 1 &&
                            quota.windows.at(0).usedPercent == 0,
                        "refresh replaces the redeemed badge and restores the selected row to full quota");
            }
        } else {
            require(effects.fetch.empty(), "failed reset keeps quota and never repeats the request");
        }
        const auto after = readFileBytes(calls);
        require(after.starts_with(before) && after.size() > before.size(), "request reached the selected profile");
        const auto request = Json::parse(std::string_view(after).substr(before.size()));
        require(request["id"].number() == 2 &&
                    request["method"].stringView() == "account/rateLimitResetCredit/consume",
                "one consume RPC per confirmation");
        const auto key = request["params"]["idempotencyKey"].text();
        require(key.size() == 36 && key[14] == '4' && std::string_view("89abAB").find(key[19]) != key.npos,
                "v4 UUID version and variant");
        for (size_t i = 0; i < key.size(); ++i) {
            const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
            require(separator ? key[i] == '-'
                              : std::string_view("0123456789abcdefABCDEF").find(key[i]) != key.npos,
                    "UUID hexadecimal and hyphen format");
        }
        require(keys.insert(key).second, "fresh UUID on each confirmation");
    };
    consume(owned, R"({"id":2,"result":{"outcome":"reset"}})", "");
    consume(local, R"({"id":2,"result":{"outcome":"alreadyRedeemed"}})", "");
    consume(owned, R"({"id":2,"result":{"outcome":"nothingToReset"}})", "Quota is already at 100%.");
    consume(owned, R"({"id":2,"result":{"outcome":"noCredit"}})", "No saved resets available.");
    constexpr auto unconfirmed = "Could not confirm reset. Refresh to check quota.";
    consume(owned, R"({"id":2,"error":{"code":-32601,"message":"fixture"}})", unconfirmed);
    consume(owned, R"({"id":2,"result":{"outcome":"unexpected"}})", unconfirmed);

    require(
        consumeCodexReset(owned, home, quota.codexAccountId, {}, [](ProviderKind) { return std::wstring{}; }) ==
            "Install codex CLI to use saved resets.",
        "missing Codex CLI guidance");
    const auto before = readFileBytes(joinPath(owned.profileDir, L"reset-calls"));
    CancelSource cancelled;
    cancelled.requestStop();
    require(consumeCodexReset(owned, home, quota.codexAccountId, cancelled.token()) == "Reset cancelled" &&
                consumeCodexReset({ProviderKind::Claude, owned.profileDir}, home, quota.codexAccountId, {}) ==
                    "Invalid profile" &&
                consumeCodexReset({ProviderKind::Codex, home}, home, quota.codexAccountId, {}) ==
                    "Invalid profile" &&
                readFileBytes(joinPath(owned.profileDir, L"reset-calls")) == before,
            "cancelled and invalid requests never reach the CLI");
    constexpr auto changed = "Account changed. Refresh quota before using a reset.";
    require(consumeCodexReset(owned, home, "", {}) == changed,
            "cached quotas without a live account ID cannot redeem");
    // The mock replaces A with B after reading initialize, before it replies. The profile path stays identical.
    const auto swapped = R"({"tokens":{"account_id":"acct_fixture_switched"}})";
    writeFileAtomic(joinPath(owned.profileDir, L"swap-on-initialize"), swapped);
    WorkerResult pending = ConsumeResetTask{owned, home, quota.codexAccountId};
    executeWorkerTask(pending, {});
    require(std::get<ConsumeResetTask>(pending).error == changed &&
                model.acceptWorkerResult(pending, 12).fetch.empty() &&
                readFileBytes(joinPath(owned.profileDir, L"auth.json")) == swapped &&
                consumeCodexReset(owned, home, quota.codexAccountId, {}) == changed &&
                readFileBytes(joinPath(owned.profileDir, L"reset-calls")) == before,
            "account swap during initialize or before spawn sends no consume and schedules no refresh");
    require(readFileBytes(model.cache).find("acct_fixture") == std::string::npos,
            "account IDs stay out of the quota cache");
    require(readFileBytes(defaultAuth) == R"({"tokens":{"account_id":"acct_fixture_default"}})",
            "default profile fixture credentials preserved");
}

namespace {
void checkQuota(const AccountQuota& quota) {
    require(quota.savedResets >= -1, "invalid reset sentinel");
    for (const auto& window : quota.windows)
        require(!window.name.empty() && window.usedPercent >= 0 && window.usedPercent <= 100,
                "invalid quota window");
}

template <class Parse> auto tryParse(Parse parse, std::string_view bytes) {
    using Result = std::optional<decltype(parse(bytes))>;
    try {
        return Result(parse(bytes));
    } catch (const std::runtime_error&) {
        return Result{};
    }
}

void parserSweep() {
    const auto start = std::chrono::steady_clock::now();
    std::mt19937 random(0x160);
    constexpr std::string_view tokens[]{"null", "false",      "[]",     "{}",     R"("\u0000")",
                                        "-1",   "0",          "0.5",    "1",      "100",
                                        "101",  "2147483648", "1e9999", "5e-324", "-1.7976931348623157e308"};
    // Keep the provider envelopes intact for most runs so mutations reach each numeric decoder.
    constexpr std::string_view envelope = R"({"rate_limit":{"primary_window":{"used_percent":@,"reset_at":@}},
        "rate_limit_reset_credits":{"available_count":@},"version":2,"samples":[{"org":"test","t":9000000,"u":{"fh":@}}],
        "status":"SUCCESS","command":{"name":"usage","data":{"groups":[{"name":"Gemini","buckets":[{"window":"5h","remaining_fraction":@}]}]}},
        "groups":[{"buckets":[{"bucketId":"3p-weekly","remainingFraction":@}]}],
        "opacity":@,"left":@,"taskbar":true,"compact":true,"accounts":[{"provider":2,"profileDir":""}]})";
    constexpr std::string_view entry =
        R"([{"Account":{"Provider":2,"ProfileDir":""},"FetchedAt":"2030-01-01T00:00:00Z",
        "Windows":[{"Name":"Week","UsedPercent":@}],"Resets":{"Count":@}}])";
    const auto mutate = [&](std::string bytes, int mode) {
        for (auto pos = bytes.find('@'); pos != bytes.npos; pos = bytes.find('@', pos)) {
            if (random() % 2)
                bytes.replace(pos, 1, tokens[random() % std::size(tokens)]);
            else
                bytes.replace(pos, 1, std::to_string(random() % 100001) + "e-3");
        }
        const auto at = random() % bytes.size();
        switch (mode) {
        case 0:
            bytes.resize(at);
            break;
        case 1:
            bytes[at] = static_cast<char>(random() % 256);
            break;
        case 2:
            bytes.insert(at, "\xed\xa0\x80");
            break;
        case 3:
            bytes.insert(at, 1, static_cast<char>(random() % 32));
            break;
        case 4:
            bytes.insert(0, "\xef\xbb\xbf");
            break;
        case 5: {
            const size_t depth = 125 + random() % 32;
            bytes = std::string(depth, '[') + bytes + std::string(depth, ']');
            break;
        }
        }
        return bytes;
    };
    int decoded = 0, applied = 0;
    constexpr int cases = 2304;
    for (int i = 0; i < cases; ++i) {
        const int mode = i % 64;
        const auto bytes = mutate(std::string(envelope), mode);
        const auto wire = tryParse(Json::parse, bytes);
        const auto file = tryParse(Json::parseFileBytes, bytes);
        const auto settings = tryParse(parseConfigJson, bytes);
        require(wire.has_value() == (file && !bytes.starts_with("\xef\xbb\xbf")), "file-only BOM");
        if (mode >= 6) require(settings.has_value(), "rejected a valid settings envelope");
        if (mode == 2 || mode == 5) require(!file, "accepted invalid UTF-8 or excessive nesting");
        if (file) {
            const auto canonical = file->dump();
            require((!wire || wire->dump() == canonical) && Json::parse(canonical).dump() == canonical,
                    "unstable JSON round trip");
            checkQuota(provider::parseUsage(ProviderKind::Codex, *file));
            checkQuota(provider::historySample(*file, 9001));
            checkQuota(provider::parseUsage(ProviderKind::Antigravity, *file));
            checkQuota(provider::parseDaemon(*file, *file));
            ++decoded;
        }
        if (settings) {
            require(file && settings->opacity >= 0 && settings->opacity <= 100 &&
                        !(settings->isCompact() && settings->isDocked()) &&
                        std::isfinite(settings->left.value_or(0)),
                    "invalid settings bounds");
            if (i % 8 == 7) {
                const auto saved = parseConfigJson(serializeConfigJson(*settings).dump());
                require(saved.style == settings->style && saved.opacity == settings->opacity &&
                            saved.rows.size() == settings->rows.size(),
                        "settings changed on reload");
            }
        }
        AppConfig cache;
        cache.rows.push_back({{ProviderKind::Antigravity, {}}, {}});
        const auto data = mutate(std::string(entry), mode);
        try {
            applyCacheJson(data, cache);
        } catch (const std::runtime_error&) {
            require(!tryParse(Json::parseFileBytes, data), "valid cache document threw");
        }
        const auto& quota = cache.rows.front().quota;
        checkQuota(quota);
        require(quota.windows.empty() == !quota.fetchedEpoch, "partially installed cache entry");
        if (!quota.windows.empty()) ++applied;
    }
    require(decoded >= 2000 && applied > 1000, "mutation corpus failed to exercise decoders");
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    std::printf("Parser sweep seed 0x160: %d cases, %d decoded, %d cache hits, %.3f s\n", cases, decoded, applied,
                elapsed.count());
}
} // namespace

void providerParserTests() {
    codexDiagnostics();
    parserSweep();
    auto codex = provider::parseUsage(ProviderKind::Codex, Json::parse(R"({
        "rate_limit":{"primary_window":{"used_percent":0,"limit_window_seconds":18000,"reset_at":2000000000},
                      "secondary_window":{"used_percent":100,"limit_window_seconds":604800}},
        "rate_limit_reset_credits":{"available_count":2}})"));
    require(codex.windows.size() == 2 && codex.windows[0].resetEpoch == 2000000000 &&
                codex.windows[0].name == "5h" && codex.windows[1].name == "Week" &&
                codex.windows[0].usedPercent == 0 && codex.windows[1].usedPercent == 100 && codex.savedResets == 2,
            "Codex quota windows and credits");
    // Synthetic JWT payloads share the email and opening chatgpt_plan_type claim.
    // Each suffix encodes its plan value and the closing JSON delimiters.
    const std::string prefix = "x.eyJlbWFpbCI6InF1b3RhQGV4YW1wbGUuY29tIiwiaHR0cHM6Ly9hcGkub3BlbmFp"
                               "LmNvbS9hdXRoIjp7ImNoYXRncHRfcGxhbl90eXBlIjoi";
    for (const auto& [suffix, label] : {std::pair{"cHJvIn19", "Pro"},
                                        {"cHJvbGl0ZSJ9fQ", "Pro Lite"},
                                        {"cGx1cyJ9fQ", "Plus"},
                                        {"ZnJlZSJ9fQ", "Free"},
                                        {"dGVhbSJ9fQ", "Team"},
                                        {"YnVzaW5lc3MifX0", "Business"},
                                        {"ZW50ZXJwcmlzZSJ9fQ", "Enterprise"},
                                        {"dW5yZWNvZ25pemVkIn19", ""}}) {
        Json auth = Json::object(), tokens = Json::object();
        tokens.set("id_token", Json::str(prefix + suffix + ".y"));
        auth.set("tokens", std::move(tokens));
        provider::readCodexIdentity(auth, codex);
        require(codex.email == "quota@example.com" && codex.tier == label, "Codex JWT identity and tier");
    }
    const auto bad = provider::parseUsage(
        ProviderKind::Codex, Json::parse(R"({"rate_limit":{"primary_window":{"used_percent":101}}})"));
    require(bad.windows.empty() && !bad.error.empty(), "invalid utilization");
    auto ag = provider::parseUsage(ProviderKind::Antigravity,
                                   Json::parse(R"({"status":"SUCCESS","command":{"name":"usage","data":{"groups":[
        {"name":"Gemini Models","buckets":[{"window":"weekly","remaining_fraction":0.125},{"window":"5h","enabled":false,"remaining_fraction":0}]}
    ]}}})"));
    require(ag.windows.size() == 1 && ag.windows[0].name == "Gemini Week" && ag.windows[0].usedPercent == 87.5,
            "agy grouped quotas");
    const auto legacy =
        provider::parseDaemon({}, Json::parse(R"({"userStatus":{"cascadeModelConfigData":{"clientModelConfigs":[
        {"label":"Gemini Pro","quotaInfo":{"remainingFraction":0.75}},
        {"label":"Gemini Argon","quotaInfo":{"remainingFraction":0}},
        {"label":"Claude Sonnet","quotaInfo":{"remainingFraction":0.5}},
        {"label":"GPT","quotaInfo":{"remainingFraction":0.2}},
        {"label":"Claude Disabled","disabled":true,"quotaInfo":{"remainingFraction":0}}]}}})"));
    require(legacy.windows.size() == 2 && legacy.windows[0].name == "Gemini" &&
                legacy.windows[0].usedPercent == 25 && legacy.windows[1].name == "Claude" &&
                legacy.windows[1].usedPercent == 80,
            "legacy daemon model pools");
    const auto paid = provider::parseDaemon({}, Json::parse(R"({"userStatus":{
        "planStatus":{"planInfo":{"planName":"Pro"}},
        "userTier":{"id":"g1-ultra-tier","name":"Google AI Ultra"}}})"));
    require(paid.tier == "Ultra", "daemon subscription tier takes precedence over the base plan");
    const auto named = provider::parseDaemon({}, Json::parse(R"json({"userStatus":{
        "planStatus":{"planInfo":{"planName":"Pro"}},"userTier":{"name":"Google AI Ultra (5x)"}}})json"));
    require(named.tier == "Ultra 5×", "daemon subscription tier name uses ACP formatting");
    const auto address = [](std::string_view text) { return provider::address(Json::str(std::string(text))); };
    for (const auto email : mailboxAliases)
        require(address(email) == email, "short mailboxes and ordinary DNS labels preserve provider identity");
    for (const auto email : credentialAddresses)
        require(address(email).empty(), "reject credential-shaped mailboxes");
    for (const auto email : {"aiza.smith@sub.example.test", "sk-team+night@sk-proj-labs.test",
                             "ops@api.ya29.example.test", "Aiza_West@helpdesk-tools.test"})
        require(address(email) == email, "mailbox aliases and DNS labels follow separate syntax");
    for (const auto email : {"a b@sample.test", "a\tb@sample.test", "a@bad host.test", "a@bad\nhost.test",
                             ".alias@sample.test", "a..b@sample.test", "a.@sample.test", "a@.test", "a@test.",
                             "a@bad..test", "a@-bad.test", "a@bad-.test", "a@host+tag.test", "a@@example.test"})
        require(address(email).empty(), "reject malformed local parts and domains");
    const std::string maxLabel(63, 'x');
    const auto domain = maxLabel + "." + maxLabel + "." + maxLabel + "." + std::string(61, 'y');
    require(address("user@" + domain) == "user@" + domain && address("user@" + domain + "x").empty() &&
                address("user@" + maxLabel + "x.test").empty() && address(std::string("x\0y@test", 8)).empty(),
            "domain and label lengths are bounded and embedded controls are rejected");
    require(quotaEmail("ask-team+ops=west@example.test") == "ask-team+ops=west@example.test" &&
                quotaEmail("next@example.test=alias").empty() &&
                sameAccountEmail("NEXT=alias@example.test", "next=alias@example.test") &&
                !sameAccountEmail("next=alias@example.test", "next@example.test"),
            "address aliases preserve identity distinctions independently of display labels");
    for (const auto text : {"TierAuThOrIzAtIoN: FIXTURE_ONLY", "TiersK-FIXTURE_ONLY",
                            "PlanEyJheader.payload.FIXTURE_ONLY", "TierAIzaFIXTURE_ONLY"})
        require(quotaLabel(text).empty() && quotaEmail(std::string(text) + "@example.test").empty(),
                "embedded secret prefixes need no preceding separator");
    for (const auto text : {"Authorization: Bearer secret", "Bearer secret", "Cookie: session=secret",
                            "Spare bEaReR FIXTURE_ONLY", "Plan BASIC FIXTURE_ONLY", "Spare sk-proj-FIXTURE_ONLY",
                            "Plan eyJhbGciOiJub25lIn0.eyJzdWIiOiJ4In0.FIXTURE_ONLY", "Name ghp_FIXTURE_ONLY",
                            "<html>secret</html>", R"({"refresh_token":"secret"})"}) {
        auto status = Json::parse(R"({"userStatus":{"userTier":{}}})");
        auto user = status["userStatus"];
        user.setString("email", std::string(text) + "@example.test");
        auto tier = Json::object();
        tier.setString("name", text);
        user.set("userTier", std::move(tier));
        status.set("userStatus", std::move(user));
        const auto rejected = provider::parseDaemon({}, status);
        require(rejected.tier.empty() && rejected.email.empty() && rejected.error == "No quota windows returned",
                "untrusted daemon fields cannot smuggle raw error content into labels");
    }
    auto filtered = provider::parseUsage(ProviderKind::Antigravity, Json::parse(R"({
        "status":"SUCCESS","command":{"name":"usage","data":{"email":"next=alias@example.test","groups":[
        {"name":"Spare Bearer FIXTURE_ONLY","buckets":[{"window":"5h","remaining_fraction":0.5}]},
        {"name":"Gemini Models","buckets":[{"window":"5h BASIC FIXTURE_ONLY","remaining_fraction":0.1},
                                          {"window":"weekly","remaining_fraction":0.75}]}
        ]}}})"));
    require(filtered.windows.size() == 1 && filtered.windows.front().name == "Gemini Week" &&
                filtered.email == "next=alias@example.test",
            "canonical CLI periods and independent email validation");
    filtered.fetchedEpoch = 1700000000;
    AppConfig safe;
    safe.rows = {{{ProviderKind::Antigravity, {}}, filtered}, {{ProviderKind::Antigravity, {}}, {}}};
    const auto tray = formatTraySummary(safe.rows);
    const auto cache = serializeCacheJson(safe);
    require(tray.find(L"Antigravity (next=alias) · Gemini Wk 75%") != tray.npos &&
                tray.find(L"FIXTURE_ONLY") == tray.npos && cache.find("FIXTURE_ONLY") == cache.npos &&
                cache.find("next=alias@example.test") != cache.npos,
            "no secret markers in the final tray or cache, retain valid alias");
    auto hist = Json::parse(
        R"({"version":2,"samples":[{"t":9000000,"org":"test","u":{"sd":65}},{"t":8000000,"org":"test","u":{"sd":42}}]})");
    auto desktop = provider::historySample(hist, 9001);
    require(desktop.windows.size() == 1 && desktop.windows[0].usedPercent == 65 && desktop.fetchedEpoch == 9000,
            "latest desktop history");
    require(provider::historySample(hist, 16200).error.empty() &&
                provider::historySample(hist, 16201).error == "Open Claude Desktop to refresh",
            "two-hour desktop history boundary");
    require(provider::historySample(hist, INT64_MAX).error == "Open Claude Desktop to refresh" &&
                provider::historySample(hist, 8940).error.empty() &&
                provider::historySample(hist, 8939).error == "Claude data unreadable",
            "history clock skew is inclusive at 60 seconds and never wraps");
    for (const auto token : {"-0.5", "9223372036854775808000", "1e300"}) {
        const auto invalid = Json::parse(std::string(R"({"version":2,"samples":[{"t":)") + token +
                                         R"(,"org":"test","u":{"sd":65}}]})");
        require(provider::historySample(invalid, INT64_MAX).error == "Claude data unreadable",
                "reject negative or unrepresentable history times before conversion");
    }
    require(provider::integer(Json::parse("9223372036854775807"), INT64_MAX) == INT64_MAX &&
                provider::integer(Json::parse("9223372036854775808"), INT64_MAX) == -1 &&
                provider::integer(Json::parse("9007199254740996"), 9007199254740995LL) == -1 &&
                provider::integer(Json::parse("1e2"), 100) == 100 &&
                provider::integer(Json::parse("2.5"), 3) == -1,
            "provider integer bounds must not round up when converted to binary64");
    for (const auto token : {"65535", "65535.000", "6.5535E+4", "6553500e-2", "0.0065535e7"})
        require(provider::integer(Json::parse(token), 65535) == 65535,
                "equivalent integer spellings include the exact upper bound");
    for (const auto token : {"65535.000000000001", "65534.999999999999", "65535.00000000001", "65534.99999999999",
                             "65535000000000001e-12", "65536e0"})
        require(provider::integer(Json::parse(token), 65535) == -1,
                "fractional neighbors of a port number cannot round into range");
    for (const auto token : {"9007199254740993", "9007199254740993.0", "9.007199254740993e15"})
        require(provider::integer(Json::parse(token), INT64_MAX) == 9007199254740993LL &&
                    provider::integer(Json::parse(token), 9007199254740992LL) == -1,
                "the first odd integer above 2^53 must not round down to its neighbor");
    require(provider::integer(Json::parse("9007199254740991.0"), INT64_MAX) == 9007199254740991LL &&
                provider::integer(Json::parse("9.007199254740994e15"), INT64_MAX) == 9007199254740994LL,
            "the binary64 neighbors on either side of 2^53 also retain their exact values");
    for (const auto token : {"9223372036854775807.0", "9.223372036854775807e18", "92233720368547758070e-1"})
        require(provider::integer(Json::parse(token), INT64_MAX) == INT64_MAX,
                "INT64_MAX is exact even when the unscaled digits exceed int64");
    for (const auto token :
         {"9223372036854775808.0", "9.223372036854775808e18", "9223372036854775806.999", "1e9223372036854775807",
          "1e-9223372036854775808", "1e99999999999999999999", "1e-99999999999999999999", "-1e-400"})
        require(provider::integer(Json::parse(token), INT64_MAX) == -1,
                "out-of-range decimal values and nonzero discarded digits never wrap or underflow");
    require(provider::integer(Json::parse("-0.000e99999999999999999999"), 0) == 0 &&
                provider::integer(Json::parse("0.00"), -1) == -1,
            "signed zero stays exact for any exponent and still obeys the upper bound");
    hist.set("version", Json::num(1));
    require(provider::historySample(hist, 9001).windows.size() == 1, "legacy desktop history v1");
    hist.set("version", Json::num(3));
    require(provider::historySample(hist, 9001).error == "Claude data unreadable", "unsupported desktop history");
    require(provider::historySample(Json::parse(R"({"version":2,"samples":[]})"), 9001).error ==
                    "Claude quota unavailable" &&
                provider::historySample(Json::parse(R"({"version":2,"samples":[{"t":9000000,"org":"x","u":{}}]})"),
                                        9001)
                        .error == "Claude quota unavailable",
            "missing Claude windows");
    require(
        provider::historySample(Json::parse(R"({"version":2,"samples":[{"t":9000000,"org":"","u":{}}]})"), 9001)
                .error == "Check Claude Desktop login",
        "missing active organization");
    require(provider::displayTier(
                Json::parse(R"({"_meta":{"antigravity":{"tier":{"id":"g1-ultra-lite-tier"}}}})")) == "Ultra Lite",
            "ACP tier");
}

} // namespace qg::test
