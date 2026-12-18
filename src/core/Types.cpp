// core — Normalize provider labels, quota units and native path components.
// Any thread. Path operations are lexical and cannot establish file identity or ownership.

#include "Types.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <iterator>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {

namespace {

namespace fs = std::filesystem;

fs::path toPath(std::wstring_view text) {
#ifdef _WIN32
    return fs::path(text);
#else
    return fs::path(wideToUtf8(text));
#endif
}

std::wstring fromPath(const fs::path& path) {
#ifdef _WIN32
    return path.wstring();
#else
    return utf8ToWide(path.string());
#endif
}

fs::path absoluteRoot(const fs::path& path) {
    if (!path.is_absolute()) return {};
#ifdef _WIN32
    const auto name = path.root_name().make_preferred().wstring();
    if (name.size() == 2 && name.back() == L':') return path.root_path();

    // MSVC treats the server as root_name and the share as the first relative component.
    if (!name.starts_with(L"\\\\") || name == L"\\\\?" || name == L"\\\\." ||
        path.root_directory().native().size() != 1)
        return {};
    const auto share = std::next(path.begin(), 2);
    if (share == path.end() || share->empty() || *share == L"." || *share == L"..") return {};
    auto root = path.root_path();
    root += share->native();
    return root;
#else
    return "/";
#endif
}

fs::path leafPath(std::wstring_view text) {
    const auto path = toPath(text);
#ifdef _WIN32
    if (path == absoluteRoot(path)) return {};
#endif
    return path.filename();
}

constexpr size_t maxMetadataBytes = 320;

bool emailDomain(std::string_view domain) {
    if (domain.size() > 253) return false;
    for (;;) {
        const auto dot = domain.find('.');
        const auto label = domain.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        for (unsigned char c : label)
            if (c < 128 && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') &&
                c != '-')
                return false;
        if (dot == domain.npos) return true;
        domain.remove_prefix(dot + 1);
    }
}

// An opaque, mixed-case key can also appear without a recognizable provider prefix.
bool opaqueToken(std::string_view word) {
    if (word.size() < 32) return false;
    bool seen[128]{};
    unsigned distinct = 0;
    bool upper = false, lower = false, digit = false;
    for (unsigned char c : word) {
        if (c >= 128) return false;
        if (seen[c]) continue;
        seen[c] = true;
        ++distinct;
        upper |= c >= 'A' && c <= 'Z';
        lower |= c >= 'a' && c <= 'z';
        digit |= c >= '0' && c <= '9';
    }
    return upper && lower && digit && distinct >= 20;
}

bool safeMetadata(std::string_view text, bool mailbox) {
    char folded[maxMetadataBytes];
    if (text.empty() || text.size() > std::size(folded)) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (static_cast<unsigned char>(c) < 32 || c == 127) return false;
        folded[i] = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    }
    const std::string_view lower(folded, text.size());
    for (const auto marker : {"bearer ", "basic ", "authorization:", "access_token=", "refresh_token=",
                              "id_token=", "api_key=", "api-key=", "cookie=", "session="})
        if (lower.find(marker) != lower.npos) return false;
    // Labels admit no key markers. A mailbox needs a plausible payload after the prefix.
    for (const std::string_view prefix :
         {"sk-", "eyj", "aiza", "ghp_", "github_pat_", "ya29.", "xoxb-", "xoxp-"}) {
        for (auto i = lower.find(prefix); i != lower.npos; i = lower.find(prefix, i + 1)) {
            if (!mailbox) return false;
            const auto tail = text.substr(i + prefix.size());
            const auto payload = tail.substr(0, tail.find_first_of(".+="));
            if (payload.size() >= (prefix == "aiza" ? 35u : 20u)) return false;
            if (prefix == "eyj" && payload.size() >= 5 && std::ranges::count(tail, '.') >= 2) return false;
            if (payload.size() >= 12 && payload.find('_') != payload.npos &&
                std::ranges::none_of(payload, [](char c) { return c >= 'a' && c <= 'z'; }))
                return false;
        }
    }
    return true;
}

} // namespace

std::string_view quotaEmail(std::string_view text) {
    if (text.size() > maxMetadataBytes) return {};
    const auto at = text.find('@');
    if (at == 0 || at == text.npos || !emailDomain(text.substr(at + 1))) return {};
    const auto local = text.substr(0, at);
    if (local.front() == '.' || local.back() == '.' || local.find("..") != local.npos ||
        local.find_first_of(" ()<>,;:\\\"[]") != local.npos || !safeMetadata(local, true))
        return {};
    for (auto rest = local; !rest.empty();) {
        const auto end = rest.find_first_of(".+=");
        if (opaqueToken(rest.substr(0, end))) return {};
        if (end == rest.npos) break;
        rest.remove_prefix(end + 1);
    }
    return text;
}

std::string_view quotaLabel(std::string_view text) {
    return text.find_first_of("<>{}[]\":=") == text.npos && safeMetadata(text, false) ? text : std::string_view{};
}

bool equalAsciiFolded(std::wstring_view left, std::wstring_view right) {
    const auto fold = [](wchar_t ch) { return ch >= L'A' && ch <= L'Z' ? ch + (L'a' - L'A') : ch; };
    return std::ranges::equal(left, right, {}, fold, fold);
}

void appendNumber(std::wstring& text, uint64_t value, unsigned minDigits) {
    char digits[20]; // UINT64_MAX has 20 decimal digits.
    const auto end = std::to_chars(digits, digits + sizeof(digits), value).ptr;
    const auto length = static_cast<unsigned>(end - digits);
    if (length < minDigits) text.append(minDigits - length, L'0');
    text.append(digits, end);
}

std::wstring pathRoot(std::wstring_view path) {
    return fromPath(absoluteRoot(toPath(path)));
}

std::wstring joinPath(std::wstring_view parent, std::wstring_view child) {
    const auto suffix = toPath(child);
    if (parent.empty() || !absoluteRoot(suffix).empty()) return std::wstring(child);
#ifdef _WIN32
    if (child.empty()) return std::wstring(parent);
    auto result = toPath(parent);
    if (suffix.has_root_path()) {
        // operator/ would discard the parent for a root-relative or differently lettered child.
        result /= L"";
        const auto first = child.find_first_not_of(L"\\/");
        if (first != child.npos) result += child.substr(first);
    } else {
        result /= suffix;
    }
    return result.make_preferred().wstring();
#else
    return fromPath(toPath(parent) / suffix);
#endif
}

std::wstring joinText(std::initializer_list<std::wstring_view> parts) {
    size_t length = 0;
    for (const auto text : parts)
        length += text.size();
    std::wstring result;
    result.reserve(length);
    for (const auto text : parts)
        result += text;
    return result;
}

std::wstring parentPath(std::wstring_view text) {
    const auto path = toPath(text);
#ifdef _WIN32
    if (const auto root = absoluteRoot(path); path == root) return fromPath(root);
#endif
    return fromPath(path.parent_path());
}

std::wstring fileName(std::wstring_view path) {
    return fromPath(leafPath(path));
}

std::wstring fileExtension(std::wstring_view path) {
    return fromPath(leafPath(path).extension());
}

AccountSpec::AccountSpec(ProviderKind provider, std::wstring_view profile)
    : provider(provider), profileDir(profile) {}

QuotaWindow::QuotaWindow(std::string_view name, double usedPercent, int64_t resetEpoch)
    : name(name), usedPercent(usedPercent), resetEpoch(resetEpoch) {}

bool AccountSpec::operator==(const AccountSpec& other) const {
#ifdef _WIN32
    return provider == other.provider && equalAsciiFolded(profileDir, other.profileDir);
#else
    return provider == other.provider && profileDir == other.profileDir;
#endif
}

size_t providerIndex(ProviderKind provider) {
    const auto index = static_cast<size_t>(provider);
    if (index >= std::size(providerLabels) || providerLabels[index].kind != provider) fail("Invalid provider");
    return index;
}

QuotaPeriod quotaPeriod(std::string_view name) {
    const auto separator = name.rfind(' ');
    if (separator != name.npos) name.remove_prefix(separator + 1);
    if (name == "5h") return QuotaPeriod::FiveHour;
    if (name == "Week" || name == "Weekly" || name == "Wk" || name == "7d") return QuotaPeriod::Weekly;
    return QuotaPeriod::Other;
}

std::string_view quotaPool(std::string_view name) {
    if (name == "Gemini" || name.starts_with("Gemini ")) return "Gemini";
    if (name == "Claude" || name.starts_with("Claude ") || name == "Claude/GPT" || name.starts_with("Claude/GPT "))
        return "Claude";
    return {};
}

unsigned quotaWindowOrder(const QuotaWindow& window) {
    const std::string_view name = window.name;
    const auto pool = quotaPool(name);
    const unsigned base = pool == "Claude" ? 3 : (pool.empty() && name.find(' ') != name.npos ? 6 : 0);
    return base + static_cast<unsigned>(quotaPeriod(name));
}

bool quotaWindowsInOrder(const AccountQuota& quota) {
    return std::ranges::is_sorted(quota.windows, {}, quotaWindowOrder);
}

void orderQuotaWindows(AccountQuota& quota) {
    if (quotaWindowsInOrder(quota)) return;
    std::vector<QuotaWindow> ordered;
    ordered.reserve(quota.windows.size());
    visitWindowsByRank(quota, [&](const auto& window) { ordered.push_back(window); });
    quota.windows = std::move(ordered);
}

std::wstring formatCountdown(int64_t end, int64_t now) {
    if (end <= 0) return {};
    if (end <= now) return L"due";
    // Only strictly future instants reach here. A positive sub-minute interval must stay distinct from due.
    const auto minutes = elapsedSeconds(end, now) / 60;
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

double remaining(const QuotaWindow& window) {
    return std::isfinite(window.usedPercent) ? std::clamp(100.0 - window.usedPercent, 0.0, 100.0) : 0;
}

int remainingPercent(const QuotaWindow& window) {
    // The same rounding feeds both the printed value and warning decisions.
    return static_cast<int>(std::lround(remaining(window)));
}

} // namespace qg
