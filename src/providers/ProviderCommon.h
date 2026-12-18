// providers — Provider discovery, login and quota retrieval contracts.
// Worker calls borrow their inputs. Decoders operate on immutable JSON and return owned values.

#pragma once
#include "platform/FileSystem.h"
#include "platform/Http.h"
#include "platform/Process.h"
#include <mutex>
#include <optional>

namespace qg {

// Two empty labels never establish identity. Windows uses ordinal case folding and macOS folds ASCII.
bool sameAccountEmail(const std::string&, const std::string&);
// The gate covers quota retrieval. Failures travel in error. The UI decides whether to retain a prior sample.
AccountQuota fetchQuota(const AccountSpec&, const std::wstring& home, bool manual, CancelToken);
// Probe default accounts only. Antigravity discovery can invoke the CLI when there are no installation markers.
bool canImport(const AccountSpec&, CancelToken = {});
// Reads an email hint without acquiring the gate. Empty on failure and never sufficient to authorize a reset.
std::string localEmail(const AccountSpec&, const std::wstring& home);
// Codex sign-in requires a gadget-owned profile. Claude is import-only. Antigravity uses its own local CLI.
bool login(const AccountSpec&, const std::wstring& home, CancelToken);

// Internal transport and parsing entry points. login, canImport and fetchQuota acquire the gates.
namespace provider {
// Nonempty, at most 65,536 bytes, visible ASCII only. Reject whitespace and header delimiters CR/LF.
bool visibleAscii(std::string_view);
// Return the validated email display field of a JSON string.
std::string address(const Json&);
// Returns -1 unless the JSON number is integral and in the inclusive range [0, max].
int64_t integer(const Json&, int64_t max);
// Ignore malformed usage. Accepted values are percentage points and reset is in Unix seconds.
void addPercent(AccountQuota&, std::string_view, const Json&, int64_t reset);
// A recognized key returns a static label. Unknown keys return an empty view.
std::string_view normalizePlan(std::string_view);
Json readJsonFile(const std::wstring& path);
// An absent or relative environment root yields an empty path, never a working-directory fallback.
std::wstring under(const wchar_t*, std::wstring_view);

// Both strings are borrowed from the search table. path is relative to the named environment root.
struct RelativeToEnvironment {
    const wchar_t* variable;
    const wchar_t* path;
};

// Append only recognized windows to the supplied snapshot. parseUsage orders the result for display.
void parseCodexUsage(AccountQuota&, const Json&);
void parseAntigravityUsage(AccountQuota&, const Json&);
// JWT claims supply display metadata only. The live account ID comes from the credential record.
void readCodexIdentity(const Json&, AccountQuota&);
// Presence of a local marker permits import even before the first usable sample is written.
bool hasClaudeDesktop();
// Disk only. No Claude OAuth exchange, token lookup or Keychain access.
AccountQuota claudeDesktopHistory(CancelToken);
// An installation marker or hub file permits import. Live RPC validates PID, port and CSRF token later.
bool hasAntigravityDesktop();
// Run the personal login handshake only if the CLI advertises the method.
bool authenticateAntigravity(const std::wstring& cli, const std::wstring& home, CancelToken);
// The caller validates and creates profile before passing it as CODEX_HOME to the child.
bool signInCodex(const std::wstring& cli, const std::wstring& profile, CancelToken);
// Tests supply a synchronous transport with the same borrowed arguments and cancellation contract.
using OAuthRequest = decltype(&httpsRequest);
// Only owned profiles can use the CLI. No value means ineligible or cancelled. Attempted probes carry
// their own error if unsuccessful, including a mismatched reported account ID.
std::optional<AccountQuota> fetchCodexCli(const AccountSpec&, const std::wstring& home, CancelToken);
// Only display claims are allowed on a failed fetch. Never authorize a reset from these labels.
void readLocalCodexLabels(const AccountSpec&, const std::wstring& home, AccountQuota&);

inline char lowerAscii(char ch) noexcept {
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

// Only a gadget-owned profile may refresh, rewrite credentials or use a supplied CLI fallback.
AccountQuota fetchOAuth(const AccountSpec&, const std::wstring& home, CancelToken, OAuthRequest = httpsRequest,
                        decltype(&fetchCodexCli) fallback = nullptr);
// Reasons must be local copy, optionally with a numeric status. Never use exception or response text.
AccountQuota failed(std::string reason);
// Process diagnostics never include command output, paths or system messages.
std::string cliError(ProviderKind, ProcessStatus);
// Hold the Antigravity gate. Manual refresh bypasses the tier cache. epoch returns Unix seconds.
AccountQuota fetchAntigravity(bool manual, CancelToken, int64_t (*epoch)() = nowEpochSeconds);
AccountQuota parseUsage(ProviderKind, const Json&);
// A recognized daemon reply takes precedence over CLI fallback, even when its quota groups are empty.
AccountQuota parseDaemon(const Json& summary, const Json& status);
std::string displayTier(const Json& acpSession);
// History samples use milliseconds. Reject excessive future skew and data older than two hours.
AccountQuota historySample(const Json&, int64_t now);
// Empty means unavailable. Claude never starts a CLI.
std::wstring findProviderCli(ProviderKind);
// The tier probe uses a disposable home. The usage probe reads the user's normal CLI session.
ProcessResult agyCommand(const std::wstring& cli, bool tier, CancelToken);
} // namespace provider

// Require the live account ID both before launch and before sending the consume RPC. Empty status asks
// for a refresh. A nonempty status must be shown without automatically retrying a possible redemption.
std::string consumeCodexReset(const AccountSpec&, const std::wstring& home, std::string_view expectedAccountId,
                              CancelToken, decltype(&provider::findProviderCli) = provider::findProviderCli);
// One non-recursive lock per provider. An empty guard means cancellation won the race to acquire it.
[[nodiscard]] std::unique_lock<std::mutex> providerGate(ProviderKind, CancelToken);

} // namespace qg
