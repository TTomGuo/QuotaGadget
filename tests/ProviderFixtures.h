#pragma once
#include "FileFixture.h"
#include "providers/ProviderCommon.h"
#include "ui/AppModel.h"

namespace qg::test {
inline constexpr std::string_view mailboxAliases[]{
    "team+ops=west@task-force.test", "user@helpdesk-tools.test", "user@ask-team.test", "aiza@example.test",
    "aiza+work@example.test",        "user@sk-labs.test"};

inline constexpr std::string_view credentialAddresses[]{
    "Bearer FIXTURE_ONLY@example.test",
    "sk-"
    "0123456789abcdefghijklmnopqrstuvwxyz0123456789@example.test",
    "AIza"
    "0123456789abcdefghijklmnopqrstuvwxy@example.test",
    "eyJhbGciOiJub25lIn0.eyJzdWIiOiJmaXh0dXJlIn0.FIXTURE_ONLY@example.test",
    "M7d32p8XsGCbF2DBzkl1qu9yVkTg6Nc4JPLaYi0hm_5R@example.test"};

void daemonFetch(const std::wstring& root);
AddAccountResult addDefault(const AccountSpec&, const std::wstring& home);
void codexResetTests(const std::wstring& home, const AccountSpec& owned, const std::wstring& mock);
} // namespace qg::test
