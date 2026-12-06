#include "../../tests/ProviderFixtures.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cstdlib>
#include <future>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace qg::test {
namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Temporary {
    std::wstring root = joinPath(temporaryDirectory(), L"QuotaGadget-tests-" + randomPathId());
    Temporary() { require(createNewDirectory(root), "create private provider fixture"); }
    ~Temporary() { removeTemporaryTree(root); }
};

struct Variable {
    const char* name;
    std::optional<std::string> previous;
    Variable(const char* name, const std::wstring& value) : name(name) {
        if (const auto* current = getenv(name)) previous = current;
        require(setenv(name, wideToUtf8(value).c_str(), 1) == 0, "set fixture environment");
    }
    ~Variable() {
        if (previous) setenv(name, previous->c_str(), 1);
        else unsetenv(name);
    }
};

void script(const std::wstring& path, std::string_view body) {
    writeFileAtomic(path, std::string("#!/bin/sh\nset -eu\n") + std::string(body));
    require(chmod(wideToUtf8(path).c_str(), 0700) == 0, "make fixture executable");
}

AddAccountResult add(const AccountSpec& account, const std::wstring& home) {
    AddAccountResult task;
    task.account = account;
    task.home = home;
    task.tryDefault = true;
    WorkerResult work = std::move(task);
    executeWorkerTask(work, {});
    return std::get<AddAccountResult>(std::move(work));
}

void testClaudeDesktop(const std::wstring& root) {
    const AccountSpec account{ProviderKind::Claude, defaultProfileDir(ProviderKind::Claude)};
    const auto desktop = joinPath(root, L"Library/Application Support/Claude");
    const auto config = joinPath(desktop, L"config.json");
    const auto history = joinPath(desktop, L"plan-usage-history.json");
    const auto oldCredentials = joinPath(account.profileDir, L".credentials.json");
    writeFileAtomic(oldCredentials, "unused legacy fixture");
    createDirectories(desktop);
    require(!symlink(wideToUtf8(oldCredentials).c_str(), wideToUtf8(config).c_str()), "create linked marker");
    const auto missing = add(account, root);
    require(!canImport(account) && !missing.success && missing.error == "Open Claude Desktop to add Claude.",
            "reject legacy credentials and a linked Desktop config");
    require(!unlink(wideToUtf8(config).c_str()), "remove linked marker");
    writeFileAtomic(config, "{}");
    const auto added = add(account, root);
    require(canImport(account) && added.success && added.account == account, "add Desktop before it records usage");
    require(fetchQuota(account, root, false, {}).error == "Open Claude Desktop to refresh",
            "guide the user to open Claude Desktop for its first sample");

    writeFileAtomic(joinPath(root, L".claude.json"), R"({"oauthAccount":{"emailAddress":"local@example.test"}})");
    const auto sample = [&](int64_t age) {
        writeFileAtomic(history, "{\"version\":2,\"samples\":[{\"org\":\"fixture\",\"u\":{\"fh\":32,\"sd\":65},\"t\":" +
                                 std::to_string((nowEpochSeconds() - age) * 1000) + "}]}");
        return fetchQuota(account, root, true, {});
    };
    const auto live = sample(60);
    require(live.error.empty() && live.email == "local@example.test" && live.windows.size() == 2 &&
                live.windows[0].name == "5h" && live.windows[0].usedPercent == 32 &&
                live.windows[1].name == "Week" && live.windows[1].usedPercent == 65, "read local Desktop windows");
    const auto stale = sample(7201);
    require(stale.windows.empty() && stale.error == "Open Claude Desktop to refresh", "suppress stale Desktop usage");
    writeFileAtomic(joinPath(account.profileDir, L"auth.json"),
                    R"({"tokens":{"access_token":"synthetic","account_id":"fixture"}})");
    const auto forbidden = provider::fetchOAuth(account, root, {},
        [](const wchar_t*, const std::wstring&, const std::wstring&, const std::string&, CancelToken) -> HttpReply {
            throw std::runtime_error("unexpected Claude OAuth request");
        });
    require(forbidden.error == "Invalid profile" && readFileBytes(oldCredentials) == "unused legacy fixture",
            "reject Claude at the OAuth entry point and preserve its legacy file");
}

void testCodexCli(const std::wstring& root, const std::wstring& bin) {
    const auto codex = joinPath(bin, L"codex");
    script(codex, R"sh(
file_store=0
if [ "$1" = '-c' ]; then
    [ "$2" = 'cli_auth_credentials_store=file' ]
    file_store=1
    shift 2
fi
case "$1" in
    app-server)
        [ "$*" = 'app-server --listen stdio://' ] && [ "$CODEX_HOME" = "$PWD" ] || exit 1
        [ -z "${OPENAI_API_KEY-}" ] && [ -z "${CODEX_API_KEY-}" ] || exit 1
        IFS= read -r hello
        case "$hello" in *initialize*) ;; *) exit 1 ;; esac
        if [ -e swap-on-initialize ]; then /bin/cat swap-on-initialize > auth.json; fi
        echo '{"id":1,"result":{}}'
        IFS= read -r ready
        IFS= read -r request
        [ "$ready" = '{"method":"initialized"}' ]
        case "$request" in
            *account/rateLimitResetCredit/consume*)
                [ "$file_store" = 1 ]
                printf '%s\n' "$request" >> reset-calls
                /bin/cat reset-reply
                printf '\n' ;;
            *account/rateLimits/read*)
                [ "$file_store" = 0 ]
                if [ -f reset-calls ]; then
                    echo '{"id":2,"result":{"accountId":"acct_fixture","rateLimits":{"primary":{"usedPercent":0,"windowDurationMins":300}},"rateLimitResetCredits":{"availableCount":1}}}'
                else
                    echo '{"id":2,"result":{"accountId":"acct_fixture","rateLimits":{"primary":{"usedPercent":42,"windowDurationMins":300}}}}'
                fi ;;
            *) exit 1 ;;
        esac ;;
    *) exit 1 ;;
esac
)sh");
    require(provider::findProviderCli(ProviderKind::Codex) == codex, "discover fixture Codex CLI on PATH");
    const AccountSpec account{ProviderKind::Codex, joinPath(root, L"profiles/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")};
    writeFileAtomic(joinPath(account.profileDir, L"auth.json"), R"({"tokens":{"account_id":"acct_fixture"}})");
    const auto quota = provider::fetchCodexCli(account, root, {});
    require(quota && quota->windows.size() == 1 && quota->windows[0].usedPercent == 42,
            "isolated Codex app-server pipe handshake");
    codexResetTests(root, account, codex);
}

void testAntigravityDesktop(const std::wstring& root) {
    const AccountSpec account{ProviderKind::Antigravity, {}};
    require(provider::findProviderCli(account.provider).empty(), "no agy in the fixture");
    const auto missing = add(account, root);
    require(!canImport(account) && !missing.success && missing.error == "Open Antigravity Desktop or install agy.",
            "explain how to add Antigravity without an installation");
    const auto marker = joinPath(root, L"Library/Application Support/Antigravity/app_storage.json");
    writeFileAtomic(marker, "{}");
    require(canImport(account) && add(account, root).success, "add closed Antigravity Desktop without agy");
    require(fetchQuota(account, root, false, {}).error == "Open Antigravity Desktop to refresh",
            "guide the user to open Antigravity while its daemon is offline");
    require(!unlink(wideToUtf8(marker).c_str()), "remove application data marker");
    const auto app = joinPath(root, L"Applications/Antigravity.app");
    createDirectories(app);
    require(canImport(account), "recognize per-user app bundle");
    require(!rmdir(wideToUtf8(app).c_str()), "remove fixture app bundle");
    const auto state = joinPath(root, L".gemini/antigravity/antigravity_state.pbtxt");
    writeFileAtomic(state, "");
    require(canImport(account), "recognize Desktop state");
    require(!unlink(wideToUtf8(state).c_str()), "remove Desktop state marker");
    const auto hub = joinPath(root, L"Library/Application Support/Antigravity/daemon/hub_fixture.json");
    writeFileAtomic(hub, R"({"pid":0})");
    require(canImport(account) && fetchQuota(account, root, false, {}).error == "Open Antigravity Desktop to refresh",
            "recognize a stale hub as an installation marker");
    WorkerResult discovery = DiscoverResult{};
    executeWorkerTask(discovery, {});
    const auto& accounts = std::get<DiscoverResult>(discovery).found;
    require(accounts.size() == 2 && accounts[0].provider == ProviderKind::Claude && accounts[1] == account,
            "discover both desktop accounts without CLIs");
}
struct Socket {
    int fd;
    ~Socket() { if (fd >= 0) close(fd); }
};

bool serve(int listener, std::string_view method, std::string_view response) {
    pollfd ready{listener, POLLIN, 0};
    if (poll(&ready, 1, 5000) <= 0) return false;
    Socket client{accept(listener, nullptr, nullptr)};
    if (client.fd < 0) return false;
    const timeval wait{2, 0};
    setsockopt(client.fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    setsockopt(client.fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));
    int one = 1;
    setsockopt(client.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    std::string request;
    char part[1024];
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
        if (!request.starts_with("POST /exa.language_server_pb.LanguageServerService/" + std::string(method) + " ") ||
            request.find("synthetic-daemon") == request.npos) return false;
        const auto body = request.find("\r\n\r\n") + 4;
        auto headers = request.substr(0, body);
        std::transform(headers.begin(), headers.end(), headers.begin(), provider::lowerAscii);
        constexpr std::string_view field = "\r\ncontent-length:";
        const auto length = headers.find(field);
        if (length == headers.npos) return false;
        const auto bytes = std::strtoul(headers.c_str() + length + field.size(), nullptr, 10);
        if (!bytes || bytes > 8192) return false;
        while (request.size() < body + bytes)
            if (!readMore()) return false;
    }
    const auto message = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                         std::to_string(response.size()) + "\r\n\r\n" + std::string(response);
    return send(client.fd, message.data(), message.size(), 0) == static_cast<ssize_t>(message.size());
}

void testLiveDaemon(const std::wstring& root) {
    Socket server{socket(AF_INET, SOCK_STREAM, 0)};
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_len = sizeof(addr);
    socklen_t size = sizeof(addr);
    require(server.fd >= 0 && bind(server.fd, reinterpret_cast<sockaddr*>(&addr), size) == 0 &&
                getsockname(server.fd, reinterpret_cast<sockaddr*>(&addr), &size) == 0 && listen(server.fd, 2) == 0,
            "listen on ephemeral loopback port");
    const auto port = ntohs(addr.sin_port);
    Json record = Json::object();
    record.setNumber("pid", getpid());
    record.setNumber("httpPort", port);
    record.setString("csrfToken", "synthetic-daemon");
    writeFileAtomic(joinPath(root, L"Library/Application Support/Antigravity/daemon/hub_fixture.json"), record.dump());
    auto replies = std::async(std::launch::async, [&] {
        return serve(server.fd, "", R"({"ok":true})") &&
               serve(server.fd, "RetrieveUserQuotaSummary", R"({"groups":[{"buckets":[{"bucketId":"gemini-5h","remainingFraction":0.25}]}]})") &&
               serve(server.fd, "GetUserStatus", R"({"userStatus":{"email":"daemon@example.test"}})");
    });
    auto response = loopbackRequest(port, false, L"/fixture", L"", "", {});
    require(response.status == 200 && response.data["ok"].flag(), "read local daemon JSON");
    const auto quota = fetchQuota({ProviderKind::Antigravity, {}}, root, false, {});
    require(replies.get() && quota.error.empty() && quota.email == "daemon@example.test" && quota.windows.size() == 1 &&
                quota.windows[0].name == "Gemini 5h" && quota.windows[0].usedPercent == 75,
            "refresh Antigravity Desktop from the registered loopback daemon");
}
} // namespace

void macProviderTests() {
    Temporary fixture;
    const auto bin = joinPath(fixture.root, L"bin");
    Variable home("HOME", fixture.root), path("PATH", L":relative:" + bin + L"::" + bin + L":"),
        codexHome("CODEX_HOME", joinPath(fixture.root, L"unselected")), openAIKey("OPENAI_API_KEY", L"synthetic-key"),
        codexKey("CODEX_API_KEY", L"synthetic-key");
    require(cliSearchPath().starts_with(bin + L":/opt/homebrew/bin:"), "skip empty, relative and duplicate PATH entries");
    testClaudeDesktop(fixture.root);
    testAntigravityDesktop(fixture.root);
    testLiveDaemon(fixture.root);
    testCodexCli(fixture.root, bin);
    require(sameAccountEmail("Fixture@EXAMPLE.org", "fixture@example.org") && !sameAccountEmail("", "") &&
                !sameAccountEmail("fixture@a", "fixture@ab"), "ASCII account equality");
}
} // namespace qg::test
