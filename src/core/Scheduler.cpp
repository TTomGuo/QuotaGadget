#include "Scheduler.h"
#include <algorithm>
#include <cmath>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {

namespace {
bool digit(char c) {
    return c >= '0' && c <= '9';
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
        if (id.empty() || !std::ranges::all_of(id, [](char c) {
                return digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-';
            }))
            return false;
        if (prerelease && numeric(id) && !validNumber(id)) return false;
    }
    return true;
}
int numberOrder(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return a.compare(b);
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

int compareSemVer(std::string_view a, std::string_view b) {
    a = take(a, '+');
    b = take(b, '+');
    auto aCore = take(a, '-');
    auto bCore = take(b, '-');
    while (!aCore.empty()) {
        if (const int order = numberOrder(take(aCore, '.'), take(bCore, '.'))) return order;
    }
    if (a.empty() || b.empty()) return static_cast<int>(a.empty()) - static_cast<int>(b.empty());
    while (!a.empty() && !b.empty()) {
        const auto left = take(a, '.'), right = take(b, '.');
        const bool leftNumeric = numeric(left), rightNumeric = numeric(right);
        if (leftNumeric != rightNumeric) return leftNumeric ? -1 : 1;
        if (const int order = leftNumeric ? numberOrder(left, right) : left.compare(right)) return order;
    }
    return static_cast<int>(b.empty()) - static_cast<int>(a.empty());
}
int64_t initialDue(int64_t now, int64_t lastCheck, int64_t retry) {
    if (retry) return std::clamp(retry, now + startupDelay, now + retryInterval);
    if (!lastCheck || lastCheck > now || now - lastCheck >= interval) return now + startupDelay;
    return lastCheck + interval;
}
} // namespace appUpdate

std::wstring formatCountdown(int64_t end, int64_t now) {
    if (end <= 0) return {};
    if (end <= now) return L"due";
    const auto minutes = (end - now) / 60;
    if (!minutes) return L"<1m";
    std::wstring result;
    if (minutes >= 1440) {
        appendNumber(result, minutes / 1440);
        result += L'd';
        appendNumber(result, minutes / 60 % 24, 2);
        result += L'h';
    } else {
        if (minutes >= 60) {
            appendNumber(result, minutes / 60);
            result += L'h';
        }
        appendNumber(result, minutes % 60, minutes >= 60 ? 2 : 1);
        result += L'm';
    }
    return result;
}

int remainingPercent(const QuotaWindow& w) {
    return std::isfinite(w.usedPercent)
               ? static_cast<int>(std::lround(std::clamp(100.0 - w.usedPercent, 0.0, 100.0)))
               : 0;
}

} // namespace qg
