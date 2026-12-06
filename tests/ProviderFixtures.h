#pragma once
#include "FileFixture.h"
#include "providers/ProviderCommon.h"
#include "ui/AppModel.h"

namespace qg::test {
void daemonFetch(const std::wstring& root);
AddAccountResult addDefault(const AccountSpec&, const std::wstring& home);
void codexResetTests(const std::wstring& home, const AccountSpec& owned, const std::wstring& mock);
} // namespace qg::test
