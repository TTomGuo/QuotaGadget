#include "Utf8.h"
#include "Error.h"

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {
namespace {
[[noreturn]] void invalidEncoding() {
    fail("Invalid Unicode text");
}
} // namespace

unsigned readUtf8Scalar(std::string_view text, size_t& offset) {
    const unsigned first = static_cast<unsigned char>(text[offset++]);
    if (first < 0x80) return first;
    if (first < 0xc2 || first > 0xf4) invalidEncoding();
    const unsigned tails = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    if (text.size() - offset < tails) invalidEncoding();
    unsigned code = first & (0x7f >> (tails + 1));
    for (unsigned i = 0; i < tails; ++i) {
        const unsigned byte = static_cast<unsigned char>(text[offset++]);
        if ((byte & 0xc0) != 0x80) invalidEncoding();
        code = (code << 6) | (byte & 0x3f);
    }
    if ((tails == 2 && code < 0x800) || (tails == 3 && code < 0x10000) ||
        (code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) invalidEncoding();
    return code;
}

std::wstring utf8ToWide(std::string_view text) {
    std::wstring result;
    result.reserve(text.size());
    size_t index = 0;
    while (index < text.size()) {
        auto code = readUtf8Scalar(text, index);
        if constexpr (sizeof(wchar_t) == 2) {
            if (code > 0xffff) {
                code -= 0x10000;
                result.push_back(static_cast<wchar_t>(0xd800 + (code >> 10)));
                code = 0xdc00 + (code & 0x3ff);
            }
        }
        result.push_back(static_cast<wchar_t>(code));
    }
    return result;
}

void appendUtf8Scalar(std::string& out, unsigned code) {
    if ((code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) invalidEncoding();
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
        return;
    }
    unsigned tails = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
    const unsigned lead = tails == 1 ? 0xc0 : tails == 2 ? 0xe0 : 0xf0;
    out.push_back(static_cast<char>(lead | (code >> (6 * tails))));
    while (tails) out.push_back(static_cast<char>(0x80 | ((code >> (6 * --tails)) & 0x3f)));
}

std::string wideToUtf8(std::wstring_view text) {
    std::string result;
    result.reserve(text.size());
    for (size_t index = 0; index < text.size(); ++index) {
        unsigned code = static_cast<unsigned>(text[index]);
        if constexpr (sizeof(wchar_t) == 2) {
            if (code >= 0xd800 && code <= 0xdbff) {
                if (++index == text.size()) invalidEncoding();
                const auto low = static_cast<unsigned>(text[index]);
                if (low < 0xdc00 || low > 0xdfff) invalidEncoding();
                code = 0x10000 + ((code - 0xd800) << 10) + low - 0xdc00;
            }
        }
        appendUtf8Scalar(result, code);
    }
    return result;
}

} // namespace qg
