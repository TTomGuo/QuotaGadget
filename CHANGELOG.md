# Changelog

All notable changes to QuotaGadget are documented here.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Fixed

- Sync failures now distinguish sign-in, connectivity, timeout, rate limit, service and local data problems. Failed Codex and Antigravity CLI fallbacks preserve specific request errors. A missing, stalled or malformed CLI reply gets its own explanation.
- First-sync failures keep available account labels, including email aliases with `=` or `+`. The cache and display filter embedded credential markers. Short banners show complete accounts, a count of remaining failures and the retry hint.
- Increased contrast for toolbar icons, stale warnings and pressed remove and Quit controls. At 100% scaling the account grips, opacity knob, nested Claude icon, loading ellipsis, reset badge and confirmation checkmark are easier to see.
- Windows and macOS now use the same Claude and Antigravity tints on the status strip and highlighted account rows.

### Added

- Normal and the docked flyout show the reason beside each failed account and keep cached readings visible. Click the sync label for last-success times and retry guidance, or click an affected Compact account for its details. The tray summary prioritizes failed accounts.
- The sync label has a pointing hand and a hover hint. Failed and stale labels highlight on hover or focus. On macOS, Tab and Shift+Tab now move between header controls and Return or Space activates one.
- Windows builds check rendered controls at 96 and 192 DPI across app and desktop palettes, verify each expected quota value in its own row and compare layered and DirectComposition frames with offscreen rendering. The optional private-desktop test also checks Settings at 96 DPI and verifies drag movement and clamping over another window.

## [1.6.0] - 2026-12-17

### Added

- Codex now shows the nearest saved-reset expiry in the card, Quick Menu and confirmation. The card and menu switch to a bold amber countdown inside the last 24 hours.
- Windows users can focus and activate controls, reorder accounts and adjust opacity with the keyboard.
- Settings keeps a stack of removals for Undo. The row grip isolates drag gestures from account controls.
- Native tests now exercise malformed provider data, failed saves, reset expiry and menu layout with repeatable inputs.
- Both builds check source hygiene alongside layer boundaries. The architecture and UI references describe the native hosts, data contracts, layout metrics and contrast measurements.

### Changed

- Normal and the docked flyout use a fixed header and hairline-separated accounts. Settings collapses its feedback area when idle.
- Strips fit each displayed percentage and show the most restrictive window. Antigravity keeps Gemini on the star and flags low Claude quota with a separate dot.
- Centralized color tokens, layout metrics and text measurement. Applied a common C++ and Objective-C++ format to source and tests.
- Replaced the README gallery with 192-DPI Light and Dark renders of the current build.

### Removed

- Account hover cards on both platforms and custom Windows hover popups. Click the sync label for details.

### Fixed

- Expired cached timestamps reduce the visible reset count. Exhausted counts hide the reset controls. The menu bounds long columns and uses UTC when a local expiry date cannot be formatted.
- The Claude warning now follows the rounded percentage, including exactly 20%. Mixed quota windows retain the correct period labels.
- Windows keeps the docked flyout active until a strip click completes. macOS preserves status feedback through layout updates.
- Refresh failures appear immediately. Light strip text remains legible on hover and in the low-opacity test scenes.

## [1.5.1] - 2026-12-10

### Added

- Opt-in synthetic Windows benchmarks for layout and painting.

### Changed

- Shared graphics resources, skipped unchanged native frames and bounded the Windows Direct2D shape cache at 256 paths.
- Consolidated native action transitions, taskbar presentation and quota decoding.

## [1.5.0] - 2026-12-09

### Added

- Anchored quota flyouts on the Windows taskbar and macOS menu bar.
- A single control for cycling display modes and account hover cards based on the Normal view.

### Fixed

- Corrected flyout positioning and input handling, including parked macOS status items. Centered hover cards on the selected account.

## [1.4.0] - 2026-12-09

### Added

- A Windows taskbar strip with horizontal dragging, a transparent idle state and a floating fallback for unsuitable trays.
- A separate radial gauge for the Antigravity Claude pool in Normal.

### Changed

- Moved the low-Claude warning to the top-right of the Antigravity ring.

### Fixed

- Stopped hidden taskbar work and recovered from clipped or unpaintable trays.

## [1.3.9] - 2026-12-07

### Added

- Account removal became reversible. Quota views called out the most restrictive window.

### Changed

- Refined Claude sub-row spacing and the contrast of muted Light controls.

## [1.3.8] - 2026-12-07

### Added

- Inline Refresh on the Compact strip.

## [1.3.7] - 2026-12-07

### Fixed

- Kept saved-reset feedback visible when a competing refresh finished first.

## [1.3.6] - 2026-12-07

### Added

- Build checks for layer dependencies, virtual declarations, Windows inbox imports and macOS object-name collisions.

### Changed

- Put Always on top and Launch at login on one Settings row. Grouped update controls in the footer and standardized the login label across platforms.

## [1.3.5] - 2026-12-07

### Changed

- Shared native popup dispatch, CLI lookup and RPC framing. Moved the macOS test and preview harnesses under `tests/mac/`.

### Fixed

- Restored Windows topmost placement after shell and display changes without taking focus. Recovered the macOS card after wake or screen changes.

## [1.3.4] - 2026-12-07

### Added

- First tag in this repository. The Windows x64 widget and Universal macOS app already supported Codex, Claude and Antigravity, with Normal and Compact views and SHA-256-verified updates.

[Unreleased]: https://github.com/TTomGuo/QuotaGadget/compare/v1.6.0...HEAD
[1.6.0]: https://github.com/TTomGuo/QuotaGadget/compare/v1.5.1...v1.6.0
[1.5.1]: https://github.com/TTomGuo/QuotaGadget/compare/v1.5.0...v1.5.1
[1.5.0]: https://github.com/TTomGuo/QuotaGadget/compare/v1.4.0...v1.5.0
[1.4.0]: https://github.com/TTomGuo/QuotaGadget/compare/v1.3.9...v1.4.0
[1.3.9]: https://github.com/TTomGuo/QuotaGadget/compare/v1.3.8...v1.3.9
[1.3.8]: https://github.com/TTomGuo/QuotaGadget/compare/v1.3.7...v1.3.8
[1.3.7]: https://github.com/TTomGuo/QuotaGadget/compare/v1.3.6...v1.3.7
[1.3.6]: https://github.com/TTomGuo/QuotaGadget/compare/v1.3.5...v1.3.6
[1.3.5]: https://github.com/TTomGuo/QuotaGadget/compare/v1.3.4...v1.3.5
[1.3.4]: https://github.com/TTomGuo/QuotaGadget/releases/tag/v1.3.4
