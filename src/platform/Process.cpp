#include "Process.h"
#include "FileSystem.h"
#include "core/Error.h"
#include "core/Json.h"
#include <algorithm>
#include <exception>

namespace qg {

namespace {
std::wstring childEnvironment(Environment overrides, std::wstring_view batchPath) {
    if (!overrides.size() && batchPath.empty()) return {};
    wchar_t* all = GetEnvironmentStringsW();
    if (!all) fail("Environment unavailable");
    struct Free {
        wchar_t* p;
        ~Free() { FreeEnvironmentStringsW(p); }
    } free{all};
    std::vector<Environment::value_type> vars;
    const auto compare = [](std::wstring_view a, std::wstring_view b) {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()),
                                    TRUE);
    };
    const auto assign = [&](std::wstring_view key, std::wstring_view value, bool remove) {
        const auto where = std::lower_bound(vars.begin(), vars.end(), key, [&](const auto& pair, const auto& k) {
            return compare(pair.first, k) == CSTR_LESS_THAN;
        });
        const bool found = where != vars.end() && compare(where->first, key) == CSTR_EQUAL;
        if (remove) {
            if (found) vars.erase(where);
        } else if (found) {
            where->second = value;
        } else {
            vars.emplace(where, key, value);
        }
    };
    for (auto p = all; *p; p += wcslen(p) + 1) {
        const std::wstring_view entry(p);
        const auto split = entry.find(L'=', 1);
        if (split != entry.npos) assign(entry.substr(0, split), entry.substr(split + 1), false);
    }
    for (const auto& [key, value] : overrides) assign(key, value, value.empty());
    if (!batchPath.empty()) assign(L"QuotaGadgetCli", batchPath, false);
    std::wstring block;
    for (const auto& [k, v] : vars) {
        block += k;
        block.push_back(L'=');
        block += v;
        block.push_back(0);
    }
    if (block.empty()) block.push_back(0);
    block.push_back(0);
    return block;
}
struct AttributeList {
    std::string bytes;
    PPROC_THREAD_ATTRIBUTE_LIST list{};
    ~AttributeList() {
        if (list) DeleteProcThreadAttributeList(list);
    }
    bool setHandles(HANDLE (&handles)[3]) {
        SIZE_T size{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        bytes.resize(size);
        auto buffer = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if (!InitializeProcThreadAttributeList(buffer, 1, 0, &size)) return false;
        list = buffer;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles),
                                         nullptr, nullptr) != FALSE;
    }
};
std::optional<Json> reply(std::string_view line, int id) {
    try {
        auto j = Json::parse(line);
        if (j["id"].number(-1) == id && j["method"].kind == Json::Null) {
            if (j["error"].kind != Json::Null) return Json{};
            return j["result"];
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}
bool sendLine(HANDLE pipe, std::string line) {
    line.push_back('\n');
    DWORD sent{};
    // Each request fits the requested pipe capacity and follows the previous reply.
    return line.size() <= 65536 && WriteFile(pipe, line.data(), static_cast<DWORD>(line.size()), &sent, nullptr) &&
           sent == line.size();
}
} // namespace

std::optional<std::string> runHiddenProcess(const std::wstring& cli, ProcessMode mode, const std::wstring& cwd,
                                            Environment env, const wchar_t* arguments, CancelToken stop,
                                            uint64_t deadline, const RpcHandshake* rpc) {
    if (cli.empty() || stop.stop_requested() || (deadline != 0 && steadyMillis() >= deadline))
        return std::nullopt;
    auto exe = cli;
    auto cmd = joinText({L"\"", exe, L"\" ", arguments});
    const bool batch = equalPath(fileExtension(cli), L".cmd");
    if (batch) {
        wchar_t sys[MAX_PATH]{};
        if (!GetSystemDirectoryW(sys, MAX_PATH)) return std::nullopt;
        exe = joinPath(sys, L"cmd.exe");
        cmd = joinText({L"\"", exe, L"\" /d /v:off /s /c \"\"%QuotaGadgetCli%\" ", arguments, L"\""});
    }
    auto block = childEnvironment(env, batch ? std::wstring_view(cli) : std::wstring_view{});
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    KernelHandle in, writer, reader, out,
        errors(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &attrs, OPEN_EXISTING, 0,
                           nullptr));
    if (errors.value == INVALID_HANDLE_VALUE || !CreatePipe(&in.value, &writer.value, &attrs, 65536) ||
        !CreatePipe(&reader.value, &out.value, &attrs, 65536) ||
        !SetHandleInformation(writer.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(reader.value, HANDLE_FLAG_INHERIT, 0))
        return std::nullopt;
    HANDLE inherited[]{in.value, out.value, errors.value};
    AttributeList allowed;
    if (!allowed.setHandles(inherited)) return std::nullopt;
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in.value;
    si.StartupInfo.hStdOutput = out.value;
    si.StartupInfo.hStdError = errors.value;
    si.lpAttributeList = allowed.list;
    KernelHandle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value ||
        !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return std::nullopt;
    PROCESS_INFORMATION pi{};
    const DWORD flags =
        CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT;
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags,
                        block.empty() ? nullptr : block.data(), cwd.empty() ? nullptr : cwd.c_str(),
                        &si.StartupInfo, &pi))
        return std::nullopt;
    KernelHandle process(pi.hProcess), thread(pi.hThread);
    if (!AssignProcessToJobObject(job.value, process.value)) {
        TerminateProcess(process.value, 1);
        return std::nullopt;
    }
    if (ResumeThread(thread.value) == static_cast<DWORD>(-1)) return std::nullopt;
    in.close();
    out.close();
    errors.close();
    if (rpc) {
        if (!sendLine(writer.value, std::string(rpc->initial))) return std::nullopt;
    } else
        writer.close();

    std::string buffer;
    int expected = 1;
    if (!deadline) {
        const auto seconds = mode == ProcessMode::Usage ? 90 : 600;
        deadline = steadyMillis() + static_cast<uint64_t>(seconds) * 1000;
    }
    while (!stop.stop_requested() && steadyMillis() < deadline) {
        DWORD available{};
        if (!PeekNamedPipe(reader.value, nullptr, 0, nullptr, &available, nullptr)) {
            if (GetLastError() != ERROR_BROKEN_PIPE) return std::nullopt;
            available = 0;
        }
        if (available) {
            char bytes[8192];
            DWORD n{};
            if (!ReadFile(reader.value, bytes, (std::min)(available, static_cast<DWORD>(sizeof(bytes))), &n,
                          nullptr))
                return std::nullopt;
            if (rpc || mode == ProcessMode::Usage) {
                if (buffer.size() + n > 4u * 1024 * 1024) return std::nullopt;
                buffer.append(bytes, n);
            }
            if (rpc) {
                size_t end;
                while ((end = buffer.find('\n')) != buffer.npos) {
                    auto result = reply(std::string_view(buffer).substr(0, end), expected);
                    buffer.erase(0, end + 1);
                    if (!result) continue;
                    if (result->kind != Json::Object) return std::nullopt;
                    if (expected == 2) return result->dump();
                    const auto next = rpc->next(*result, cwd);
                    if (!next || !sendLine(writer.value, *next)) return std::nullopt;
                    expected = 2;
                }
            }
            continue;
        }
        const HANDLE events[]{process.value, stop.event()};
        const auto wait = WaitForMultipleObjects(stop.event() ? 2 : 1, events, FALSE, 25);
        if (wait == WAIT_OBJECT_0 + 1) return std::nullopt;
        if (wait == WAIT_FAILED) return std::nullopt;
        if (wait == WAIT_OBJECT_0) {
            if (PeekNamedPipe(reader.value, nullptr, 0, nullptr, &available, nullptr) && available) continue;
            DWORD code{};
            if (rpc || !GetExitCodeProcess(process.value, &code) || code != 0) return std::nullopt;
            return buffer;
        }
    }
    return std::nullopt;
}

bool liveProcess(int64_t pid) {
    KernelHandle process(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    return process && WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT;
}

} // namespace qg
