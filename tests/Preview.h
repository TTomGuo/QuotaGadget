#pragma once
#include "ui/Renderer.h"

namespace qg {

Layout makeIconSheetLayout();
int checkExplorerIcon(const wchar_t* executable, const wchar_t* output);
int renderAllPreviews(const std::wstring& directory);

} // namespace qg
