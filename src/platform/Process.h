#pragma once

#include "Handles.h"
#include "core/Json.h"
#include <functional>
#include <initializer_list>
#include <optional>

namespace qg {

using Environment = std::initializer_list<std::pair<std::wstring_view, std::wstring_view>>;
enum class ProcessMode { Usage, Login };

struct RpcHandshake {
    std::string_view initial;
    std::function<std::optional<std::string>(const Json& result, const std::wstring& cwd)> next;
};

std::optional<std::string> runHiddenProcess(const std::wstring& cli, ProcessMode mode, const std::wstring& cwd,
                                            Environment env, const wchar_t* arguments, CancelToken stop,
                                            uint64_t deadline = 0, const RpcHandshake* rpc = nullptr);

bool liveProcess(int64_t pid);

} // namespace qg
