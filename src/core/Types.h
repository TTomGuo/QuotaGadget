#pragma once

#include "Core.h"
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace qg {

enum class ProviderKind { Codex, Claude, Antigravity };

struct AccountSpec {
    ProviderKind provider{};
    std::wstring profileDir;
    AccountSpec() = default;
    AccountSpec(ProviderKind provider, std::wstring_view profile);
    bool operator==(const AccountSpec&) const;
};

struct QuotaWindow {
    std::string name;
    double usedPercent{};
    int64_t resetEpoch{};
    QuotaWindow(std::string_view name, double usedPercent, int64_t resetEpoch);
};

struct AccountQuota {
    std::vector<QuotaWindow> windows;
    std::string tier;
    std::string email;
    std::string error;
    int savedResets = -1;
    std::vector<int64_t> resetExpiries;
    int64_t fetchedEpoch{};
    std::string codexAccountId{}; // Live identity used to bind a confirmed reset. Never persisted.
};

struct AccountRow {
    AccountSpec account;
    AccountQuota quota;
};

bool equalAsciiFolded(std::wstring_view left, std::wstring_view right);

enum class QuotaPeriod { FiveHour, Weekly, Other };
QuotaPeriod quotaPeriod(std::string_view name);
std::string_view quotaPool(std::string_view name);
unsigned quotaWindowOrder(std::string_view name);
void orderQuotaWindows(AccountQuota&);

template <class Visit> void forEachQuotaWindow(const AccountQuota& quota, Visit visit) {
    for (unsigned order = 0; order < 9; ++order)
        for (const auto& window : quota.windows)
            if (quotaWindowOrder(window.name) == order) visit(window);
}

std::wstring joinText(std::initializer_list<std::wstring_view> parts);
void appendNumber(std::wstring& text, uint64_t value, unsigned minDigits = 1);
std::wstring joinPath(std::wstring_view parent, std::wstring_view child);
std::wstring parentPath(std::wstring_view path);
std::wstring fileName(std::wstring_view path);
std::wstring fileExtension(std::wstring_view path);
std::wstring pathRoot(std::wstring_view path);
std::string_view providerName(ProviderKind);
std::string_view providerKey(ProviderKind);

double remaining(const QuotaWindow& window);
int remainingPercent(const QuotaWindow& window);
std::wstring formatCountdown(int64_t end, int64_t now);

} // namespace qg
