#pragma once

#include "Handles.h"
#include "core/Json.h"
#include <exception>
#include <functional>
#include <initializer_list>
#include <optional>

namespace qg {

using Environment = std::initializer_list<std::pair<std::wstring_view, std::wstring_view>>;
enum class ProcessMode { Usage, Login };

struct RpcHandshake {
    std::string_view initial;
    std::function<std::optional<std::string>(const Json& result, const std::wstring& cwd)> next;

    // Drain complete lines in one pass. A matching initialization reply advances the
    // handshake exactly once; unrelated notifications and fragmented lines do not.
    template <class Send>
    bool consume(std::string& bytes, int& expected, const std::wstring& cwd, Send send,
                 std::optional<std::string>& result) const {
        size_t begin = 0;
        for (auto end = bytes.find('\n'); end != bytes.npos; end = bytes.find('\n', begin)) {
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
            auto request = next(answer, cwd);
            if (!request || request->size() >= 65536 || !send(std::move(*request))) return false;
            expected = 2;
        }
        bytes.erase(0, begin);
        return true;
    }
};

std::optional<std::string> runHiddenProcess(const std::wstring& cli, ProcessMode mode, const std::wstring& cwd,
                                            Environment env, const wchar_t* arguments, CancelToken stop,
                                            uint64_t deadline = 0, const RpcHandshake* rpc = nullptr);

bool liveProcess(int64_t pid);

} // namespace qg
