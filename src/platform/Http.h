#pragma once

#include "Handles.h"
#include "core/Json.h"
#include <exception>

namespace qg {

struct HttpReply {
    unsigned long status{};
    Json data;
};

struct RawHttpReply {
    unsigned long status{};
    std::string body;
    std::string finalUrl{};

    HttpReply json() const {
        if (status < 200 || status >= 300) return {status, {}};
        try {
            return {status, Json::parse(body)};
        } catch (const std::exception&) {
            return {};
        }
    }
};

// A zero byte limit requests only HEAD metadata, including the final URL after HTTPS redirects.
RawHttpReply httpsGetRaw(std::wstring_view url, const std::wstring& headers, size_t maxBytes, CancelToken stop,
                         int timeoutMs = 15000, int64_t totalBudgetMs = 60000);

HttpReply httpsRequest(const wchar_t* host, const std::wstring& path, const std::wstring& headers,
                       const std::string& body, CancelToken stop);
HttpReply loopbackRequest(unsigned short port, bool tls, const std::wstring& path, const std::wstring& headers,
                          const std::string& body, CancelToken stop);

} // namespace qg
