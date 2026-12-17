// providers — Bind a release tag, asset name and checksum before replacing the running application.
// Worker thread. All network and staging state is local to this check and observes the caller's stop token.

#include "AppUpdater.h"
#include "core/Core.h"

namespace qg::appUpdate {
namespace {
bool hasAsset(const Json& release, std::string_view name, std::string_view url) {
    bool found = false;
    for (const auto& asset : release["assets"].items()) {
        if (asset["name"].stringView() != name) continue;
        if (found || asset["browser_download_url"].stringView() != url) return false;
        found = true;
    }
    return found;
}

std::string_view checksum(std::string_view lines) {
    std::string_view result;
    while (!lines.empty()) {
        auto end = lines.find('\n');
        auto line = lines.substr(0, end);
        lines.remove_prefix(end == lines.npos ? lines.size() : end + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.size() < 66 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*') ||
            line.substr(66) != assetName)
            continue;
        // Even two identical entries are ambiguous. Trust exactly one well-formed checksum for this platform.
        if (!result.empty()) return {};
        result = line.substr(0, 64);
        if (result.find_first_not_of("0123456789abcdefABCDEF") != result.npos) return {};
    }
    return result;
}
} // namespace

Result run(CancelToken stop, const std::wstring& target, decltype(&httpsGetRaw) get) {
    auto fetch = [&](std::wstring_view url, size_t cap, const wchar_t* headers = L"") {
        if (stop.stop_requested()) return RawHttpReply{};
        return get(url, headers, cap, stop, 15000, 60000);
    };
    auto release = fetch(L"https://api.github.com/repos/TTomGuo/QuotaGadget/releases/latest", 262144,
                         L"Accept: application/vnd.github+json")
                       .json();
    std::string tag;
    // Only API denial or throttling permits the HEAD fallback. Constrain its final URL to this repository
    // and a numeric version tag before deriving either download path.
    if (release.status == 403 || release.status == 429) {
        auto page = fetch(L"https://github.com/TTomGuo/QuotaGadget/releases/latest", 0);
        constexpr std::string_view prefix = "https://github.com/TTomGuo/QuotaGadget/releases/tag/";
        if (page.status != 200 || !page.finalUrl.starts_with(prefix)) return Result::Failed;
        tag = page.finalUrl.substr(prefix.size());
        if (!tag.starts_with('v') || tag.find_first_not_of("0123456789.", 1) != tag.npos) return Result::Failed;
    } else {
        if (release.status != 200) return Result::Failed;
        if (release.data["draft"].flag(true) || release.data["prerelease"].flag(true)) return Result::Current;
        tag = release.data["tag_name"].stringView();
    }
    std::string_view version(tag);
    if (version.starts_with('v') || version.starts_with('V')) version.remove_prefix(1);
    if (!validSemVer(version)) return Result::Failed;
    if (compareSemVer(version, appVersion) <= 0) return Result::Current;
    const auto base = "https://github.com/TTomGuo/QuotaGadget/releases/download/" + tag + "/";
    const auto sums = base + "SHA256SUMS.txt", asset = base + std::string(assetName);
    // When release metadata is available, a duplicate asset or a URL outside this tag invalidates the pair.
    if (release.status == 200 &&
        (!hasAsset(release.data, "SHA256SUMS.txt", sums) || !hasAsset(release.data, assetName, asset)))
        return Result::Failed;
    AppInstall stage(target);
    if (!stage.prepare()) return Result::NotWritable;
    auto manifest = fetch(utf8ToWide(sums), 65536);
    const auto hash = checksum(manifest.body);
    if (manifest.status != 200 || hash.empty()) return Result::Failed;
    auto binary = fetch(utf8ToWide(asset), 16 * 1024 * 1024);
    if (binary.status != 200 || binary.body.size() < 65536 || stop.stop_requested()) return Result::Failed;
#ifdef _WIN32
    if (!binary.body.starts_with("MZ")) return Result::Failed;
#endif
    unsigned char digest[32];
    if (!sha256(binary.body, digest)) return Result::Failed;
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < hash.size(); ++i) {
        char digit = hash[i];
        if (digit >= 'A' && digit <= 'F') digit += 'a' - 'A';
        if (digit != hex[(digest[i / 2] >> (i % 2 ? 0 : 4)) & 15]) return Result::Failed;
    }
    // No downloaded bytes cross the replacement boundary until the entire SHA-256 digest matches.
    return stage.replace(binary.body, stop) ? Result::Installed : Result::Failed;
}
} // namespace qg::appUpdate
