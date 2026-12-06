#pragma once
#include "platform/FileSystem.h"
#include "platform/Http.h"
#include <optional>

namespace qg {

bool sameAccountEmail(const std::string&, const std::string&);
AccountQuota fetchQuota(const AccountSpec&, const std::wstring& home, bool manual, CancelToken);
bool canImport(const AccountSpec&, CancelToken = {});
std::string localEmail(const AccountSpec&, const std::wstring& home);
bool login(const AccountSpec&, const std::wstring& home, CancelToken);

// Shared response decoders for recorded synthetic fixtures and the live transports.
namespace provider {
bool visibleAscii(std::string_view);
bool plainText(std::string_view);
std::string address(const Json&);
int64_t integer(const Json&, int64_t max);
void addPercent(AccountQuota&, std::string_view, const Json&, int64_t reset);
std::string_view normalizePlan(std::string_view);
Json readJsonFile(const std::wstring& path);
std::wstring under(const wchar_t*, std::wstring_view);
struct RelativeToEnvironment {
    const wchar_t* variable;
    const wchar_t* path;
};
void parseCodexUsage(AccountQuota&, const Json&);
void parseAntigravityUsage(AccountQuota&, const Json&);
void readCodexIdentity(const Json&, AccountQuota&);
bool hasClaudeDesktop();
AccountQuota claudeDesktopHistory(CancelToken);
bool hasAntigravityDesktop();
bool authenticateAntigravity(const std::wstring& cli, const std::wstring& home, CancelToken);
bool signInCodex(const std::wstring& cli, const std::wstring& profile, CancelToken);
using Reply = HttpReply;
using OAuthRequest = decltype(&httpsRequest);
Reply codexUsageRequest(const Json&, CancelToken, OAuthRequest, bool details);
std::optional<AccountQuota> fetchCodexCli(const AccountSpec&, const std::wstring& home, CancelToken);
void loadCodexResetCredits(AccountQuota&, const Json&, CancelToken, OAuthRequest);
#ifdef __APPLE__
inline char lowerAscii(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}
#endif
AccountQuota fetchOAuth(const AccountSpec&, const std::wstring& home, CancelToken, OAuthRequest = httpsRequest);
AccountQuota failed(const char* reason);
AccountQuota fetchAntigravity(bool manual, CancelToken, int64_t (*epoch)() = nowEpochSeconds);
AccountQuota parseUsage(ProviderKind, const Json&);
AccountQuota parseDaemon(const Json& summary, const Json& status);
std::string displayTier(const Json& acpSession);
AccountQuota historySample(const Json&, int64_t now);
std::wstring findProviderCli(ProviderKind);
std::string agyCommand(const std::wstring& cli, bool tier, CancelToken);
} // namespace provider

// An empty status means the worker should refresh this account immediately.
std::string consumeCodexReset(const AccountSpec&, const std::wstring& home, std::string_view expectedAccountId, CancelToken,
                              decltype(&provider::findProviderCli) = provider::findProviderCli);
SrwLock& providerGate(ProviderKind provider);

} // namespace qg
