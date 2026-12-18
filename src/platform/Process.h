// platform — Run a provider CLI with explicit environment overrides and optional line-delimited RPC.
// Worker thread. Process deadlines use the monotonic clock and all request views must survive the call.

#pragma once

#include "Handles.h"
#include "core/Json.h"
#include <algorithm>
#include <exception>
#include <functional>
#include <initializer_list>
#include <optional>

namespace qg {

// Borrowed overrides apply only to the child. An empty value removes an inherited variable.
using Environment = std::initializer_list<std::pair<std::wstring_view, std::wstring_view>>;
// Ordinary usage captures up to 4 MiB in total. RPC caps each line including LF. Login discards stdout.
enum class ProcessMode { Usage, Login };

enum class ProcessStatus { Success, NotFound, Timeout, Cancelled, Failed, InvalidData };

// Only success carries stdout. A successful login has an empty payload.
struct ProcessResult {
    ProcessStatus status{ProcessStatus::Failed};
    std::string output{};

    explicit operator bool() const { return status == ProcessStatus::Success; }
};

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
    ProcessStatus failure{ProcessStatus::InvalidData};

    // A clean exit without the matching RPC answer is an incomplete protocol response.
    ProcessResult finish(bool success) {
        if (!success) return {};
        if (rpc) return {ProcessStatus::InvalidData};
        return {ProcessStatus::Success, std::move(bytes)};
    }

    // False aborts the exchange. True with no result means more input is needed.
    template <class Send> bool consume(std::string_view chunk, const std::wstring& cwd, Send send) {
        if (!rpc && mode == ProcessMode::Login) return true;
        constexpr size_t limit = 4u * 1024 * 1024;
        const auto readSize = chunk.size();
        while (!chunk.empty()) {
            const auto end = rpc ? chunk.find('\n') : chunk.npos;
            const auto count = end == chunk.npos ? chunk.size() : end + 1;
            if (count > limit - bytes.size()) return false;
            if (end == chunk.npos) {
                // Allow for a full pipe read even if this fragment followed a complete line.
                if (rpc && bytes.size() + count > bytes.capacity()) {
                    const auto capacity = std::max(bytes.size() + readSize, 2 * bytes.capacity());
                    bytes.reserve(std::min(limit, capacity));
                }
                bytes += chunk;
                return true;
            }
            // Charge only this line. A following reply in the same pipe read has its own allowance.
            auto line = chunk.substr(0, end);
            chunk.remove_prefix(count);
            if (!bytes.empty()) {
                bytes += line;
                line = bytes;
            }
            Json reply;
            try {
                reply = Json::parse(line);
            } catch (const std::exception&) {
                bytes.clear();
                continue;
            }
            bytes.clear();
            if (reply["method"].kind != Json::Null || reply["id"].number(-1) != expected) continue;
            const auto& answer = reply["result"];
            if (reply["error"].kind != Json::Null) {
                failure = ProcessStatus::Failed;
                return false;
            }
            if (answer.kind != Json::Object) return false;
            if (expected == 2) {
                result = answer.dump();
                return true;
            }
            auto request = rpc->next(answer, cwd);
            if (!request || request->size() >= RpcHandshake::lineCapacity || !send(std::move(*request))) {
                failure = ProcessStatus::Failed;
                return false;
            }
            expected = 2;
        }
        return true;
    }
};

// Arguments are fixed CLI switches. Keep paths in cli, cwd or env. A zero deadline selects 90 seconds
// for usage or 600 for login. Otherwise pass an absolute steadyMillis() value.
ProcessResult runHiddenProcess(const std::wstring& cli, ProcessMode mode, const std::wstring& cwd, Environment env,
                               const wchar_t* arguments, CancelToken stop, uint64_t deadline = 0,
                               const RpcHandshake* rpc = nullptr);

// A liveness hint for daemon discovery. A PID alone does not establish process identity.
bool liveProcess(int64_t pid);

} // namespace qg
