// platform — Bounded synchronous transports for provider requests, loopback RPC and updates.
// Worker calls borrow the cancellation source until return. Deadlines and timeouts use milliseconds.

#pragma once

#include "Handles.h"
#include "core/Json.h"
#include <exception>

namespace qg {

// No OS messages or remote error text cross the transport boundary.
enum class HttpFailure { None, Network, Timeout, InvalidResponse, Cancelled };

// Status zero means no usable reply. Non-2xx responses keep the HTTP status and carry null data.
struct HttpReply {
    unsigned long status{};
    Json data;
    HttpFailure failure{};
};

// Owns the received bytes or the final HEAD URL. A failed download never exposes partial bytes.
struct RawHttpReply {
    unsigned long status{};
    std::string body;
    std::string finalUrl{};
    HttpFailure failure{};

    static RawHttpReply failed(HttpFailure cause) { return {0, {}, {}, cause}; }

    HttpReply json() const {
        if (!status) return {0, {}, failure == HttpFailure::None ? HttpFailure::Network : failure};
        if (status < 200 || status >= 300) return {status, {}};
        try {
            return {status, Json::parse(body)};
        } catch (const std::exception&) {
            return {0, {}, HttpFailure::InvalidResponse};
        }
    }
};

// Update downloads require HTTPS. A zero limit requests HEAD and its final URL after redirects.
// Otherwise maxBytes bounds the response body. Check cancellation between blocking operations.
RawHttpReply httpsGetRaw(std::wstring_view url, const std::wstring& headers, size_t maxBytes, CancelToken stop,
                         int timeoutMs = 15000, int64_t totalBudgetMs = 60000);

// Provider calls use HTTPS and disallow redirects. An empty body selects GET, otherwise POST.
HttpReply httpsRequest(const wchar_t* host, const std::wstring& path, const std::wstring& headers,
                       const std::string& body, CancelToken stop);
// Only the local daemon may use HTTP or a locally signed TLS certificate. The host is fixed to 127.0.0.1.
HttpReply loopbackRequest(unsigned short port, bool tls, const std::wstring& path, const std::wstring& headers,
                          const std::string& body, CancelToken stop);

} // namespace qg
