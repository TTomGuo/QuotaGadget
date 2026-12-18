#include "core/Types.h"
#include "core/Core.h"
#include "platform/FileSystem.h"
#include "platform/Handles.h"
#ifdef __APPLE__
#include "platform/Process.h"
#endif
#include "providers/AppUpdater.h"
#include "ui/AppModel.h"
#include <algorithm>
#include "FileFixture.h"
#include <iterator>

namespace qg::test {

#ifdef _WIN32
void installPathTests() {
    FileFixture files;
    Variable local(L"LOCALAPPDATA", files.root), defaultInstall(L"QUOTAGADGET_INSTALL_DIR", {});
    require(equalPath(canonicalAppPath(),
                      (files.root / L"Programs/QuotaGadget/QuotaGadget.exe").lexically_normal().wstring()) &&
                installScopeSuffix().empty(),
            "default installation uses LocalAppData and the unscoped instance");
    const auto dir = files.root / L"test install";
    Variable scoped(L"QUOTAGADGET_INSTALL_DIR", dir);
    const auto target = canonicalAppPath();
    const auto alias = (dir / L"alias.exe").wstring();
    require(equalPath(target, (dir / L"QuotaGadget.exe").wstring()) &&
                sameAppFile(target, (dir / L"QUOTAGADGET.EXE").wstring()),
            "normalize a missing target");
    files.write(target, "fixture");
    fs::create_hard_link(target, alias);
    require(sameAppFile(target, alias), "recognize file identity across distinct path names");
    const auto suffix = installScopeSuffix();
    Variable alternate(L"QUOTAGADGET_INSTALL_DIR", files.root / L"TEST INSTALL" / L".");
    require(suffix.size() == 9 && suffix.front() == L'.' && suffix == installScopeSuffix(),
            "equivalent directory spellings use one instance scope");
}
#endif

void appVersionTests() {
    using namespace appUpdate;
    require(validSemVer("0.148.0-rc.10+SHA.01"), "allow semantic version prerelease and build metadata");
    for (const auto* invalid : {"01.2.3", "1.2", "1.2.3.4", "1.2.3-", "1.2.3+", "1.2.3+abc+d", "1.2.3-rc.01",
                                "1.2.3-rc.", "1.2.3-rc..1", "1.2.3+ab_cd", "1.2.3+meta."})
        require(!validSemVer(invalid), "reject invalid semantic version");
    const std::string_view inOrder[]{"1.0.0-alpha",
                                     "1.0.0-alpha.1",
                                     "1.0.0-alpha.beta",
                                     "1.0.0-beta",
                                     "1.0.0-beta.2",
                                     "1.0.0-beta.11",
                                     "1.0.0-rc.1",
                                     "1.0.0",
                                     "1.0.1",
                                     "1.0.10",
                                     "1.10.0",
                                     "2.0.0",
                                     "999999999999999999999.0.0"};
    for (size_t i = 1; i < std::size(inOrder); ++i)
        require(compareSemVer(inOrder[i - 1], inOrder[i]) < 0 && compareSemVer(inOrder[i], inOrder[i - 1]) > 0,
                "ascending Semantic Versioning precedence");
    require(compareSemVer("1.2.3-rc.1+001", "1.2.3-rc.1+release") == 0 && compareSemVer("2.1.4", "2.1.4+sha") == 0,
            "build metadata does not affect precedence");
}

namespace {
std::string tag, origin, manifest, payload, finalUrl;
bool draft, prerelease, includeManifest;
unsigned long apiStatus, pageStatus, manifestStatus, binaryStatus;
int pageChecks, downloads;

RawHttpReply releaseFixture(std::wstring_view url, const std::wstring& headers, size_t cap, CancelToken, int,
                            int64_t) {
    const auto name = std::string(appUpdate::assetName);
    if (url == L"https://github.com/TTomGuo/QuotaGadget/releases/latest") {
        require(headers.empty() && cap == 0, "resolve the latest release with a headers-only request");
        ++pageChecks;
        return {pageStatus, {}, finalUrl};
    }
    if (url == L"https://api.github.com/repos/TTomGuo/QuotaGadget/releases/latest") {
        require(headers == L"Accept: application/vnd.github+json" && cap == 262144, "release API request");
        if (apiStatus != 200) return {apiStatus, {}};
        auto release = Json::object(), assets = Json::array();
        release.setString("tag_name", tag);
        release.setFlag("draft", draft);
        release.setFlag("prerelease", prerelease);
        for (const auto& file : {std::string("SHA256SUMS.txt"), name}) {
            if (!includeManifest && file == "SHA256SUMS.txt") continue;
            auto asset = Json::object();
            asset.setString("name", file);
            asset.setString("browser_download_url", origin + tag + "/" + file);
            assets.push(std::move(asset));
        }
        release.set("assets", std::move(assets));
        return {200, release.dump()};
    }
    ++downloads;
    if (url == utf8ToWide(origin + tag + "/SHA256SUMS.txt")) {
        require(cap == 65536, "manifest download cap");
        return {manifestStatus, manifest};
    }
    require(url == utf8ToWide(origin + tag + "/" + name) && cap == 16 * 1024 * 1024, "exact asset URL and cap");
    return {binaryStatus, payload};
}

#ifdef __APPLE__
std::optional<std::string> macFixtureTool(const FileFixture& fixture, const wchar_t* tool, const wchar_t* args) {
    auto result =
        runHiddenProcess(tool, ProcessMode::Usage, fixture.root.wstring(), {}, args, {}, steadyMillis() + 30000);
    if (!result) return {};
    return std::move(result.output);
}

constexpr auto bundleMarker = "Contents/Resources/fixture.txt";

void macUpdateImages(const FileFixture& fixture, const fs::path& target) {
    using appUpdate::Result;
    constexpr auto app = "image/QuotaGadget.app/";
    const auto executable = fs::path(app) / "Contents/MacOS/Fixture";
    fixture.write(fs::path(app) / "Contents/Info.plist", R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>Fixture</string>
<key>CFBundleIdentifier</key><string>test.quotagadget.update-fixture</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleVersion</key><string>1</string>
</dict></plist>)");
    fs::create_directories((fixture.root / executable).parent_path());
    fs::copy_file("/usr/bin/true", fixture.root / executable);
    fs::permissions(fixture.root / executable, fs::perms::owner_write, fs::perm_options::add);
    fixture.write(fs::path(app) / bundleMarker, "new");
    fs::permissions(fixture.root / app, fs::perms::owner_all);
    require(macFixtureTool(fixture, L"/usr/bin/codesign", L"--force --sign - image/QuotaGadget.app").has_value() &&
                macFixtureTool(fixture, L"/usr/bin/codesign", L"--verify --deep --strict image/QuotaGadget.app")
                    .has_value(),
            "ad-hoc sign and verify the miniature app");
    require(macFixtureTool(fixture, L"/usr/bin/hdiutil",
                           L"create -srcfolder image -size 8m -fs HFS+ -format UDRW signed.dmg")
                .has_value(),
            "create signed release image");
    fixture.write(fs::path(app) / bundleMarker, "tampered");
    require(!macFixtureTool(fixture, L"/usr/bin/codesign", L"--verify --deep --strict image/QuotaGadget.app"),
            "tampering breaks the fixture app seal");
    require(macFixtureTool(fixture, L"/usr/bin/hdiutil",
                           L"create -srcfolder image -size 8m -fs HFS+ -format UDRW tampered.dmg")
                .has_value(),
            "create checksum-valid image with a broken app seal");
    const auto update = [&](const char* image) {
        payload = readFileBytes((fixture.root / image).wstring());
        require(payload.size() >= 65536 && payload.size() <= 16 * 1024 * 1024, "read real release image bytes");
        unsigned char hash[32];
        require(sha256(payload, hash), "hash the fixture image");
        manifest.clear();
        constexpr char hex[] = "0123456789abcdef";
        for (auto byte : hash) {
            manifest += hex[byte >> 4];
            manifest += hex[byte & 15];
        }
        manifest += "  " + std::string(appUpdate::assetName) + "\n";
        return appUpdate::run({}, target.wstring(), releaseFixture);
    };
    const auto clean = [&] {
        const auto mounted = macFixtureTool(fixture, L"/usr/bin/hdiutil", L"info");
        require(mounted && mounted->find("/release.dmg") == mounted->npos, "no updater image is left mounted");
        for (const auto& item : fs::directory_iterator(fixture.root))
            require(!item.path().filename().string().starts_with(".QuotaGadget.app.new-"),
                    "no staged bundle leaked");
    };
    require(update("tampered.dmg") == Result::Failed && readFileBytes((target / bundleMarker).wstring()) == "old",
            "reject a checksum-valid image containing a tampered bundle and preserve the original");
    clean();
    require(
        update("signed.dmg") == Result::Installed && readFileBytes((target / bundleMarker).wstring()) == "new" &&
            macFixtureTool(fixture, L"/usr/bin/codesign", L"--verify --deep --strict QuotaGadget.app").has_value(),
        "install a verified signed bundle from a real image");
    require(fs::status(target).permissions() == static_cast<fs::perms>(0755),
            "installed app bundle root is readable and traversable by other users");
    clean();

    fs::create_directory(fixture.root / "readonly");

    struct Detach {
        const FileFixture& fixture;
        bool attached = true;

        ~Detach() {
            if (attached) macFixtureTool(fixture, L"/usr/bin/hdiutil", L"detach -force readonly");
        }
    } detach{fixture};

    require(
        macFixtureTool(fixture, L"/usr/bin/hdiutil", L"attach -nobrowse -readonly -mountpoint readonly signed.dmg")
            .has_value(),
        "mount the signed image read-only");
    downloads = 0;
    const auto result = appUpdate::run({}, (fixture.root / "readonly/QuotaGadget.app").wstring(), releaseFixture);
    require(result == Result::NotWritable && downloads == 0,
            "read-only volume prevents asset downloads and installation");
    AppModel model(AppOptions{(fixture.root / "accounts.json").wstring()});
    auto task = model.prepareAppUpdate(true, nowEpochSeconds());
    require(task.has_value(), "manual check for read-only app");
    task->result = result;
    WorkerResult work = std::move(*task);
    require(!model.acceptWorkerResult(work, nowEpochSeconds()).relaunch &&
                model.view.appUpdateStatus == L"Move to Applications to update",
            "show the move-to-Applications guidance without requesting a relaunch");
    require(macFixtureTool(fixture, L"/usr/bin/hdiutil", L"detach readonly").has_value(),
            "detach the read-only fixture");
    detach.attached = false;
}
#endif
} // namespace

void appUpdateTests() {
    using appUpdate::Result;
    FileFixture fixture;
#ifdef _WIN32
    auto target = fixture.root / "fixture.exe";
    fixture.write(target, "old");
    const auto original = target;
#else
    auto target = fixture.root / "QuotaGadget.app";
    const auto original = target / bundleMarker;
    fixture.write(original, "old");
#endif
    const auto run = [&] {
        pageChecks = downloads = 0;
        return appUpdate::run({}, target.wstring(), releaseFixture);
    };
    draft = prerelease = false;
    includeManifest = true;
    apiStatus = pageStatus = manifestStatus = binaryStatus = 200;
    origin = "https://github.com/TTomGuo/QuotaGadget/releases/download/";
    constexpr auto tagPage = "https://github.com/TTomGuo/QuotaGadget/releases/tag/";
    apiStatus = 503;
    require(run() == Result::Failed && !pageChecks && !downloads, "only API rate limits trigger fallback");
    for (auto status : {403UL, 429UL}) {
        apiStatus = status;
        finalUrl = tagPage + std::string("v") + std::string(appVersion);
        require(run() == Result::Current && pageChecks == 1 && !downloads,
                "rate-limited check resolves current version");
    }
    for (const char* url : {"https://other.example/TTomGuo/QuotaGadget/releases/tag/v2.0.0",
                            "https://github.com/other/QuotaGadget/releases/tag/v2.0.0",
                            "http://github.com/TTomGuo/QuotaGadget/releases/tag/v2.0.0"}) {
        finalUrl = url;
        require(run() == Result::Failed && !downloads,
                "reject a redirected tag outside the expected release origin/path");
    }
    for (const char* suffix :
         {"", "2.0.0", "v02.0.0", "v2.0.0/other", "v2.0.0?x", "v2.0.0#x", "v2.0.0-rc.1", "v2.0.0+meta"}) {
        finalUrl = tagPage + std::string(suffix);
        require(run() == Result::Failed && !downloads, "only a single stable vX.Y.Z tag can select an asset");
    }
    finalUrl = tagPage + std::string("v2.0.0");
    pageStatus = 404;
    require(run() == Result::Failed && !downloads, "failed release page cannot select assets");
    apiStatus = pageStatus = 200;
    for (const auto& version : {std::string("v1.1.1"), "v" + std::string(appVersion)}) {
        tag = version;
        require(run() == Result::Current && !downloads, "no downgrade or same-version asset download");
    }
    tag = "V2.0x.0";
    require(run() == Result::Failed && !downloads, "reject malformed SemVer");
    tag = "V2.0.0";
    draft = true;
    require(run() == Result::Current && !downloads, "ignore draft release");
    draft = false;
    prerelease = true;
    require(run() == Result::Current && !downloads, "ignore prerelease");
    prerelease = false;
    includeManifest = false;
    require(run() == Result::Failed && !downloads, "missing checksum asset prevents downloads");
    includeManifest = true;
    origin.erase(4, 1);
    require(run() == Result::Failed && !downloads, "reject HTTP asset URLs");
    origin.insert(4, 1, 's');
    require(appUpdate::run({}, (fixture.root / "absent" / "app").wstring(), releaseFixture) ==
                    Result::NotWritable &&
                !downloads,
            "preflight precedes downloads");
    const auto name = std::string(appUpdate::assetName);
    manifest = std::string(64, '0') + "  " + name + ".other\r\n";
    require(run() == Result::Failed && downloads == 1, "manifest requires exact asset name");
    manifest = "A1B7765762039A484E2F013DA15B66CAB4A4247191CEBCADE0B6A6763A7E7A4B *" + name + "\r\n";
    payload = "MZ" + std::string(65534, 'X');
    manifestStatus = 404;
    require(run() == Result::Failed && downloads == 1, "missing checksum response prevents binary download");
    manifestStatus = 200;
    binaryStatus = 302;
    require(run() == Result::Failed && downloads == 2, "an unhandled asset redirect cannot install");
    binaryStatus = 200;
    const auto originalOnly = [&] {
        return readFileBytes(original.wstring()) == "old" &&
               std::distance(fs::directory_iterator(fixture.root), fs::directory_iterator{}) == 1;
    };
    manifest.front() = '0';
    require(run() == Result::Failed && downloads == 2 && originalOnly(),
            "tampered checksum is rejected, preserves the original and leaves no stage");
    manifest.front() = 'A';
    apiStatus = 403;
    tag = "v2.0.0";
    payload.back() = 'Y';
    require(run() == Result::Failed && pageChecks == 1 && downloads == 2 && originalOnly(),
            "fallback rejects a corrupted binary, preserves the original and leaves no stage");
    payload.back() = 'X';
    unsigned char digest[32];
    require(sha256(payload, digest) && digest[0] == 0xa1 && digest[31] == 0x4b, "platform SHA-256");
#ifdef _WIN32
    const auto old = target.wstring() + L".old", staged = target.wstring() + L".new";
    KernelHandle locked(
        CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    require(locked && run() == Result::Failed && !fs::exists(old) && !fs::exists(staged) &&
                readFileBytes(target.wstring()) == "old",
            "a locked target prevents a swap without leaving staging files");
    locked.close();
    apiStatus = 429;
    require(run() == Result::Installed && pageChecks == 1 && readFileBytes(target.wstring()) == payload &&
                !fs::exists(staged) && readFileBytes(old) == "old",
            "verified fixture installed and original retained");
#else
    macUpdateImages(fixture, target);
#endif
}

void appUpdateSettingsTests() {
    FileFixture fixture;
    const auto file = (fixture.root / L"accounts.json").wstring();
    require(parseConfigJson(R"({"autoUpdateClis":false})").autoUpdateApp,
            "legacy CLI preference is independent of the app updater default");
    require(!parseConfigJson(R"({"autoUpdate":false})").autoUpdateApp, "legacy auto-update opt-out is honored");
    fixture.write(file, R"({"autoUpdateApp":false,"autoUpdate":true,"future":{"nested":[17,"keep"]}})");
    auto config = loadConfigFile(file);
    require(!config.autoUpdateApp && !config.lastAppUpdateUtc && !config.appUpdateRetryUtc,
            "app preference takes precedence over the legacy auto-update key");
    config.lastAppUpdateUtc = 1'800'000'010;
    config.appUpdateRetryUtc = 1'800'003'600;
    saveConfigFile(file, config);
    config = loadConfigFile(file);
    const auto saved = Json::parse(readFileBytes(file));
    require(!config.autoUpdateApp && config.lastAppUpdateUtc == 1'800'000'010 &&
                config.appUpdateRetryUtc == 1'800'003'600 && !saved["autoUpdate"].flag(true) &&
                !saved["autoUpdateApp"].flag(true) && saved["future"]["nested"].dump() == R"([17,"keep"])",
            "app preferences survive a reload");
    for (auto key : {"autoUpdateClis", "lastCliUpdateUtc", "cliUpdateRetryUtc", "cliUpdateRetryMask"})
        require(!saved.contains(key), "saving app settings does not introduce legacy CLI keys");
    auto hasAction = [](const Layout& layout, Action action) {
        return std::any_of(layout.regions.begin(), layout.regions.end(),
                           [&](const Region& item) { return item.hit.action == action; });
    };
    View view;
    view.face = Face::Settings;
    auto layout = makeLayout(config, view);
    const auto findLabel = [&](std::wstring_view text) {
        return std::find_if(layout.items.begin(), layout.items.end(),
                            [&](const Item& item) { return !item.wrap && item.text == text; });
    };
    const auto label = [&](std::wstring_view text) { return findLabel(text) != layout.items.end(); };
    for (const auto* removed :
         {L"Accounts", L"Add account", L"Preferences", L"Updates", L"Auto-update app", L"Auto"})
        require(!label(removed), "redundant Settings labels removed");
    require(label(L"No accounts") && label(L"System") && label(L"Auto-update") && !label(L"✓ Auto-update") &&
                label(appVersionWide) && label(L"Check") && hasAction(layout, Action::AutoUpdateApp) &&
                hasAction(layout, Action::UpdateApp),
            "manual check works with auto off");
    config.autoUpdateApp = true;
    layout = makeLayout(config, view);
    require(label(L"✓ Auto-update") && label(L"Check"), "auto on is checked and retains manual Check");
    const auto control = [&](Action action) {
        const auto region = std::find_if(layout.regions.begin(), layout.regions.end(),
                                         [&](const Region& item) { return item.hit.action == action; });
        require(region != layout.regions.end(), "settings control exists");
        return region->rect;
    };
    for (auto action : {Action::AutoUpdateApp, Action::UpdateApp}) {
        const auto rect = control(action);
        require(layout.hit(rect.x + rect.w / 2, rect.y + rect.h / 2).action == action,
                "Updates control responds at its center");
    }
    const auto always = control(Action::AlwaysOnTop), startup = control(Action::ToggleStartup);
    require(control(Action::ThemeAuto).y < always.y && always == Rect{22, startup.y, 117, 26} &&
                startup == Rect{147, always.y, 117, 26} && always.x + always.w < startup.x,
            "Theme precedes two full, non-overlapping preference pills on one row");
    const auto update = control(Action::UpdateApp), quit = control(Action::Quit);
    const auto autoPill = control(Action::AutoUpdateApp);
    require(autoPill == Rect{52, quit.y, 94, 24} && update == Rect{150, quit.y, 84, 24} &&
                autoPill.x + autoPill.w < update.x && update.x + update.w < quit.x &&
                control(Action::ThemeAuto).x < control(Action::ThemeLight).x &&
                control(Action::ThemeLight).x < control(Action::ThemeDark).x,
            "Auto-update, Check and Quit share the footer. System, Light and Dark are in order");
    view.status = L"Could not save settings.";
    layout = makeSettingsLayout(config, view);
    require(std::any_of(layout.items.begin(), layout.items.end(),
                        [&](const Item& item) { return item.text == view.status && item.rect.w >= 240; }) &&
                !hasAction(layout, Action::Cancel),
            "finished sign-in or save errors use the full status row");
    view.status.clear();
    view.updatingApp = true;
    layout = makeLayout(config, view);
    require(label(L"Check"), "background check does not announce itself");
    view.manualUpdateFeedback = true;
    layout = makeLayout(config, view);
    require(!hasAction(layout, Action::UpdateApp) && label(L"Checking…") &&
                control(Action::AutoUpdateApp) == autoPill,
            "cannot re-check while busy, but Auto remains available");
    view.updatingApp = false;
    view.appUpdateStatus = L"Up to date";
    layout = makeLayout(config, view);
    require(control(Action::UpdateApp) == update && label(L"✓ Up to date") &&
                control(Action::AutoUpdateApp) == autoPill,
            "can re-check or toggle Auto after a compact result");
    for (auto status : {L"Updated · Restarting…", L"Run installer to update", L"Move to Applications to update"}) {
        view.appUpdateStatus = status;
        layout = makeLayout(config, view);
        require(control(Action::UpdateApp) == update && control(Action::AutoUpdateApp) == autoPill &&
                    control(Action::Quit) == quit && label(L"✓ Auto-update") &&
                    view.tooltip(layout.hit(update.x, update.y)) == status,
                "long feedback remains available without moving controls or hiding Auto-update");
    }
    view.appUpdateStatus = L"Updated · Reopen app";
    layout = makeLayout(config, view);
    require(label(L"✓ Updated"), "manual install with a relaunch failure retains update feedback");
    view.appUpdateStatus = L"App check failed";
    layout = makeLayout(config, view);
    require(label(L"Retry") && control(Action::UpdateApp) == update && control(Action::AutoUpdateApp) == autoPill,
            "action needed restores Auto and the compact Check footprint");
    view.setFace(Face::Gadget);
    view.setFace(Face::Settings);
    layout = makeLayout(config, view);
    require(label(L"Check"), "reopening Settings clears the badge");
    AppOptions options{file};
    options.isolated = true;
    AppModel isolated(std::move(options));
    isolated.view.face = Face::Settings;
    isolated.config.autoUpdateApp = true;
    layout = makeLayout(isolated.config, isolated.view);
    require(!isolated.prepareAppUpdate(true, isolated.appDue) &&
                !isolated.prepareAppUpdate(false, isolated.appDue) &&
                layout.hit(update.x + update.w / 2, update.y + update.h / 2).action != Action::UpdateApp &&
                label(appVersionWide),
            "isolated mode prevents manual and automatic update work");
    isolated.view.manualUpdateFeedback = true;
    isolated.view.appUpdateStatus = L"Updated · Restarting…";
    layout = makeLayout(isolated.config, isolated.view);
    require(!hasAction(layout, Action::UpdateApp) && control(Action::AutoUpdateApp) == autoPill &&
                label(L"✓ Auto-update"),
            "isolated mode keeps Auto and suppresses manual feedback even with a stale result");
    view.face = Face::Gadget;
    for (bool compact : {false, true}) {
        config.style = compact ? DisplayStyle::Compact : DisplayStyle::Normal;
        layout = makeLayout(config, view);
        require(!hasAction(layout, Action::AutoUpdateApp) && !hasAction(layout, Action::UpdateApp),
                "Radial modes have no app update controls");
    }
}

} // namespace qg::test
