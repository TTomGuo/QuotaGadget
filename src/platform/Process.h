// platform — Run a provider CLI with explicit environment overrides and optional line-delimited RPC.
// Worker thread. Process deadlines use the monotonic clock and all request views must survive the call.

#pragma once

#include "Handles.h"
#include "core/Json.h"
#include <exception>
#include <functional>
#include <initializer_list>
#include <optional>

namespace qg {

// Borrowed overrides apply only to the child. An empty value removes an inherited variable.
using Environment = std::initializer_list<std::pair<std::wstring_view, std::wstring_view>>;
// Usage captures up to 4 MiB of pending stdout. Login drains and discards it to avoid retaining secrets.
enum class ProcessMode { Usage, Login };

// One initialization reply (ID 1) authorizes one follow-up (ID 2). initial and the callable captures
// must survive the synchronous run. A missing next request aborts the protocol.
struct RpcHandshake {
    static constexpr unsigned lineCapacity = 65536; // Includes the terminating newline.
    std::string_view initial;
    std::function<std::optional<std::string>(const Json& result, const std::wstring& cwd)> next;
};

// Both hosts drain stdout in chunks. For RPC, keep only the incomplete line across reads.
struct ProcessOutput {
    ProcessMode mode;
    const RpcHandshake* rpc;
    std::string bytes{};
    int expected = 1;
    std::optional<std::string> result{};

    // False aborts the exchange. True with no result means more input is needed.
    template <class Send> bool consume(std::string_view chunk, const std::wstring& cwd, Send send) {
        if (!rpc && mode == ProcessMode::Login) return true;
        const auto previous = bytes.size();
        if (chunk.size() > 4u * 1024 * 1024 - previous) return false;
        bytes += chunk;
        if (!rpc) return true;
        // The previous fragment contained no newline. Search only the newly arrived suffix.
        size_t begin = 0;
        for (auto end = bytes.find('\n', previous); end != bytes.npos; end = bytes.find('\n', begin)) {
            const auto line = std::string_view(bytes).substr(begin, end - begin);
            begin = end + 1;
            Json reply;
            try {
                reply = Json::parse(line);
            } catch (const std::exception&) {
                continue;
            }
            if (reply["method"].kind != Json::Null || reply["id"].number(-1) != expected) continue;
            const auto& answer = reply["result"];
            if (reply["error"].kind != Json::Null || answer.kind != Json::Object) return false;
            if (expected == 2) {
                result = answer.dump();
                return true;
            }
            auto request = rpc->next(answer, cwd);
            if (!request || request->size() >= RpcHandshake::lineCapacity || !send(std::move(*request)))
                return false;
            expected = 2;
        }
        if (begin) bytes.erase(0, begin);
        return true;
    }
};

// Arguments are fixed CLI switches. Keep paths in cli, cwd or env. A zero deadline selects 90 seconds
// for usage or 600 for login. Otherwise pass an absolute steadyMillis() value. Failure, timeout and
// cancellation return nullopt. A successful login returns an engaged, empty string.
std::optional<std::string> runHiddenProcess(const std::wstring& cli, ProcessMode mode, const std::wstring& cwd,
                                            Environment env, const wchar_t* arguments, CancelToken stop,
                                            uint64_t deadline = 0, const RpcHandshake* rpc = nullptr);

// A liveness hint for daemon discovery. A PID alone does not establish process identity.
bool liveProcess(int64_t pid);

} // namespace qg
