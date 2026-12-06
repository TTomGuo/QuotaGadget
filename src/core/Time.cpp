#include "Config.h"

#include <chrono>
#include <charconv>
#include <cstdio>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {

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
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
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
    if (epoch < -11644473600LL || epoch > 253402300799LL) return {};
    const sys_seconds instant{seconds(epoch)};
    const auto midnight = floor<days>(instant);
    const year_month_day date{midnight};
    const hh_mm_ss time{instant - midnight};
    char result[sizeof("0000-00-00T00:00:00Z")];
    std::snprintf(result, sizeof(result), "%04d-%02u-%02uT%02d:%02d:%02dZ",
                  static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                  static_cast<unsigned>(date.day()), static_cast<int>(time.hours().count()),
                  static_cast<int>(time.minutes().count()), static_cast<int>(time.seconds().count()));
    return result;
}

} // namespace qg
