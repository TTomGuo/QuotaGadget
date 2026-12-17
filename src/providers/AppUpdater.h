// providers — Check for a newer release and stage its platform-specific asset.
// Worker thread. Installation is synchronous and the UI owns the decision to relaunch.

#pragma once
#include "platform/AppInstall.h"
#include "platform/Http.h"

namespace qg::appUpdate {
// Failed schedules retry. Current means no eligible upgrade. NotWritable asks for manual installation.
// Only Installed permits the host to relaunch a replacement.
enum class Result { Failed, Current, NotWritable, Installed };
#ifdef _WIN32
// Release asset and SHA256SUMS.txt names must match byte for byte.
inline constexpr std::string_view assetName = "QuotaGadget.exe";
#else
inline constexpr std::string_view assetName = "QuotaGadget.dmg";
#endif
// Synchronous. A supplied transport must honor HEAD, size caps and cancellation. Keep target alive
// until return. The default target is the current executable or application bundle.
Result run(CancelToken, const std::wstring& target = installedAppPath(), decltype(&httpsGetRaw) get = httpsGetRaw);
} // namespace qg::appUpdate
