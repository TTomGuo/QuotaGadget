#ifdef _WIN32
#include "Preview.h"
#include <objbase.h>
#endif
#include <cstdio>
#include <exception>
#include <iterator>

namespace qg::test {

void rpcFraming();
void jsonRoundTrip();
void invalidJson();
void configRoundTrip();
void opacityPreference();
void compactCompatibility();
void legacyClaudeProfiles();
void invalidProfile();
void filesystemContracts();
void isolatedOptions();
void cacheCompatibility();
void atomicWrite();
void timestampsAndLabels();
void themePreference();
void macPlatformTests();
void macProviderTests();
void macPresentationTests();
void oauthTests();
void desktopHistoryTests();
void antigravityTests();
void providerLoginTests();
void layoutTests();
void radialLayoutTests();
void reorderTests();
void appVersionTests();
void appUpdateSettingsTests();
void appUpdateTests();
void providerParserTests();
void windowChrome();
void installPathTests();
void coreContracts();
void appModelTests();
void typedWorker();
void accountTooltipTests();
void popupMenuLayout();
void popupMenuNavigation();
#ifdef _WIN32
int smokeRelaunch(const std::wstring& path);
#endif

int runAll() {
    struct Case {
        const char* name;
        void (*run)();
    };
    const Case cases[] = {{"JSON round trip", jsonRoundTrip},
                          {"malformed JSON", invalidJson},
                          {"fragmented RPC handshake", rpcFraming},
                          {"settings compatibility", configRoundTrip},
                          {"card opacity preference", opacityPreference},
                          {"legacy Claude desktop account migration", legacyClaudeProfiles},
                          {"profile validation", invalidProfile},
                          {"filesystem queries and cleanup", filesystemContracts},
                          {"isolated CLI options", isolatedOptions},
                          {"cache compatibility", cacheCompatibility},
                          {"atomic persistence", atomicWrite},
                          {"display data", timestampsAndLabels},
                          {"theme preference", themePreference},
                          {"compact compatibility", compactCompatibility},
                          {"layout and hit testing", layoutTests},
#ifdef _WIN32
                          {"Windows install paths and file identity", installPathTests},
                          {"frameless DWM popup", windowChrome},
#endif
                          {"provider parsers", providerParserTests},
#ifdef _WIN32
                          {"owned-only OAuth refresh", oauthTests},
                          {"Claude Desktop local history", desktopHistoryTests},
                          {"Antigravity daemon and CLI fallback", antigravityTests},
                          {"isolated provider login", providerLoginTests},
#endif
                          {"radial layout", radialLayoutTests},
                          {"animated Settings reorder", reorderTests},
                          {"app version precedence", appVersionTests},
                          {"app update settings", appUpdateSettingsTests},
                          {"verified app replacement", appUpdateTests},
                          {"portable core contracts", coreContracts},
                          {"shared application model", appModelTests},
                          {"account tooltips", accountTooltipTests},
#ifdef _WIN32
                          {"typed worker execution and cancellation", typedWorker},
                          {"popup menu model and layout", popupMenuLayout},
                          {"popup menu placement and keyboard navigation", popupMenuNavigation},
#else
                          {"macOS platform", macPlatformTests},
                          {"macOS providers", macProviderTests},
                          {"macOS presentation", macPresentationTests},
#endif
    };
    int failed = 0;
    for (const auto& test : cases) {
        try {
            test.run();
            std::printf("PASS %s\n", test.name);
        } catch (const std::exception& e) {
            std::printf("FAIL %s (%s)\n", test.name, e.what());
            ++failed;
        }
    }
    std::printf("%zu test groups, %d failed\n", std::size(cases), failed);
    return failed ? 1 : 0;
}

} // namespace qg::test

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    if (argc == 1) return qg::test::runAll();
    const std::wstring_view mode(argv[1]);
    if (argc == 3 && mode == L"--smoke-relaunch") return qg::test::smokeRelaunch(argv[2]);
    const bool explorer = argc == 4 && mode == L"--check-explorer-icon";
    if (!explorer && (argc != 3 || mode != L"--render-previews")) return 2;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    const auto result = explorer ? qg::checkExplorerIcon(argv[2], argv[3]) : qg::renderAllPreviews(argv[2]);
    CoUninitialize();
    return result;
}
#endif
