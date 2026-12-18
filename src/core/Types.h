// core — Account identity, provider windows and their display order.
// Values own their strings. Callers may use independent copies on any thread without a renderer.

#pragma once

#include "Core.h"
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <vector>

namespace qg {

// Ordinal values are persisted in cache.json and index the provider gates. Preserve their order.
enum class ProviderKind { Codex, Claude, Antigravity };

struct ProviderLabel {
    ProviderKind kind;
    std::string_view name, key;
};

// Discovery order and legacy numeric IDs are stable across platforms.
inline constexpr ProviderLabel providerLabels[]{{ProviderKind::Codex, "Codex", "codex"},
                                                {ProviderKind::Claude, "Claude", "claude"},
                                                {ProviderKind::Antigravity, "Antigravity", "antigravity"}};
size_t providerIndex(ProviderKind);

inline const ProviderLabel& providerLabel(ProviderKind provider) {
    return providerLabels[providerIndex(provider)];
}

// Stable lookup key across row moves. The profile path is owned and may be empty for Antigravity.
// Windows equality folds ASCII case. macOS compares the stored spelling.
struct AccountSpec {
    ProviderKind provider{};
    std::wstring profileDir;
    AccountSpec() = default;
    AccountSpec(ProviderKind provider, std::wstring_view profile);
    bool operator==(const AccountSpec&) const;
};

// Usage is in percentage points. A zero resetEpoch has no countdown.
struct QuotaWindow {
    std::string name;
    double usedPercent{};
    int64_t resetEpoch{};
    QuotaWindow(std::string_view name, double usedPercent, int64_t resetEpoch);
};

// The latest observation may pair last-good windows with a newer error. fetchedEpoch records the
// successful sample in Unix seconds, or zero if unknown. The error never enters the cache.
struct AccountQuota {
    std::vector<QuotaWindow> windows;
    std::string tier;
    std::string email;
    std::string error;
    // -1 means unavailable. Count and expiries can arrive independently. Never infer the count from vector size.
    int savedResets = -1;
    std::vector<int64_t> resetExpiries;
    int64_t fetchedEpoch{};
    std::string codexAccountId{}; // Live identity used to bind a confirmed reset. Never persisted.
};

struct Json;

// A loaded row holds its original record in the immutable input document. Reorder and Undo
// preserve opaque fields, duplicate keys and number spellings without copying subtrees on load.
struct AccountRow {
    AccountSpec account;
    AccountQuota quota;
    std::shared_ptr<const Json> settings{};
};

bool equalAsciiFolded(std::wstring_view left, std::wstring_view right);

// Borrow a safe account field, or an empty view. Email aliases can contain '+' and '='.
// Provider replies and legacy cache records share these boundaries.
std::string_view quotaEmail(std::string_view);
std::string_view quotaLabel(std::string_view);

// The ordinal is the sort rank within each pool. Other preserves the provider label for unknown periods.
enum class QuotaPeriod { FiveHour, Weekly, Other };
QuotaPeriod quotaPeriod(std::string_view name);
// Canonical pool literals include the legacy Claude/GPT alias. Unqualified names return an empty view.
std::string_view quotaPool(std::string_view name);
// Nine stable ranks group primary, Claude and unrecognized qualified names, each in period order.
unsigned quotaWindowOrder(const QuotaWindow&);
bool quotaWindowsInOrder(const AccountQuota&);
void orderQuotaWindows(AccountQuota&);

// Stable fallback for unsorted replies and old caches. The visitor must leave the source intact.
template <class Visit> void visitWindowsByRank(const AccountQuota& quota, Visit visit) {
    for (unsigned order = 0; order < 9; ++order)
        for (const auto& window : quota.windows)
            if (quotaWindowOrder(window) == order) visit(window);
}

std::wstring joinText(std::initializer_list<std::wstring_view> parts);
// Unsigned decimal with zero padding and no locale-dependent grouping.
void appendNumber(std::wstring& text, uint64_t value, unsigned minDigits = 1);

// An absolute child replaces its parent. Windows root-relative input stays under the supplied parent.
// These operations inspect spelling only. Callers must validate paths before filesystem access.
std::wstring joinPath(std::wstring_view parent, std::wstring_view child);
std::wstring parentPath(std::wstring_view path);
std::wstring fileName(std::wstring_view path);
std::wstring fileExtension(std::wstring_view path);
// Empty for a relative path. A Windows UNC root includes both server and share.
std::wstring pathRoot(std::wstring_view path);
// Clamp finite values to [0, 100] and treat non-finite usage as exhausted. Compare before rounding.
double remaining(const QuotaWindow& window);
// Whole display percentage. Round half points upward, including at the nested Claude warning threshold.
int remainingPercent(const QuotaWindow& window);
// Unix seconds. A nonpositive end has no label. Elapsed windows read due and partial minutes round down.
std::wstring formatCountdown(int64_t end, int64_t now);

} // namespace qg
