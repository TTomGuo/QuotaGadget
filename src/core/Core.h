#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace qg {

[[noreturn]] void fail(const char* message);

inline constexpr std::string_view appVersion = "1.3.7";
inline constexpr std::wstring_view appVersionWide = L"v1.3.7";

namespace appUpdate {
constexpr int64_t interval = 12 * 60 * 60, retryInterval = 60 * 60, startupDelay = 10;

int64_t initialDue(int64_t now, int64_t lastCheck, int64_t retry);
bool validSemVer(std::string_view);
int compareSemVer(std::string_view, std::string_view); // Inputs are validated SemVer.
} // namespace appUpdate

int64_t parseIsoTimestamp(std::string_view);
std::string formatIsoTimestamp(int64_t);

std::wstring utf8ToWide(std::string_view text);
std::string wideToUtf8(std::wstring_view text);

// Read one scalar at offset (which must be inside text), advancing past its UTF-8 bytes.
unsigned readUtf8Scalar(std::string_view text, size_t& offset);
void appendUtf8Scalar(std::string& out, unsigned scalar);

} // namespace qg
