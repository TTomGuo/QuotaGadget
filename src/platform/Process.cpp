// platform — Confine Windows CLI descendants and exchange bounded pipe messages.
// A worker owns the job object and child handles. Cancellation wakes the wait without touching the UI.

#include "Process.h"
#include "FileSystem.h"
#include "core/Core.h"
#include <algorithm>

namespace qg {

namespace {
std::wstring childEnvironment(Environment overrides, std::wstring_view batchPath) {
    if (!overrides.size() && batchPath.empty()) return {};
    UniqueHandle<LPWCH, FreeEnvironmentStringsW> all(GetEnvironmentStringsW());
    if (!all) fail("Environment unavailable");

    // A Windows environment block is sorted by ordinal, case-insensitive variable name.
    const auto less = [](std::wstring_view left, std::wstring_view right) {
        return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                    static_cast<int>(right.size()), TRUE) == CSTR_LESS_THAN;
    };
    using Variable = Environment::value_type;
    std::vector<Variable> vars;
    const auto assign = [&](std::wstring_view key, std::wstring_view value, bool remove = false) {
        const auto pos = std::ranges::lower_bound(vars, key, less, &Variable::first);
        if (pos == vars.end() || less(key, pos->first)) {
            if (!remove) vars.emplace(pos, key, value);
        } else if (remove)
            vars.erase(pos);
        else
            pos->second = value;
    };
    for (auto cursor = all.value; *cursor; cursor += wcslen(cursor) + 1) {
        const std::wstring_view entry(cursor);
        const auto split = entry.find(L'=', 1); // Drive-local entries start with '='.
        if (split != entry.npos) assign(entry.substr(0, split), entry.substr(split + 1));
    }
    for (const auto& [key, value] : overrides)
        assign(key, value, value.empty());
    if (!batchPath.empty()) assign(L"QuotaGadgetCli", batchPath);
    std::wstring block;
    for (const auto& [key, value] : vars) {
        block += key;
        block.push_back(L'=');
        block += value;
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

bool sendLine(HANDLE pipe, std::string line) {
    line.push_back('\n');
    DWORD sent{};
    // Each request fits the requested pipe capacity and follows the previous reply.
    return line.size() <= RpcHandshake::lineCapacity &&
           WriteFile(pipe, line.data(), static_cast<DWORD>(line.size()), &sent, nullptr) && sent == line.size();
}
} // namespace

ProcessResult runHiddenProcess(const std::wstring& cli, ProcessMode mode, const std::wstring& cwd, Environment env,
                               const wchar_t* arguments, CancelToken stop, uint64_t deadline,
                               const RpcHandshake* rpc) {
    if (stop.stop_requested()) return {ProcessStatus::Cancelled};
    if (cli.empty()) return {ProcessStatus::NotFound};
    if (deadline && steadyMillis() >= deadline) return {ProcessStatus::Timeout};
    auto exe = cli;
    auto cmd = joinText({L"\"", exe, L"\" ", arguments});
    const bool batch = equalPath(fileExtension(cli), L".cmd");
    if (batch) {
        if (!fileExists(cli)) return {ProcessStatus::NotFound};
        wchar_t sys[MAX_PATH]{};
        const auto length = GetSystemDirectoryW(sys, MAX_PATH);
        if (!length || length >= MAX_PATH) return {};
        exe = joinPath(sys, L"cmd.exe");
        cmd = joinText({L"\"", exe, L"\" /d /v:off /s /c \"\"%QuotaGadgetCli%\" ", arguments, L"\""});
    }
    auto block = childEnvironment(env, batch ? std::wstring_view(cli) : std::wstring_view{});
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    KernelHandle in, writer, reader, out,
        errors(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &attrs, OPEN_EXISTING, 0,
                           nullptr));
    if (errors.value == INVALID_HANDLE_VALUE ||
        !CreatePipe(&in.value, &writer.value, &attrs, RpcHandshake::lineCapacity) ||
        !CreatePipe(&reader.value, &out.value, &attrs, RpcHandshake::lineCapacity) ||
        !SetHandleInformation(writer.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(reader.value, HANDLE_FLAG_INHERIT, 0))
        return {};
    // Limit inheritance to these three handles. Another worker holding a pipe end can suppress EOF.
    HANDLE inherited[]{in.value, out.value, errors.value};
    AttributeList allowed;
    if (!allowed.setHandles(inherited)) return {};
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
        return {};
    PROCESS_INFORMATION pi{};
    // Contain the suspended child before it can spawn descendants outside the kill-on-close job.
    const DWORD flags =
        CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT;
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags,
                        block.empty() ? nullptr : block.data(), cwd.empty() ? nullptr : cwd.c_str(),
                        &si.StartupInfo, &pi)) {
        const auto error = GetLastError();
        return {error == ERROR_FILE_NOT_FOUND || (error == ERROR_PATH_NOT_FOUND && !fileExists(cli))
                    ? ProcessStatus::NotFound
                    : ProcessStatus::Failed};
    }
    KernelHandle process(pi.hProcess), thread(pi.hThread);
    if (!AssignProcessToJobObject(job.value, process.value)) {
        TerminateProcess(process.value, 1);
        return {};
    }
    if (ResumeThread(thread.value) == static_cast<DWORD>(-1)) return {};
    in.close();
    out.close();
    errors.close();
    if (rpc) {
        if (!sendLine(writer.value, std::string(rpc->initial))) return {};
    } else
        writer.close();

    ProcessOutput output{mode, rpc};
    const auto send = [&](std::string line) { return sendLine(writer.value, std::move(line)); };
    if (!deadline) {
        const auto seconds = mode == ProcessMode::Usage ? 90 : 600;
        deadline = steadyMillis() + static_cast<uint64_t>(seconds) * 1000;
    }
    while (!stop.stop_requested() && steadyMillis() < deadline) {
        DWORD available{};
        if (!PeekNamedPipe(reader.value, nullptr, 0, nullptr, &available, nullptr)) {
            if (GetLastError() != ERROR_BROKEN_PIPE) return {};
            available = 0;
        }
        if (available) {
            char bytes[8192];
            DWORD n{};
            if (!ReadFile(reader.value, bytes, (std::min)(available, static_cast<DWORD>(sizeof(bytes))), &n,
                          nullptr))
                return {};
            if (!output.consume({bytes, n}, cwd, send)) return {output.failure};
            if (output.result) return {ProcessStatus::Success, std::move(*output.result)};
            continue;
        }
        const HANDLE events[]{process.value, stop.event()};
        const auto wait = WaitForMultipleObjects(stop.event() ? 2 : 1, events, FALSE, 25);
        if (wait == WAIT_OBJECT_0 + 1) return {ProcessStatus::Cancelled};
        if (wait == WAIT_FAILED) return {};
        if (wait == WAIT_OBJECT_0) {
            if (PeekNamedPipe(reader.value, nullptr, 0, nullptr, &available, nullptr) && available) continue;
            DWORD code{};
            return output.finish(GetExitCodeProcess(process.value, &code) && code == 0);
        }
    }
    return {stop.stop_requested() ? ProcessStatus::Cancelled : ProcessStatus::Timeout};
}

bool liveProcess(int64_t pid) {
    KernelHandle process(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    return process && WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT;
}

} // namespace qg
