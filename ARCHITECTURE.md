# Architecture

QuotaGadget has one mutable model per host. Native events and completed jobs meet on the UI thread.
The shared layout produces both the drawing commands and the hit regions for a frame.
See the [UI specification](UI_DESIGN.md) for geometry, input and color. See the [changelog](CHANGELOG.md) for release boundaries.

## Dependency rules

Arrows point from an including layer to a permitted dependency. A layer can skip ranks.
The two rank-4 hosts are siblings. Neither can include the other.

```mermaid
flowchart RL
    W["app · Windows entry"] --> U["ui · state, layout, Win32 host"]
    M["mac · AppKit host and native services"] --> U
    U --> P["providers · account and release protocols"]
    P --> S["platform · OS contracts and Windows services"]
    S --> C["core · values, parsing, time"]
```

| Rank | Source | Owns |
| --- | --- | --- |
| 0 | [core](src/core/) | UTF-8 and UTC conversions, SemVer, JSON, account identity, quota arithmetic and persistence schemas. No renderer or OS calls are needed to interpret a snapshot. |
| 1 | [platform](src/platform/) | Paths, atomic publication, cancellation, child processes, HTTP, installation and shell integration. Headers expose the shared contracts. |
| 2 | [providers](src/providers/) | Provider gates, local discovery, login, quota adapters, reset redemption and GitHub release checks. |
| 3 | [ui](src/ui/) | Shared model, tasks, display lists, input regions and reorder state. Windows also builds the HWND host, renderer and presentation surfaces from this directory. |
| 4 | [app](src/app/) and [mac](src/mac/) | Windows launch and singleton lifetime. macOS launch, dispatch, AppKit presentation and implementations of platform contracts. |

[Windows](build/build-cpp.ps1) and [macOS](build/build-mac.sh) enforce the following before compilation.

- Both lints skip symbolic links and dot-prefixed files and directories. Extension matching ignores case.
- For `.h`, `.cpp` and `.mm` under `src/`, strip `//` tails and inspect literal include/import directives.
  Match normalized paths case-insensitively after folding separators, resolving dot segments and stripping a leading `src/`.
  Reject upward edges and cross-host edges. Same-layer includes are allowed.
- Keep the Win32 and DirectX header families matched by the build scripts out of core.
  Keep AppKit, Cocoa, Foundation, CoreGraphics, CoreText, ImageIO, Security, ServiceManagement, QuartzCore and CoreServices framework headers out of ranks 0–3.
- Reject the standalone token `virtual` on other source lines. These are lexical checks. They cannot resolve macros or prove a transitive include graph.
- Check `.h`, `.cpp`, `.mm`, `.ps1` and `.sh` under `src/` and `tests/` for carriage returns and trailing spaces or tabs. In `src/` also reject standalone `TODO`, `FIXME`, `HACK` and `XXX`. Only ASCII letters, digits and underscores count as word characters, so `éTODO` fails.
- Reject case-insensitive basename collisions in a flat object directory. Windows checks shared, entry and test translation units together. macOS checks the shared objects in each architecture slice.

Windows compiles C++20 for x64 with `/W4 /WX /GR-` and links with `/WX`. `/GR-` disables C++ RTTI. The link uses `/MT` with `/NODEFAULTLIB:libucrt.lib` and `ucrt.lib` for the system Universal CRT.
macOS compiles C++20 and Objective-C++ with ARC and `-Wall -Wextra -Werror`, runs tests on the native slice, verifies both `arm64` and `x86_64` with `lipo` and checks the ad-hoc signature before packaging the DMG.

## From a request to a frame

```mermaid
flowchart LR
    H["Native input or timer"] --> J["Workers · WorkerResult"]
    J --> P["Providers · fetchQuota or other operation"]
    P --> D["Joined or dispatched completion"]
    D --> A["AppModel · acceptWorkerResult"]
    H -->|local action| A
    A -->|follow-up fetch| J
    A -->|AppConfig and View| L["Layout · items and regions"]
    L --> R["Renderer or drawLayout"]
    R --> S["Surface or NSView"]
    L -->|hit test| H
    A -->|committed state| F["accounts.json or cache.json"]
```

The [Windows host](src/ui/GadgetWindow.cpp) and [AppKit delegate](src/mac/MainMac.mm) load settings and cached observations through [AppModel](src/ui/AppModel.cpp).
When configuration is absent, a non-isolated first launch submits discovery. Accepted accounts are persisted before their follow-up fetches.
Both hosts request quota refreshes at startup and every five minutes. Windows reevaluates visible ages every 30 seconds and checks a visible dock every 500 ms. The Mac timer runs every five seconds and checks the next fetch deadline.

### Account refresh state machine

```mermaid
stateDiagram-v2
    [*] --> Ready
    Ready --> Fetching: schedule account
    Fetching --> Fetching: coalesce duplicate request
    Fetching --> Handoff: worker returns
    Handoff --> Discarded: closing or row removed
    Handoff --> Published: windows or changed identity
    Handoff --> Failed: same identity and no windows
    Published --> Fetching: manual follow-up pending
    Failed --> Fetching: manual follow-up pending
    Published --> Ready: effects applied
    Failed --> Ready: effects applied
    Discarded --> [*]
```

- Match by `AccountSpec` (provider and profile), independent of row index. A pending automatic fetch can acquire one `repeatManual` follow-up. Another request against a manual fetch adds no work.
- An ordinary failure records a local reason on the previous snapshot. Its windows remain visible and `canUseSavedReset` stays false until a successful refresh clears the error. A row without readings can keep a validated email and tier from a failed fetch. Leave anonymous cached windows anonymous. If both emails are known and differ, replace the snapshot and evict the old readings from cache.
- A successful result with windows and no sample timestamp takes the completion time. The cache writer skips undated or empty snapshots. `WorkerEffects::fetch` borrows the completed task, so the host must consume it before that result leaves scope.
- `View::now` is a Unix-seconds snapshot. Zero disables aging of positive timestamps and filtering of future resets. A missing fetch time is stale even with no clock. The elapsed-age test is strictly greater than 900 seconds.
- Use `steadyMillis()` for process deadlines and reorder animation. A wall-clock adjustment can affect age labels and scheduled checks without changing drag interpolation.

## Ownership and cancellation

Only the UI thread edits the model, the job collection, native window state and retained layouts. Both hosts use [WorkerQueue](src/ui/Workers.cpp) to own stable list nodes, merge refreshes and mark cancelled sign-ins at handoff. Each node holds a fixed `WorkerResult` variant for fetch, add, discovery, update or reset.
The UI can inspect the stable tag and immutable fetch identity while the worker writes its result fields. Only the UI writes `repeatManual`. A worker never holds a pointer into the row vector.

| Boundary | Lifetime and synchronization |
| --- | --- |
| Windows | `WorkerQueue` arms a UI timer before starting the first thread. A successful `PostMessageW` reserves the node for the `finishedMessage` carrying its address in `LPARAM`. `finish` validates membership and waits for thread exit. If posting fails, the worker sets an atomic flag. The timer takes only flagged nodes whose thread handles have signaled. Both paths move the payload and erase the node once. |
| macOS | Both dispatch blocks retain the AppKit delegate, which owns the queue. The utility block calls `WorkerQueue::execute` before scheduling `finish:` on the main queue. Only that completion moves the result and erases the node. |
| Cancellation | [CancelSource](src/platform/Handles.h) owns a sticky atomic flag and a manual-reset event on Windows or a wakeup pipe on macOS. `CancelToken` borrows them. A release store or exchange publishes cancellation, an acquire load observes it, and the signal wakes blocked waits. A default token cannot stop. |
| Shutdown | Windows cancels first and keeps the completion HWND and drain timer alive until the queue empties. Destruction also waits for remaining handles. AppKit returns `NSTerminateLater` while jobs remain and replies after the last completion. Closing hosts discard results. |
| Test-only threads | [ProviderTestsWin.cpp](tests/ProviderTestsWin.cpp) uses `std::jthread` for login cancellation. The opt-in [Windows input test](tests/Tests.cpp) gives its tray and foreground peer separate threads. Production jobs use the native mechanisms above. |

One non-recursive mutex per `ProviderKind` serializes import probes, login and quota requests across accounts. `providerGate` retries a busy mutex after a cancellable 25 ms wait. Codex reset redemption takes the same gate. Distinct providers can progress concurrently.
`localEmail` acquires no gate for duplicate checks. After a failed fetch, Codex reads the profile's display claims under the provider gate. Neither path grants reset authority.

Cancellation is cooperative, so a result may arrive after a stop request. At handoff the host treats a stopped sign-in as cancelled even if the worker reported success.
If a worker throws, both hosts keep its current payload for completion. Discovery can return accounts found before the exception.

The [process contract](src/platform/Process.h) defaults to 90 seconds for usage and 600 seconds for login. A supplied monotonic deadline overrides those defaults. Codex app-server RPC uses 20 seconds. Both hosts discard ordinary login output and cap ordinary usage output at 4 MiB in total. RPC applies the 4 MiB cap to each line including its newline, independent of pipe read boundaries. It keeps the incomplete line between reads and scans only the new bytes for delimiters. One matching initialization reply permits exactly one follow-up request.

`ProcessResult` distinguishes a missing executable, timeout, cancellation, process failure and invalid data. Only success carries output. A clean exit before a complete RPC exchange indicates invalid data. Only explicit authentication evidence warrants login guidance.

## Native presentation

### Windows

[main.cpp](src/app/main.cpp) initializes the COM STA and requests per-monitor v2 DPI awareness. The normal launch path serializes installation and window creation with a per-scope mutex. A second interactive launch can signal the existing window.
The per-user installation target is `%LOCALAPPDATA%\Programs\QuotaGadget\QuotaGadget.exe` unless `QUOTAGADGET_INSTALL_DIR` overrides it. The startup lock is released before the message loop. The STA outlives graphics and shell objects.

- [GadgetPresentation.cpp](src/ui/GadgetPresentation.cpp) keeps separate card and strip windows, layouts and DPIs. Signed virtual-screen pixels can be negative. Client hits convert with `px × 96 / dpi` and keep fractions. Placement uses `std::lround(dip × dpi / 96)`. Popup extents use `std::ceil` to cover the final glyph. Saved floating coordinates use system-scale DIPs. The horizontal dock offset uses the strip DPI.
- [Taskbar.cpp](src/platform/Taskbar.cpp) clamps the offset with room for expanded controls. A horizontal Explorer tray can host a layered child. Child coordinates subtract the tray origin. A vertical tray, missing tray, failed attachment or initial child paint failure uses a topmost popup in screen pixels. The fallback hides for a hidden tray or covering fullscreen window. `TaskbarCreated` resets the failed-attachment record and restores shell registration.
- The strip returns `MA_NOACTIVATE` on every pointer press and leaves keyboard focus alone. This avoids activating `Shell_TrayWnd` through its child. The raw hit identifies the account for hover, menus and dragging. The two body hits map to `ToggleFlyout` before comparing action and index. Moving more than 4 horizontal DIPs latches a drag. A body click also requires an in-bounds release within 4 horizontal DIPs of the original screen position, even if Windows coalesces the move. Refresh and Float retain separate targets. The flyout anchors against the resting width even when the strip expands.
- [GadgetWindow.cpp](src/ui/GadgetWindow.cpp) separates activation from dismissal. On opening, show the card, request foreground once and restore keyboard focus if thread-active. Record actual foreground acquisition on show or activation. Only a subsequent `WA_INACTIVE` to another window can dismiss, excluding null, the card, strip, tray and Quick Menu. The 500 ms timer only synchronizes the strip.
- The fallback checks fullscreen coverage through the same foreground source as the activation path. Windows supplies the foreground HWND in production. The private tray tests supply their simulated peer.
- The header's `Action::Freshness` uses `IDC_HAND` and `TME_HOVER`. Recheck the target before showing the delayed hint in the nonactivating status window. A queued hint cannot replace an open menu or explicit feedback. Click or keyboard activation opens the shared `freshnessDetail` banner. In Compact, a failed or stale account opens its own details.
- A visible docked card, docked Settings and any Quick Menu share one temporary `WH_MOUSE_LL` listener. It excludes only visible card, strip and menu bounds, posts the session number for an outside press and passes the input onward. A new opening invalidates stale posts. A gesture or sign-in protects the card. Closing the last surface releases the hook and clears its borrowed owner, including external hide and destruction.
- The listener can dismiss without foreground ownership. Hook installation can fail, and [Windows can silently remove a timed-out hook](https://learn.microsoft.com/en-us/windows/win32/winmsg/lowlevelmouseproc). A visible flyout retries a failed install on its next layout. Until the listener works, outside presses can be missed. A second strip click, a delivered Escape and confirmed external deactivation still work. A menu that gets neither foreground nor a listener closes immediately.
- `SystemUsesLightTheme` selects the transparent strip and notification icon. `AppsUseLightTheme` supplies the System choice for every app-owned surface, including both Quick Menus. Explicit Light or Dark overrides that choice in every display mode. `WM_SETTINGCHANGE` and `WM_THEMECHANGED` refresh visible overlays and their DWM chrome in place, preserving menu selection, confirmation stage, capture and status text.
- [PopupHost](src/ui/Overlays.cpp) stores the borrowed derived object in `GWLP_USERDATA` at `WM_NCCREATE`. External `WM_NCDESTROY` detaches the surface and clears the C++ window state. During C++ destruction the derived handler is already gone, so the base clears `GWLP_USERDATA` **before** `DestroyWindow` can reenter the procedure. Status banners pass through hits.
- A Quick Menu requests foreground and capture. [Background capture](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setcapture) can miss outside clicks. The menu also forwards captured outside presses or the next activation HWND to the owner. If foreground lags, it requests a temporary [Escape hotkey](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerhotkey) until activation or close. Another registration can prevent this shortcut. Escape restores focus to the visible card if the hidden menu remains thread-active.
- Left press starts a gesture only after `GetCapture` confirms ownership. A change of owner, a move without `MK_LBUTTON` or a lost capture cancels it. A strip drag ignores only the synchronous `WM_CANCELMODE` sent while hiding its own foreground flyout. A later cancellation still ends the drag. On `WM_CAPTURECHANGED`, the menu hides and the card or strip cancels its gesture.
- [Renderer](src/ui/Renderer.cpp) shares DirectWrite formats, text layouts, geometry and icon sources. Each layout pass holds a lazy graphics reference across all its measurements. Target-specific brushes and bitmaps must be detached before resizing. The weak lookup lets the last owner release shared resources before COM teardown.
- [Surface](src/ui/Surface.cpp) normally presents premultiplied BGRA via Direct2D, a D3D11 WARP device, a DXGI swap chain and DirectComposition. A layered window uses a top-down DIB, a Direct2D DC target and `UpdateLayeredWindow`. The strip forces that path. An unchanged frame can be reused at the same size and DPI unless a commit is requested or the swap chain is stale.
- `Surface::paint` makes at most two attempts. On the composition path, `D2DERR_RECREATE_TARGET`, `DXGI_ERROR_DEVICE_RESET` and `DXGI_ERROR_DEVICE_REMOVED` reset the shared device and advance its generation. Other failures in the composition loop switch that window to layered presentation. A failed `GraphicsContext::initDevice` also resets the shared device. A layered paint failure releases only local resources.

### macOS

[main.mm](src/mac/main.mm) starts the AppKit delegate. An `NSStatusItem` displays a template gauge or the rendered quota strip.
The flyout is a borderless `NSPanel` with an `NSVisualEffectView`. Its anchor is the status button on its current screen, with a visible-frame fallback for parked buttons.
[ViewsMac.mm](src/mac/ViewsMac.mm) converts bottom-left screen points to flipped, top-left view points for hit testing. A drag compares two screen positions. Saved top distance is relative to the primary screen's top edge.

[RendererMac.mm](src/mac/RendererMac.mm) uses Core Text for measurement and Core Graphics for drawing. The full-color 2× menu bar bitmap follows the status button’s `effectiveAppearance`. The card, menu and banner inherit the application appearance in System mode or share the selected Light or Dark appearance. Tracked views and system color notifications schedule a layout pass. A visible menu reuses its rows and selection, and the banner keeps its message.
[OverlaysMac.mm](src/mac/OverlaysMac.mm) pairs local and global click monitors while a menu or docked panel needs outside dismissal.
`pointerChangedAt:` calls `hideStatus` for actual pointer activity. Explicit dismissal, hiding and deactivation also clear feedback. `arrange` calls `updatePointerAt:` directly, so a timer or completion cannot erase a stationary pointer's status banner. AppKit control hints and the status-item summary have separate lifetimes.
The sync label uses the shared hint with AppKit's pointing hand. Tab and Shift+Tab follow the header's enabled hit regions in Normal and the flyout. Return and Space dispatch the same action as a click.

## Local state and trust boundaries

The default root is `%APPDATA%\QuotaGadget` on Windows and `~/Library/Application Support/QuotaGadget` on macOS.
QuotaGadget sends no telemetry. Provider operations, account login and update checks can use the network.
Treat the data root as private. Cached account details are readable JSON, and an owned Codex profile can contain credentials.

| Data | Read and write rules |
| --- | --- |
| `accounts.json` | [Config.cpp](src/core/Config.cpp) preserves unknown settings and per-account fields. [FileSystem.cpp](src/platform/FileSystem.cpp) validates profiles and collapses legacy Claude duplicates. Missing settings yield defaults. Invalid settings fail loading. |
| `cache.json` | Optional array keyed by numeric provider ID and profile path. Each valid matching record supplies dated windows, tier, email and optional saved-reset count and expiries. Bad entries are skipped. Errors and live Codex IDs are excluded. Elapsed credits are filtered when the view is built. |
| `profiles/<32 hex digits>/` | A gadget-owned Codex home must be a validated direct child of the data root's `profiles` directory. A child CLI receives `CODEX_HOME` for that profile. Windows checks path components for reparse points. macOS checks symlinks and the resolved parent. |

Both JSON files use `writeFileAtomic`. Each save writes a fresh sibling, flushes its contents, then publishes by rename.
Windows uses `CREATE_NEW`, checks the byte count, calls `FlushFileBuffers`, closes the handle and calls `MoveFileExW` with replacement and write-through flags.
[PlatformMac.mm](src/mac/PlatformMac.mm) holds the parent directory descriptor through `openat`, `fsync` and `renameat`. A failed publication cleans up the private temporary file.
Each file has its own commit point. A settings write can succeed even if a subsequent cache write fails. The retained settings JSON advances after publication. Each loaded row shares its immutable account record with the input document, keeping unknown fields through reorder, removal and Undo. A later save can therefore retain both the original input and latest published document. A concurrent settings save during a slider drag writes the last committed opacity.

`DisplayStyle` selects Normal, Compact or Taskbar. The JSON keys keep their existing spellings. On load, `taskbar` wins over `collapsed`, which falls back to the legacy `compact` flag.

### Provider inputs

[HttpReply](src/platform/Http.h) carries a numeric HTTP status, parsed data and a typed failure. [WinHTTP](src/platform/Http.cpp) and [NSURLSession](src/mac/HttpMac.mm) separate timeouts, other network errors, cancellation and invalid responses. They discard non-2xx bodies. A malformed or oversized success yields no usable document. Build display errors from local text and numeric statuses only. Keep credentials, headers, response bodies, CLI output and exception text out of feedback and cache records.

On macOS, a loopback `NSURLErrorTimedOut` while opening the connection counts as `HttpFailure::Network`. The delegate records `HttpFailure::Timeout` if transaction metrics show a request start, the task sent bytes or an HTTP status arrived. Expiry of the separate 4-second loopback budget still returns `HttpFailure::Timeout`.

| Adapter | Authority and fallback |
| --- | --- |
| [Codex](src/providers/CodexProvider.cpp) | Read `auth.json` from the default `.codex` home or a validated owned profile. Query usage and reset details over HTTPS at `chatgpt.com`. Only an owned profile can exchange an expired credential at `auth.openai.com` and rewrite it. Reread the original bytes after exchange to respect an intervening login. Only owned profiles can use the CLI quota fallback for unavailable usage or transport. A final authentication rejection or rate limit ends that fetch. |
| [Claude](src/providers/ClaudeProvider.cpp) | Read `plan-usage-history.json` from Claude Desktop data directories. Versions 1 and 2 require a newest sample with an organization and usable quota fields. Sample timestamps are milliseconds. Reject skew over 60 seconds into the future or data over two hours old. [ProviderCommon.cpp](src/providers/ProviderCommon.cpp) may read `oauthAccount.emailAddress` in `.claude.json` for display. No Claude CLI, OAuth request, token lookup or Keychain access. |
| [Antigravity](src/providers/AntigravityProvider.cpp) | Inspect local `hub_*.json` records, validate process, port and CSRF data, then query the loopback daemon at `127.0.0.1`. A recognized reply is authoritative even with no windows. Otherwise use `agy` if available. The CLI tier cache is keyed by email, lasts up to six hours and can be bypassed by a manual refresh. |

- Codex can exchange once on an owned profile's first 401. Exchange errors identify token refresh. A final 401, 403 or 429 skips the CLI. A failed CLI probe preserves a specific usage error. If an owned profile has only an account ID, report the CLI outcome.
- Claude distinguishes absent or old history, unreadable data and missing quota fields. An explicitly empty organization suggests checking the Desktop login. No network call is needed to make that distinction.
- Antigravity tracks the best evidence across both RPC methods, ports and live hubs. A usable CLI reading wins. When the CLI returns an error or no usable windows, retain its validated identity and prefer a specific daemon failure. A missing daemon and CLI prompt the user to open Desktop.
- Antigravity maps known pool and period combinations to local names. Provider parsing, cache reads and writes, and account labels share field-specific checks. Email aliases retain `+` and `=` in the local part. Reject embedded credential markers, including mixed-case authorization schemes.

A **saved reset** needs separate authorization. `selectResetRow` snapshots account, email and live ID. Both selection and confirmation recheck eligibility, active expiries and in-flight work.
Under the Codex gate, `consumeCodexReset` checks a nonempty matching on-disk account ID before CLI launch and again during the handshake. One request carries a fresh idempotency key. A confirmed reset or already-redeemed response triggers a manual refresh. An ambiguous outcome asks the user to refresh instead of spending a second credit.

### Updates

[AppUpdater.cpp](src/providers/AppUpdater.cpp) checks the latest GitHub release. It ignores drafts and prereleases and requires a higher valid semantic version. Only HTTP 403 or 429 enables a HEAD fallback to this repository's release URL.
When API metadata is available the asset names and download URLs must match that tag uniquely. The checksum manifest is capped at 64 KiB and must name the platform asset unambiguously.
The download must be at least 64 KiB and at most 16 MiB. Windows also checks the `MZ` prefix. The SHA-256 digest must match `SHA256SUMS.txt` before replacement. The digest and payload come from the same release, so integrity depends on the release publisher.

[Windows staging](src/platform/AppInstall.cpp) reserves a `.new` sibling, moves the prior executable to `.old` and attempts rollback if publication fails.
[Mac staging](src/mac/AppInstallMac.mm) mounts the DMG read-only, copies the bundle into a private sibling, checks its signature and attempts a swap with a two-rename fallback.
Only `Installed` requests relaunch. Automatic checks normally run every 12 hours. Failure schedules a one-hour retry. [initialDue](src/core/Core.cpp) delays a first or overdue check by ten seconds and clamps pending retries between ten seconds and one hour from launch.

## Windows import budget

`Assert-InboxImports` reads regular and delay-load names from `dumpbin.exe /nologo /imports`.
It rejects an empty list, an unknown name or more than **20** import entries. The x64 build has these 20 direct imports.
Restricting direct imports to Windows components keeps the executable deployable without a separate runtime bundle.

| Responsibility | Direct DLLs |
| --- | --- |
| Handles, processes and COM | `KERNEL32.dll`, `ole32.dll` |
| Window messages, GDI surfaces and shell | `USER32.dll`, `GDI32.dll`, `SHELL32.dll` |
| Registry, digest and HTTP | `ADVAPI32.dll`, `bcrypt.dll`, `WINHTTP.dll` |
| Graphics, composition, window chrome and type | `d2d1.dll`, `d3d11.dll`, `dcomp.dll`, `dwmapi.dll`, `DWrite.dll` |
| System CRT allocation and startup | `api-ms-win-crt-heap-l1-1-0.dll`, `api-ms-win-crt-runtime-l1-1-0.dll` |
| System CRT strings, locale and I/O | `api-ms-win-crt-string-l1-1-0.dll`, `api-ms-win-crt-locale-l1-1-0.dll`, `api-ms-win-crt-stdio-l1-1-0.dll` |
| System CRT math and calendar | `api-ms-win-crt-math-l1-1-0.dll`, `api-ms-win-crt-time-l1-1-0.dll` |

The allowlist also accepts `dxgi.dll`, `ucrtbase.dll`, `windowscodecs.dll` and names matching `api-ms-win-crt-[a-z0-9-]+\.dll` within the same cap.
Linked libraries, COM-activated components and transitive dependencies can differ from this direct import table.

## Verification

Run from the repository root. The [Windows build](build/build-cpp.ps1) and [Mac build](build/build-mac.sh) both support a lint-only invocation.
The format command below uses clang-format 19.1.7 and the checked-in [.clang-format](.clang-format).

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build\build-cpp.ps1 -LintOnly
$files = @(git ls-files 'src/*.h' 'src/*.cpp' 'src/*.mm' 'tests/*.h' 'tests/*.cpp' 'tests/*.mm')
uvx --from clang-format==19.1.7 clang-format --dry-run --Werror @files
powershell -NoProfile -ExecutionPolicy Bypass -File build\build-cpp.ps1 -OutDir obj\stage -RenderPreviews obj\previews
```

```sh
bash -n build/build-mac.sh
bash build/build-mac.sh --lint-only
bash build/build-mac.sh --render-previews obj/mac-previews
```

- [Tests.cpp](tests/Tests.cpp) runs 37 Windows groups against the same shared objects as the app. [WindowChromeTests.cpp](tests/WindowChromeTests.cpp) creates real HWNDs under a private tray parent and simulates foreground denial and split themes. Its standard group dispatches mouse data through the hook callback and the native queue without sending input to other apps. Keep the desktop quiet during the separate foreground, capture and z-order assertions.
- [PixelLegibilityTests.cpp](tests/PixelLegibilityTests.cpp) maps each `Action` and requires every ID to be exercised in each app and host palette. An exhaustive switch catches new enum members. Each control must own the expected label or glyph. Drag grips are pointer-only, keyboard reordering uses the row, and the two toggle gestures use existing hit regions. Disabled commands ignore presses. The Quick Menu uses one highlight for hover, held press and keyboard selection. [UI design](UI_DESIGN.md#measurement-reference) describes the ink tests.
- At 96 and 192 DPI the pixel matrix checks failed and stale sync labels in every interaction state. It binds cached, uncached, wrapped and trimmed reasons to the correct account and viewport. Live checks exercise the cursor, delayed hint, activation, banner, focus and flyout with failed rows.
- [PixelReadback.cpp](tests/PixelReadback.cpp) paints every scene through real `Surface` instances. It compares every premultiplied BGRA byte in the layered DIB and presented DXGI buffer against fresh WIC and offscreen DXGI renders. It rejects silent fallback, invalid premultiplication and single-bit corruption. A separate analytic scene checks source-over ordering and clip boundaries, including the first draw after the clip ends.
- Run `obj\stage\obj\QuotaGadgetTests.exe --taskbar-input` separately in an unlocked interactive session. It switches briefly to a private desktop, starts an isolated widget with a separate-process tray and foreground peer, and routes real input through Windows. A thread-local activation veto exercises denied menu handoffs. Both the attached child and topmost fallback must move beyond the drag latch over the peer, clamp at the placement margin and return before release.
- The controller puts the suspended input child in a kill-on-close Job Object before resuming it. The isolated release inherits membership. Closing the controller's only job handle ends any surviving descendants. The watchdog allows 40 seconds and restores the original desktop and cursor if the session stayed on the private desktop.
- The routed test reads each visible HWND with `PrintWindow` and the desktop with `BitBlt` after a DWM fence. It checks the strip, both floating modes, flyout, Settings, menu and banner against WIC, including theme changes with open overlays and DPI changes in Normal and Settings. Settings must pass all four palette pairs at 96 DPI. Mean maximum-channel error must be at most 1. At least 90% of each glyph's reference pixels must match within 16 channel levels. The desktop pixels must also pass the foreground contrast check.
- Optionally pass the newly built executable as the second argument to probe its entry point, resources and an isolated synthetic account. Set `QUOTAGADGET_TEST_PROOFS` to save pairs of raw RGB print images and desktop composites. A print image can have black behind transparent pixels.

```powershell
$env:QUOTAGADGET_TEST_PROOFS = "$PWD\obj\live-proofs"
& obj\stage\obj\QuotaGadgetTests.exe --taskbar-input obj\stage\QuotaGadget.exe
```

- On the verification workstation, the local foreground launcher accepts a complete child command. For example, run `& obj\no-tooltip-foreground.exe 'obj\stage\obj\QuotaGadgetTests.exe'`. The launcher is an ignored local helper. A fresh checkout can run `obj\stage\obj\QuotaGadgetTests.exe` directly in a foreground terminal.
- The Windows build checks the 256 × 256 Explorer icon using a uniquely named copy to avoid the shell cache. [Preview.cpp](tests/Preview.cpp) renders the synthetic [preview scenes](tests/PreviewScenes.h) through the native renderer, including the 192-DPI scenes used in the [README](README.md). macOS has a [separate native harness](tests/mac/PreviewMac.mm).
- For an offline interactive session, pass `--isolated --config <scratch>/accounts.json --no-tray` to the executable. Put synthetic accounts and an optional sibling `cache.json` outside the real gadget, Codex and Claude data trees. The files can still change. The host suppresses live discovery, refresh, sign-in, redemption, startup registration and self-update. A custom path requires isolation, and the configuration cannot itself be named `cache.json`.

### Golden preview comparison

Use the same Windows graphics stack, fonts, locale and fixtures for both builds. The Windows set contains 336 PNGs, including 32 sync diagnostics and twelve 192-DPI app surfaces on the opposite desktop palette.
The build's required-file check is a smoke test. Compare the complete name sets and all file contents in two separate render directories.
The following PowerShell 7 example assumes a retained reference under `obj\reference` and new output in `obj\previews`.

```powershell
$before = @(Get-ChildItem -LiteralPath obj\reference -File -Filter *.png | Sort-Object Name)
$after = @(Get-ChildItem -LiteralPath obj\previews -File -Filter *.png | Sort-Object Name)
if ($before.Count -ne 336 -or $after.Count -ne $before.Count) { throw 'Preview count changed' }
for ($i = 0; $i -lt $before.Count; $i++) {
    $a = $before[$i]
    $b = $after[$i]
    if ($a.Name -cne $b.Name -or
        ![Linq.Enumerable]::SequenceEqual[byte]([IO.File]::ReadAllBytes($a.FullName),
                                               [IO.File]::ReadAllBytes($b.FullName))) {
        throw "Preview mismatch at $($a.Name)"
    }
}
```
