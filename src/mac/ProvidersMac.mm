#include "providers/ProviderCommon.h"
#include <ranges>

namespace qg {
namespace {
std::wstring executableIn(std::wstring_view path, std::wstring_view name) {
    for (const auto part : path | std::views::split(L':')) {
        const std::wstring_view dir(part.begin(), part.end());
        if (dir.starts_with(L'/')) {
            auto candidate = joinPath(dir, name);
            if (isExecutable(candidate)) return candidate;
        }
    }
    return {};
}
} // namespace

std::wstring provider::findProviderCli(ProviderKind p) {
    if (p == ProviderKind::Claude) return {};
    const auto name = p == ProviderKind::Codex ? L"codex" : L"agy";
    const auto home = environment(L"HOME");
    const bool useSystemPaths = p != ProviderKind::Antigravity ||
                                (home.starts_with(L"/Users/") && isSafeIsolatedPath(home));
    const auto cli = executableIn(useSystemPaths ? cliSearchPath() : environment(L"PATH"), name);
    if (!cli.empty()) return cli;
    if (p == ProviderKind::Antigravity) {
        auto local = under(L"HOME", L".antigravity/bin/agy");
        if (isExecutable(local)) return local;
        if (!useSystemPaths) return {};
    }
    const std::wstring bundled = p == ProviderKind::Codex ? L"/Applications/Codex.app/Contents/Resources/codex"
                                       : L"/Applications/Antigravity.app/Contents/Resources/app/bin/agy";
    return isExecutable(bundled) ? bundled : std::wstring{};
}

} // namespace qg
