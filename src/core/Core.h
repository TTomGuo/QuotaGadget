// core — Shared contracts for Unicode, UTC timestamps and release ordering.
// Pure value operations on any thread. Time arguments are Unix seconds unless marked otherwise.

#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace qg {

// Throws std::runtime_error. Catch before returning through a native callback or worker entry point.
[[noreturn]] void fail(const char* message);

// The updater compares bare SemVer. The Settings label includes the display-only v prefix.
inline constexpr std::string_view appVersion = "1.6.0";
inline constexpr std::wstring_view appVersionWide = L"v1.6.0";

// A backwards clock jump has no elapsed time. Unsigned subtraction can represent the full
// distance between two ordered signed timestamps, including a span across the Unix epoch.
constexpr uint64_t elapsedSeconds(int64_t now, int64_t then) {
    return now > then ? static_cast<uint64_t>(now) - static_cast<uint64_t>(then) : 0;
}

constexpr int64_t afterSeconds(int64_t start, uint32_t delay) {
    return start > INT64_MAX - delay ? INT64_MAX : start + delay;
}

namespace appUpdate {
constexpr int64_t interval = 12 * 60 * 60, retryInterval = 60 * 60, startupDelay = 10;

// Zero means no previous check or pending retry. A pending retry wins and is bounded by the startup
// and retry delays, even after a wall-clock jump.
int64_t initialDue(int64_t now, int64_t lastCheck, int64_t retry);
bool validSemVer(std::string_view);
// Both versions must pass validSemVer. Only the sign of the result is significant. Build metadata is ignored.
int compareSemVer(std::string_view, std::string_view);
} // namespace appUpdate

// A missing zone means UTC. Fractional seconds are discarded. Zero also represents invalid input,
// so callers cannot distinguish the Unix epoch from an absent provider timestamp.
int64_t parseIsoTimestamp(std::string_view);
// UTC years 1601 through 9999 round-trip. Outside that range the result is empty.
std::string formatIsoTimestamp(int64_t);

// Windows wide strings use UTF-16, macOS uses UTF-32. Malformed sequences throw without substitution.
std::wstring utf8ToWide(std::string_view text);
std::string wideToUtf8(std::wstring_view text);

// Requires offset < text.size(). Success advances by the byte length of one scalar.
unsigned readUtf8Scalar(std::string_view text, size_t& offset);
// Reject surrogate code points and values above U+10FFFF before appending any bytes.
void appendUtf8Scalar(std::string& out, unsigned scalar);

} // namespace qg
