# QuotaGadget architecture

QuotaGadget shares a C++20 model and layout between a Windows x64 desktop widget and a macOS 13+ Universal menu-bar app.
It reads quota for configured CLI accounts and displays the latest results in
Normal and Compact views. Settings, cached quota, and isolated profiles live
under the gadget's application data directory.

## Dependency direction

```mermaid
flowchart TD
    App["Win32 or AppKit entry point"]
    UI["UI"]
    Providers["Providers"]
    Platform["Platform"]
    Core["Core"]
    App --> UI
    UI --> Providers
    Providers --> Platform
    Platform --> Core
```

An arrow points from a caller to a dependency. Modules can also use lower layers
directly. The build links the entry point and resources with the four layers.
The test executable connects the same layers to fixtures and offscreen rendering.

## macOS host

`src/mac` supplies the Objective-C++ AppKit entry point, CoreGraphics/CoreText renderer, and platform implementations. A draggable `NSPanel` hosts the desktop widget across Spaces. An optional `NSStatusItem` toggles its visibility. The same layout regions drive drawing and hit testing, including the Settings face. Provider work runs off the main thread and returns results to the AppKit thread. Isolated mode uses the supplied fixture directory and disables discovery, sign-in, quota requests, and updates.

The Finder-launched app resolves CLI executables using the augmented child PATH. Configuration, cache, and owned profiles live under `~/Library/Application Support/QuotaGadget`. Launch at login uses ServiceManagement. `build/build-mac.sh` builds and verifies the signed Universal bundle from both architecture slices.

`MainMac` owns the app lifecycle, card arrangement, status item, and actions.
`ViewsMac` handles drawing, hit testing, and dragging. `OverlaysMac` manages
the hover toolbar, tooltips, and quick menu. `TasksMac` runs worker tasks and
applies their results on the main thread.

## Core

- `Types` defines providers, account identities, quota windows and quota order.
  It includes quota percentages and countdowns; its path helpers use `std::filesystem::path`.
- `Core` handles Unicode scalars, UTF-8/wide strings, ISO timestamps, app version comparison and update scheduling.
- `Json` reads and writes the persistence and provider payload formats.
  Windows uses `std::from_chars` and `std::to_chars` for locale-independent numbers.
  macOS uses C-locale conversion functions. Both preserve binary64 round trips.
- `Config` maps JSON to settings and cached quotas. It recognizes older
  preferences, retains unknown fields when rewriting settings, and matches
  cached rows to configured accounts. Legacy quota labels are normalized for display.

Core translation units reject Win32 headers at compile time. The shared layers never include AppKit host headers.

## Platform

- `Handles` owns Win32 handles and their matching cleanup functions. It also
  defines the cancellation event and scoped SRW lock guards.
- `FileSystem` uses `std::filesystem` on both platforms for file and directory
  queries and temporary tree removal. Isolated path validation and atomic writes
  use native filesystem APIs. On macOS, `PlatformMac` creates private directories.
- `Process` launches hidden children with an explicit handle list and a kill-on-close
  job object. It bounds command runtime, reads stdout in chunks, and exchanges
  JSON-RPC lines for provider handshakes. Both hosts share reply framing and request sequencing in `RpcHandshake`; native code owns pipes, cancellation and deadlines. `Process` also checks the PID supplied by the
  Antigravity daemon.
- `Http` owns WinHTTP requests. `System` handles the tray icon, theme preference,
  and Windows startup registration.

## Providers

`ProviderCommon` locates CLI executables and coordinates refresh, login, and
discovery. Provider modules interpret usage, identity, and tier responses.
Codex reads OAuth quota and can query the local CLI for an owned profile.
Claude reads quota samples from local Claude Desktop usage history.
Antigravity checks its local daemon, then uses the CLI and caches the tier.
The providers treat imported default credentials as read-only.

`AppUpdater` checks GitHub for a newer stable QuotaGadget release, checks that the
install location is writable, and verifies the download against `SHA256SUMS.txt`
using the OS SHA-256 implementation. `AppInstall` stages and replaces the
executable or verified app bundle. The native host relaunches after a successful swap.

## Workers and window state

Each native host owns one `AppModel` on its UI thread. The model loads settings and cache,
applies preference and account changes, and restores rows on a failed settings write.
It prepares sign-ins and app updates and merges typed worker results. A completed result
identifies the accounts to fetch next, including a manual refresh queued during a poll.

With **Auto-update** enabled, the host checks for a QuotaGadget update after
10 seconds on an overdue launch, 12 hours after a successful check, or one hour
after a transient failure. The Settings footer's **Check** button also works
when automatic checks are off. Isolated mode disables both entry points.

`Workers` runs fetch, sign-in, discovery, reset, and app update work on either host.
Windows uses `WorkerQueue` and posts `WM_APP + 1`. AppKit dispatches completion to the
main queue. Each job owns a cancellation source. Both hosts wait for outstanding
jobs at shutdown. A provider's exclusive `SrwLock` serializes refresh, sign-in,
import checks, and Codex reset operations.

## Rendering and interaction

`GadgetLayout` and `SettingsLayout` use the shared `Builder` to build hit regions and draw commands in DIPs.
On Windows, `GadgetWindow` dispatches native messages and jobs; `GadgetPresentation` handles arrangement, pointer input and settings actions.
`OverlayLayout` builds the shared tooltip and hover bar. Native renderers supply text measurement, and the window shells place the overlays. Tray and status-item summaries come from `GadgetLayout`.

`Renderer` draws Direct2D geometry and DirectWrite text. `Surface` presents a
premultiplied-alpha WARP swap chain through DirectComposition and uses a layered
window when composition is unavailable.

A mode change resizes with `SWP_NOREDRAW`, paints synchronously, and commits
composition before regular invalidation resumes. A rounded glass fill and
transparent corners define the perimeter. In `Overlays`, a common `PopupHost` binds each native handle to its popup, validates paints and detaches on destruction. `TooltipWindow` uses that host. It measures text with the same DirectWrite formats as the renderer,
fits it to the monitor, and places the popup clear of the owner where space allows.
The widget and tray share `PopupMenuWindow` for their context menus. It uses the
same renderer and glass surface, fits the anchor monitor's work area, and posts
the selected action to the gadget after dismissing.

The Settings opacity slider adjusts the Normal and Compact card background from
0% to 100%. Both native renderers apply that alpha to the card glass. Quota text
and gauges remain legible across the range.

## Native release

`build/build-cpp.ps1` compiles with MSVC `/MT`, treats warnings as errors, and
uses `/NODEFAULTLIB:libucrt.lib ucrt.lib` for the inbox Universal CRT.
The linker applies `/LTCG`, dead-code removal, and identical COMDAT folding.
Flat renderer caches and a flat child environment keep lookup code small.
The embedded images use lossless PNG compression. Launcher and tray icon frames
use 32-bit RGBA PNGs.
The build reports the final size of the compact native executable. It uses standard
Windows PE sections and imports only inbox DLLs.

The build runs `QuotaGadgetTests.exe` for unit tests. In `tests/`, `Tests.cpp`
registers the test groups, `CoreTests.cpp` covers data and persistence contracts,
and `OverlayTests.cpp` covers tooltips, hover feedback, and tray summaries.
With `-RenderPreviews`, the test executable also renders 22 PNGs. These cover the
widget, Settings, menus, reset confirmations, and tooltips in both themes,
plus the opacity showcase and tray icon sheet. `tests/PreviewScenes.h` supplies sample accounts and stress scenes to both renderers. The AppKit tests and Retina preview renderer live in `tests/mac/` and link only into the macOS test executable. Passing `-OutDir` to the Windows build also isolates intermediate objects and the test executable under that output directory.
