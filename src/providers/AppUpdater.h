#pragma once
#include "platform/AppInstall.h"
#include "platform/Http.h"

namespace qg::appUpdate {
enum class Result { Failed, Current, NotWritable, Installed };
#ifdef _WIN32
inline constexpr std::string_view assetName = "QuotaGadget.exe";
#else
inline constexpr std::string_view assetName = "QuotaGadget.dmg";
#endif
Result run(CancelToken, const std::wstring& target = installedAppPath(), decltype(&httpsGetRaw) get = httpsGetRaw);
} // namespace qg::appUpdate
