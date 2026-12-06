#include "platform/Process.h"
#include "platform/FileSystem.h"
#include <algorithm>
#include <cerrno>
#include <climits>
#include <csignal>
#include <crt_externs.h>
#include <exception>
#include <fcntl.h>
#include <map>
#include <poll.h>
#include <ranges>
#include <spawn.h>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>

namespace qg {
std::wstring cliSearchPath() {
    std::vector<std::wstring> dirs;
    auto add = [&](std::wstring_view dir) {
        if (dir.starts_with(L'/') && dir.find(L':') == dir.npos && std::ranges::find(dirs, dir) == dirs.end())
            dirs.emplace_back(dir);
    };
    const auto path = environment(L"PATH");
    for (const auto part : path | std::views::split(L':'))
        add(std::wstring_view(part.begin(), part.end()));
    add(L"/opt/homebrew/bin");
    add(L"/usr/local/bin");
    const auto home = environment(L"HOME");
    if (home.starts_with(L'/')) {
        for (const auto sub : {L".local/bin", L".npm-global/bin", L".volta/bin"}) add(joinPath(home, sub));
        const auto versions = joinPath(home, L".nvm/versions/node");
        std::vector<std::wstring> bins;
        visitDirectory(versions, [&](const DirectoryEntry& item) {
            if (item.directory) bins.push_back(joinPath(joinPath(versions, item.name), L"bin"));
        });
        std::sort(bins.rbegin(), bins.rend());
        for (const auto& bin : bins) add(bin);
    }
    add(L"/usr/bin");
    add(L"/bin");
    std::wstring joined;
    for (const auto& dir : dirs) {
        if (!joined.empty()) joined += L':';
        joined += dir;
    }
    return joined;
}

namespace {
std::vector<std::string> childEnvironment(Environment overrides) {
    std::map<std::string, std::string> variables;
    for (char** env = *_NSGetEnviron(); *env; ++env) {
        std::string_view entry(*env);
        const auto equals = entry.find('=');
        if (equals != entry.npos) variables.emplace(entry.substr(0, equals), entry.substr(equals + 1));
    }
    variables["PATH"] = wideToUtf8(cliSearchPath());
    for (const auto& [key, value] : overrides) {
        if (value.empty()) variables.erase(wideToUtf8(key));
        else variables[wideToUtf8(key)] = wideToUtf8(value);
    }
    std::vector<std::string> result;
    for (const auto& [key, value] : variables) result.push_back(key + "=" + value);
    return result;
}
std::vector<char*> pointers(std::vector<std::string>& strings) {
    std::vector<char*> result;
    for (auto& value : strings) result.push_back(value.data());
    result.push_back(nullptr);
    return result;
}
struct Pipe {
    int end[2]{-1, -1};
    bool open() { return pipe(end) == 0; }
    void closeEnd(int i) { if (end[i] >= 0) close(std::exchange(end[i], -1)); }
    ~Pipe() { closeEnd(0); closeEnd(1); }
};
struct Spawn {
    posix_spawnattr_t attrs{};
    posix_spawn_file_actions_t actions{};
    bool hasAttrs = posix_spawnattr_init(&attrs) == 0;
    bool hasActions = posix_spawn_file_actions_init(&actions) == 0;
    ~Spawn() {
        if (hasActions) posix_spawn_file_actions_destroy(&actions);
        if (hasAttrs) posix_spawnattr_destroy(&attrs);
    }
};
struct Child {
    pid_t pid{};
    bool reaped{};
    ~Child() {
        if (!pid) return;
        kill(-pid, SIGKILL);
        if (!reaped) while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    }
};
bool nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags != -1 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

// Consume complete JSON-RPC lines only. Notifications and unrelated IDs can arrive before either reply.
bool consumeReplies(std::string& bytes, int& expected, const RpcHandshake& rpc, const std::wstring& cwd,
                    std::string& outgoing, std::optional<std::string>& result) {
    size_t begin = 0;
    while (true) {
        const auto end = bytes.find('\n', begin);
        if (end == bytes.npos) break;
        Json reply;
        try { reply = Json::parse(std::string_view(bytes).substr(begin, end - begin)); }
        catch (const std::exception&) {}
        begin = end + 1;
        if (reply["method"].kind != Json::Null || reply["id"].number(-1) != expected) continue;
        const auto& answer = reply["result"];
        if (reply["error"].kind != Json::Null || answer.kind != Json::Object) return false;
        if (expected == 2) {
            result = answer.dump();
            return true;
        }
        auto next = rpc.next(answer, cwd);
        if (!next || next->size() >= 65536) return false;
        outgoing = std::move(*next);
        outgoing += '\n';
        expected = 2;
    }
    bytes.erase(0, begin);
    return true;
}
} // namespace

std::optional<std::string> runHiddenProcess(const std::wstring& cli, ProcessMode mode, const std::wstring& cwd,
                                            Environment env, const wchar_t* arguments, CancelToken stop,
                                            uint64_t deadline, const RpcHandshake* rpc) {
    if (cli.empty() || stop.stop_requested() || (deadline && steadyMillis() >= deadline)) return {};
    if (!deadline) deadline = steadyMillis() + (mode == ProcessMode::Usage ? 90000 : 600000);
    std::vector<std::string> args{wideToUtf8(cli)};
    // Callers pass fixed, whitespace-separated switches. The executable path and cwd are always separate.
    constexpr auto spaces = L" \t\n\r\f\v";
    std::wstring_view words(arguments);
    for (auto start = words.find_first_not_of(spaces); start != words.npos; start = words.find_first_not_of(spaces)) {
        words.remove_prefix(start);
        const auto end = words.find_first_of(spaces);
        args.push_back(wideToUtf8(words.substr(0, end)));
        if (end == words.npos) break;
        words.remove_prefix(end);
    }
    auto argv = pointers(args);
    auto variables = childEnvironment(env);
    auto envp = pointers(variables);
    Pipe input, output;
    Spawn spawn;
    if (!spawn.hasActions || !spawn.hasAttrs || !input.open() || !output.open() ||
        !nonblocking(input.end[1]) || !nonblocking(output.end[0]) ||
        fcntl(input.end[1], F_SETNOSIGPIPE, 1) == -1 ||
        posix_spawnattr_setflags(&spawn.attrs, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT) ||
        posix_spawnattr_setpgroup(&spawn.attrs, 0) ||
        posix_spawn_file_actions_adddup2(&spawn.actions, input.end[0], STDIN_FILENO) ||
        posix_spawn_file_actions_adddup2(&spawn.actions, output.end[1], STDOUT_FILENO) ||
        posix_spawn_file_actions_addopen(&spawn.actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0)) return {};
    if (!cwd.empty() && posix_spawn_file_actions_addchdir_np(&spawn.actions, wideToUtf8(cwd).c_str())) return {};
    Child child;
    pid_t pid;
    if (posix_spawn(&pid, args.front().c_str(), &spawn.actions, &spawn.attrs, argv.data(), envp.data())) return {};
    child.pid = pid;
    input.closeEnd(0);
    output.closeEnd(1);
    std::string outgoing, bytes;
    if (rpc) {
        if (rpc->initial.size() >= 65536) return {};
        outgoing = rpc->initial;
        outgoing += '\n';
    } else input.closeEnd(1);
    int expected = 1, status{};
    while (!stop.stop_requested()) {
        const auto now = steadyMillis();
        if (now >= deadline) return {};
        pollfd fds[]{{output.end[0], POLLIN, 0}, {outgoing.empty() ? -1 : input.end[1], POLLOUT, 0},
                     {stop.event(), POLLIN, 0}};
        const auto wait = static_cast<int>(std::min<uint64_t>(deadline - now, 25));
        if (poll(fds, 3, wait) < 0) {
            if (errno == EINTR) continue;
            return {};
        }
        if (stop.stop_requested()) return {};
        if (fds[1].revents) {
            const auto n = write(input.end[1], outgoing.data(), outgoing.size());
            if (n > 0) outgoing.erase(0, static_cast<size_t>(n));
            else if (errno != EINTR && errno != EAGAIN) return {};
        }
        if (fds[0].revents) {
            char chunk[8192];
            const auto n = read(output.end[0], chunk, sizeof(chunk));
            if (n < 0 && errno != EAGAIN && errno != EINTR) return {};
            if (n == 0) output.closeEnd(0);
            if (n > 0) {
                if (rpc || mode == ProcessMode::Usage) {
                    bytes.append(chunk, static_cast<size_t>(n));
                    if (bytes.size() > 4u * 1024 * 1024) return {};
                }
                if (rpc) {
                    std::optional<std::string> result;
                    if (!consumeReplies(bytes, expected, *rpc, cwd, outgoing, result)) return {};
                    if (result) return result;
                }
                continue; // Drain pending output, even if the child already exited.
            }
        }
        if (!child.reaped) {
            const auto finished = waitpid(pid, &status, WNOHANG);
            if (finished < 0 && errno != EINTR) return {};
            child.reaped = finished == pid;
        }
        if (!child.reaped) continue;
        if (rpc || !WIFEXITED(status) || WEXITSTATUS(status) != 0) return {};
        // A descendant may have written its last bytes between poll and waitpid.
        if (output.end[0] >= 0) {
            pollfd ready{output.end[0], POLLIN, 0};
            if (poll(&ready, 1, 0) > 0 && (ready.revents & POLLIN)) continue;
        }
        return bytes;
    }
    return {};
}

bool liveProcess(int64_t pid) {
    return pid > 0 && pid <= INT_MAX && (kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM);
}

} // namespace qg
