// platform — Perform a single bounded WinHTTP exchange per call.
// Worker thread. Session, connection and request handles unwind in reverse order on every exit.

#include "Http.h"
#include "core/Core.h"
#include <winhttp.h>

namespace qg {

namespace {
using WinHttpHandle = UniqueHandle<HINTERNET, WinHttpCloseHandle>;

RawHttpReply transportFailure() {
    return RawHttpReply::failed(GetLastError() == ERROR_WINHTTP_TIMEOUT ? HttpFailure::Timeout
                                                                        : HttpFailure::Network);
}

RawHttpReply request(const wchar_t* host, const std::wstring& path, const std::wstring& headers,
                     const std::string& body, CancelToken stop, INTERNET_PORT port = 443, bool tls = true,
                     bool local = false, bool redirects = false, size_t cap = 4 * 1024 * 1024, int timeout = 8000,
                     int64_t budget = 20000) {
    const auto deadline = steadyMillis() + budget;
    // The daemon is the sole plain-HTTP exception. Never follow a redirect carrying provider headers.
    if (stop.stop_requested()) return RawHttpReply::failed(HttpFailure::Cancelled);
    if (!local && !tls) return {};
    WinHttpHandle session{WinHttpOpen(L"QuotaGadget/1",
                                      local ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value || !WinHttpSetTimeouts(session.value, timeout, timeout, timeout, timeout))
        return transportFailure();
    WinHttpHandle conn{WinHttpConnect(session.value, host, port, 0)};
    if (!conn.value) return transportFailure();
    const auto method = cap == 0 ? L"HEAD" : body.empty() ? L"GET" : L"POST";
    WinHttpHandle req{WinHttpOpenRequest(conn.value, method, path.c_str(), nullptr, nullptr, nullptr,
                                         tls ? WINHTTP_FLAG_SECURE : 0)};
    if (!req) return transportFailure();
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (redirects && !WinHttpSetOption(req.value, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)))
        return transportFailure();
    DWORD off =
        (redirects ? 0 : WINHTTP_DISABLE_REDIRECTS) | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(req.value, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off))) return transportFailure();
    if (local && tls) {
        // The loopback daemon signs its own certificate. Keep expiry and hostname validation.
        DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA;
        if (!WinHttpSetOption(req.value, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags)))
            return transportFailure();
    }
    auto size = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(req.value, headers.c_str(), static_cast<DWORD>(headers.size()),
                            body.empty() ? nullptr : const_cast<char*>(body.data()), size, size, 0))
        // WinHTTP can report either connect failure or timeout for a closed loopback port.
        // Only a dispatched local RPC can time out waiting for a reply.
        return local ? RawHttpReply::failed(HttpFailure::Network) : transportFailure();
    if (stop.stop_requested()) return RawHttpReply::failed(HttpFailure::Cancelled);
    if (!WinHttpReceiveResponse(req.value, nullptr)) return transportFailure();
    RawHttpReply reply;
    DWORD bytes = sizeof(reply.status);
    if (!WinHttpQueryHeaders(req.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                             &reply.status, &bytes, nullptr))
        return transportFailure();
    if (reply.status < 200 || reply.status >= 300) return reply;
    if (cap == 0) {
        bytes = 0;
        if (WinHttpQueryOption(req.value, WINHTTP_OPTION_URL, nullptr, &bytes) ||
            GetLastError() != ERROR_INSUFFICIENT_BUFFER || !bytes)
            return transportFailure();
        std::wstring url(bytes / sizeof(wchar_t), L'\0');
        if (!WinHttpQueryOption(req.value, WINHTTP_OPTION_URL, url.data(), &bytes)) return transportFailure();
        reply.finalUrl = wideToUtf8(url.c_str());
        return reply;
    }
    char chunk[8192];
    do {
        if (stop.stop_requested()) return RawHttpReply::failed(HttpFailure::Cancelled);
        if (steadyMillis() >= deadline) return RawHttpReply::failed(HttpFailure::Timeout);
        if (!WinHttpReadData(req.value, chunk, sizeof(chunk), &bytes)) return transportFailure();
        if (bytes > cap - reply.body.size()) return RawHttpReply::failed(HttpFailure::InvalidResponse);
        reply.body.append(chunk, bytes);
    } while (bytes);
    return reply;
}
} // namespace

RawHttpReply httpsGetRaw(std::wstring_view url, const std::wstring& headers, size_t cap, CancelToken stop,
                         int timeout, int64_t budget) {
    if (!url.starts_with(L"https://")) return {};
    // WinHttpCrackUrl borrows spans inside url. A host span need not be null terminated.
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.data(), static_cast<DWORD>(url.size()), 0, &parts)) return {};
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    return request(std::wstring(parts.lpszHostName, parts.dwHostNameLength).c_str(), path, headers, {}, stop,
                   parts.nPort, true, false, true, cap, timeout, budget);
}

HttpReply httpsRequest(const wchar_t* host, const std::wstring& path, const std::wstring& headers,
                       const std::string& body, CancelToken stop) {
    return request(host, path, headers, body, stop).json();
}

HttpReply loopbackRequest(unsigned short port, bool tls, const std::wstring& path, const std::wstring& headers,
                          const std::string& body, CancelToken stop) {
    return request(L"127.0.0.1", path, headers, body, stop, port, tls, true, false, 4 * 1024 * 1024, 1500, 4000)
        .json();
}

} // namespace qg
