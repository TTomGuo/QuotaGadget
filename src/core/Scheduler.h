#pragma once
#include "Types.h"

namespace qg {

namespace appUpdate {
constexpr int64_t interval = 12 * 60 * 60, retryInterval = 60 * 60, startupDelay = 10;

int64_t initialDue(int64_t now, int64_t lastCheck, int64_t retry);
bool validSemVer(std::string_view);
int compareSemVer(std::string_view, std::string_view); // Inputs are validated SemVer.
} // namespace appUpdate

int remainingPercent(const QuotaWindow& window);
std::wstring formatCountdown(int64_t end, int64_t now);

} // namespace qg
