// core — Validate encoding and calendar fields before producing portable values.
// Any thread. UTC arithmetic is independent of the host's time zone and local calendar range.

#include "Core.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <stdexcept>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {

namespace {
[[noreturn]] void invalidEncoding() {
    fail("Invalid Unicode text");
}
} // namespace

void fail(const char* message) {
    throw std::runtime_error(message);
}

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
    // Reject overlong encodings and non-scalars before they reach native wide strings.
    if ((tails == 2 && code < 0x800) || (tails == 3 && code < 0x10000) || (code >= 0xd800 && code <= 0xdfff) ||
        code > 0x10ffff)
        invalidEncoding();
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
    while (tails)
        out.push_back(static_cast<char>(0x80 | ((code >> (6 * --tails)) & 0x3f)));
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

int64_t parseIsoTimestamp(std::string_view text) {
    using namespace std::chrono;
    if (text.size() < 19 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' ||
        text[16] != ':')
        return 0;
    const auto decimal = [&](size_t start, size_t count) {
        const char* end = text.data() + start + count;
        unsigned value{};
        const auto parsed = std::from_chars(text.data() + start, end, value);
        return parsed.ec == std::errc{} && parsed.ptr == end ? static_cast<int>(value) : -1;
    };
    const int yearValue = decimal(0, 4);
    const year_month_day date{year(yearValue), month(static_cast<unsigned>(decimal(5, 2))),
                              day(static_cast<unsigned>(decimal(8, 2)))};
    const auto hour = decimal(11, 2);
    const auto minute = decimal(14, 2);
    const auto second = decimal(17, 2);
    if (yearValue < 1601 || !date.ok() || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 ||
        second > 59)
        return 0;
    size_t pos = 19;
    if (pos < text.size() && text[pos] == '.') {
        const auto first = ++pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9')
            ++pos;
        if (pos == first) return 0;
    }
    int offset = 0;
    const auto zone = text.substr(pos);
    if (!zone.empty() && zone != "Z") {
        if (zone.size() != 6 || (zone[0] != '+' && zone[0] != '-') || zone[3] != ':') return 0;
        const auto hours = decimal(pos + 1, 2);
        const auto minutes = decimal(pos + 4, 2);
        if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) return 0;
        offset = (hours * 3600 + minutes * 60) * (zone[0] == '+' ? 1 : -1);
    }
    return duration_cast<seconds>(sys_days(date).time_since_epoch()).count() + hour * 3600 + minute * 60 + second -
           offset;
}

std::string formatIsoTimestamp(int64_t epoch) {
    using namespace std::chrono;
    // Check bounds before the chrono conversion. An arbitrary cached epoch can exceed the calendar range.
    if (epoch < -11644473600LL || epoch > 253402300799LL) return {};
    const sys_seconds instant{seconds(epoch)};
    const auto midnight = floor<days>(instant);
    const year_month_day date{midnight};
    const hh_mm_ss time{instant - midnight};
    // The checked calendar range guarantees four year digits and two at most for each other field.
    std::string result = "0000-00-00T00:00:00Z";
    std::to_chars(result.data(), result.data() + 4, static_cast<int>(date.year()));
    const auto pair = [&](size_t at, unsigned value) {
        result[at] = static_cast<char>('0' + value / 10);
        result[at + 1] = static_cast<char>('0' + value % 10);
    };
    pair(5, static_cast<unsigned>(date.month()));
    pair(8, static_cast<unsigned>(date.day()));
    pair(11, static_cast<unsigned>(time.hours().count()));
    pair(14, static_cast<unsigned>(time.minutes().count()));
    pair(17, static_cast<unsigned>(time.seconds().count()));
    return result;
}

namespace {
bool digit(char ch) {
    return ch >= '0' && ch <= '9';
}

bool numeric(std::string_view id) {
    return !id.empty() && std::ranges::all_of(id, digit);
}

bool validNumber(std::string_view id) {
    return numeric(id) && (id.size() == 1 || id.front() != '0');
}

std::string_view take(std::string_view& rest, char separator) {
    const auto end = rest.find(separator);
    const auto head = rest.substr(0, end);
    rest = end == rest.npos ? std::string_view{} : rest.substr(end + 1);
    return head;
}

bool validList(std::string_view ids, bool prerelease) {
    if (ids.empty() || ids.back() == '.') return false;
    while (!ids.empty()) {
        const auto id = take(ids, '.');
        if (id.empty() || !std::ranges::all_of(id, [](char ch) {
                return digit(ch) || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '-';
            }))
            return false;
        if (prerelease && id.size() > 1 && id.front() == '0' && numeric(id)) return false;
    }
    return true;
}

// Validated numeric identifiers have no leading zeroes. Length and byte order avoid integer overflow.
int numberOrder(std::string_view leftVersion, std::string_view rightVersion) {
    if (leftVersion.size() != rightVersion.size()) return leftVersion.size() < rightVersion.size() ? -1 : 1;
    return leftVersion.compare(rightVersion);
}
} // namespace

namespace appUpdate {
bool validSemVer(std::string_view version) {
    const bool hasMetadata = version.find('+') != version.npos;
    const auto coreAndPre = take(version, '+');
    if (hasMetadata && !validList(version, false)) return false;
    auto prerelease = coreAndPre;
    auto core = take(prerelease, '-');
    if (core.size() != coreAndPre.size() && !validList(prerelease, true)) return false;
    return validNumber(take(core, '.')) && validNumber(take(core, '.')) && validNumber(core);
}

int compareSemVer(std::string_view leftVersion, std::string_view rightVersion) {
    leftVersion = take(leftVersion, '+');
    rightVersion = take(rightVersion, '+');
    auto leftCore = take(leftVersion, '-');
    auto rightCore = take(rightVersion, '-');
    while (!leftCore.empty()) {
        if (const int order = numberOrder(take(leftCore, '.'), take(rightCore, '.'))) return order;
    }
    if (leftVersion.empty() || rightVersion.empty())
        return static_cast<int>(leftVersion.empty()) - static_cast<int>(rightVersion.empty());
    while (!leftVersion.empty() && !rightVersion.empty()) {
        const auto left = take(leftVersion, '.'), right = take(rightVersion, '.');
        const bool leftNumeric = numeric(left), rightNumeric = numeric(right);
        if (leftNumeric != rightNumeric) return leftNumeric ? -1 : 1;
        if (const int order = leftNumeric ? numberOrder(left, right) : left.compare(right)) return order;
    }
    return static_cast<int>(rightVersion.empty()) - static_cast<int>(leftVersion.empty());
}

int64_t initialDue(int64_t now, int64_t lastCheck, int64_t retry) {
    const auto first = afterSeconds(now, startupDelay);
    if (retry) return std::clamp(retry, first, afterSeconds(now, retryInterval));
    if (!lastCheck || lastCheck > now || elapsedSeconds(now, lastCheck) >= interval) return first;
    return afterSeconds(lastCheck, interval);
}
} // namespace appUpdate

} // namespace qg
