# QuotaGadget UI design

Read each card from its account name to the remaining percentages and reset times.
A strip keeps the limiting percentage and provider mark in the same account order. Open Normal or the docked flyout for the full reading.
See the [Light and Dark renders](README.md), [native host contracts](ARCHITECTURE.md) and [sample accounts](tests/PreviewScenes.h).

## Coordinate and measurement conventions

- All dimensions below are DIPs on Windows and logical points on macOS unless marked otherwise. Coordinates start at the top left. A rectangle is `x, y, width, height` and excludes its right and bottom edges.
- The [display list](src/ui/Layout.h) stores paint order. Hit testing walks regions backward, so a grip or remove button wins over its enclosing account row. Viewport clipping applies equally to drawing and input.
- Windows converts to pixels with `dpi / 96`. At 192 DPI a 204-DIP card spans 408 physical pixels. Round window placement to the nearest pixel, allocate measured widths and popup extents outward, and retain fractional coordinates during hit testing.
- A `Mark::Hairline` reserves a 1-DIP band but paints exactly one device pixel at the nearest device y. A menu separator snaps down to the preceding pixel. The Settings rules and strip divider are 1-DIP boxes.
- The reference scene uses three accounts, two saved Codex resets and a nested Claude pool. Measurements below describe this fixture where labels or account counts affect size. Native fonts and available screen space can change the result.

## Color and contrast

[Layout.h](src/ui/Layout.h) defines `Ink`, named `colors` overrides and pointer alphas. [Layout.cpp](src/ui/Layout.cpp) maps inks to swatches and interpolates the quota ramp.
Values are sRGB. Each color shows `#rrggbb` followed by straight alpha. A packed RGB override replaces the swatch. Item opacity then multiplies alpha. An arc override colors its inactive track.

### Theme selection

Use the host palette for transparent system surfaces. The Windows taskbar strip and notification icon follow `SystemUsesLightTheme`. The macOS menu bar bitmap follows the status button’s effective appearance.

Normal, Compact, the docked flyout, Settings, Quick Menu, reset confirmation and status banner share the app palette. **System** uses `AppsUseLightTheme` on Windows and the application’s effective appearance on macOS. **Light** and **Dark** override that choice. Docking preserves the chosen app palette. A theme change refreshes open menus and banners in place.

### Measurement reference

Ratios use the WCAG relative-luminance calculation. Sample flat glass at physical pixel `(6, 30)` of the Windows 192-DPI renders.
Composite translucent ink channel by channel over the sampled background and round to the nearest 8-bit channel before computing luminance.
For a normalized channel `s` use `s / 12.92` through `0.04045` and `((s + 0.055) / 1.055)^2.4` above it.
Then `L = 0.2126 R + 0.7152 G + 0.0722 B` in linear light and `contrast = (Lmax + 0.05) / (Lmin + 0.05)`.
Ratios are rounded to two decimals and listed **Light / Dark**, each relative to 1.

| Sample | Light | Dark |
| --- | --- | --- |
| Normal, flyout and Compact | `#f9fafe` | `#16191f` |
| Settings | `#f9fafe` | `#171920` |
| Quick Menu | `#fafcfe` | `#181a21` |
| Taskbar at rest | `#eef2f8` | `#1c1f27` |
| Taskbar on hover | `#f4f6fb` | `#1b1e26` |

The tables use **Normal glass before control tint** unless another background is named. The small-text target is **4.5:1** on the tested surfaces.
The [native contrast tests](tests/RadialLayoutTests.cpp) exercise flat ink samples to avoid glyph antialiasing, including toggles over black and white desktops.
A user-selected transparent background can expose arbitrary wallpaper. A reference ratio cannot guarantee contrast over every backdrop. Decorative strokes and fills have separate roles.

The following Windows minima use **direct rendering** onto `#eef2f8` and `#1c1f27` with default glass. Each column names the **app palette over the desktop**. Quota rows cover all 101 whole percentages. The remaining rows cover the labels displayed by those controls, including pressed Retry, selected reset actions and banner details. Rendering first to premultiplied BGRA and then compositing can change rounding. The Dark reset actions over Light reached 4.55:1 in that path.

| Text | Light over Light | Light over Dark | Dark over Light | Dark over Dark |
| --- | ---: | ---: | ---: | ---: |
| Normal, flyout and idle Compact quota | 5.90 | 4.70 | 5.53 | 7.60 |
| Hovered Compact quota | 5.76 | 4.57 | 4.91 | 6.88 |
| Settings | 5.39 | 4.76 | 4.62 | 6.52 |
| Quick Menu and confirmation | 5.30 | 5.03 | 4.62 | 5.15 |
| Status banner | 6.32 | 5.63 | 5.93 | 7.73 |

Taskbar quota text follows the bar in every app mode. Minimum Light / Dark ratios are **5.48 / 7.12** at rest, **5.70 / 7.20** with controls and **5.07 / 5.71** over the hovered slot.

The [Windows pixel matrix](tests/PixelLegibilityTests.cpp) measures all seven surfaces at 96 and 192 DPI over both host colors. It also samples Normal and Settings at 120 and 144 DPI. Before layout, each account's fixture determines the expected quota values, period labels and reset timers. Each value must occupy its own account, pool and column. The strip and Compact show the limiting primary percentage.

To find ink the test redraws each surface with the foreground removed, retaining the focus ring, control fill, clips and borders. For overlapping glyphs it removes only the glyph under test. It compares corresponding pixels inside each item's bounds.

Every label or glyph must contribute at least eight pixels with contrast ≥ 1.25:1. An enabled one must also have at least four core pixels at ≥ 4.5:1. This accommodates antialiased edges. Erasing or fading the focused Refresh glyph or Quit label must fail. Disabled captions use their enabled peer's wording for a separate comparison. At least 24 caption pixels must differ by 72 or more summed RGB levels, even without a wording change.

| Lowest contrast among the four strongest pixels per enabled item | Light over Light | Light over Dark | Dark over Light | Dark over Dark |
| --- | ---: | ---: | ---: | ---: |
| All seven surfaces at 96 DPI | 4.630 | 4.575 | 4.544 | 5.129 |
| All seven surfaces at 192 DPI | 4.901 | 4.575 | 4.549 | 5.136 |
| Sync warnings and account failure captions at 96 and 192 DPI | 6.316 | 5.106 | 4.779 | 6.714 |

The sync check covers resting, hovered, pressed and focused warnings, both cached and empty accounts, a two-line explanation below nested Claude and synthetic copy long enough to force an ellipsis.

### Base palette

| `Ink` | Light · alpha | Dark · alpha | Ratio | Use |
| --- | --- | --- | --- | --- |
| `Glass` | `#fafbfe` 0.88 | `#16181e` 0.86 | — | Card, Settings and status surface. Gadget opacity can replace the default alpha. |
| `MenuGlass` | `#fbfcfe` 0.97 | `#181a20` 0.96 | — | Windows Quick Menu and confirmation. AppKit supplies native menu material. |
| `Primary` | `#14171f` 1.00 | `#f3f5f8` 1.00 | 17.18 / 16.12 | Names, headings, active text, Codex mask and control glyphs. |
| `Secondary` | `#0f172a` 0.70 | `#ffffff` 0.74 | 6.51 / 9.98 | Control glyphs, grips and scroll thumb. Keep small labels on SecondaryText. |
| `SecondaryText` | `#0f172a` 0.69 | `#ffffff` 0.64 | 6.30 / 7.75 | Email, time, period, detail, help and off-state labels. |
| `Track` | `#0f172a` 0.10 | `#03060b` 0.36 | — | Theme well, inactive preference fills and incomplete slider track. |
| `Divider` | `#0f172a` 0.07 | `#ffffff` 0.07 | — | Account hairlines, menu separators, Settings rules and strip divider. |
| `Elevated` | `#ffffff` 0.92 | `#ffffff` 0.15 | — | Raised row, selected segment and Dark hover or selection fill. |
| `Accent` | `#003cff` 1.00 | `#38bdf8` 1.00 | 6.51 / 8.22 | Focus outline, slider, reset spinner and active tint. Dark badge and menu emphasis. |
| `Tonal` | `#0f172a` 0.06 | `#ffffff` 0.08 | — | Account and preference fills, strip highlights and Light menu selection. |
| `White` | `#ffffff` 1.00 | `#ffffff` 1.00 | — | Light badge text and slider core. |
| `DarkTaskbar` | `#1c1f27` 1.00 | `#1c1f27` 1.00 | — | Dark taskbar reference and warning-dot halo. |
| `LightTaskbar` | `#eef2f8` 1.00 | `#eef2f8` 1.00 | — | Light taskbar reference and warning-dot halo. |
| `DarkInk` | `#14171f` 1.00 | `#14171f` 1.00 | — | Dark-theme badge text on the bright Accent fill. |
| `LightInk` | `#f8fafc` 1.00 | `#f8fafc` 1.00 | — | Dark-theme slider thumb. |

### Named overrides

The following `colors::Pair` tokens are opaque. The sample ratios use the raw token before any Light adjustment.

| Token | Light | Dark | Ratio | Use |
| --- | --- | --- | --- | --- |
| `syncFailed` | `#c81e40` | `#f38ba8` | 5.42 / 7.60 | Failed sync and empty end of quota ramp. |
| `syncStale` | `#ad4c08` | `#fbbf24` | 5.28 / 10.54 | Stale sync, including the taskbar warning dot. |
| `syncFresh` | `#047857` | `#94e3ae` | 5.26 / 11.62 | Fresh status and full end of quota ramp. |
| `codexTier` | `#166534` | `#86efac` | 6.84 / 12.54 | Codex plan. |
| `claudeTier` | `#92400e` | `#fcd34d` | 6.80 / 12.21 | Claude plan. |
| `antigravityTier` | `#1d4ed8` | `#93c5fd` | 6.43 / 9.76 | Antigravity plan. |
| `resetWarning` | `#9e4908` | `#fbbf24` | 5.90 / 10.54 | Sub-day saved-reset expiry. |
| `menuDanger` | `#b91c1c` | `#fca5a5` | 6.20 / 9.27 | Destructive Quick Menu action. |
| `destructive` | `#881616` | `#ffc5c5` | 9.26 / 11.77 | Hot remove glyph or Quit text. |
| `toggleOn` | `#1a3789` | `#c7ecfe` | 10.32 / 14.13 | Checked preference and auto-update labels. |
| `updateWarning` | `#92400e` | `#fbbf24` | 6.80 / 10.54 | Retry or installer required. |
| `updateSuccess` | `#065f46` | `#6ee7b7` | 7.37 / 11.55 | Updated or up to date. |

| Special token | Color and alpha | Pairing |
| --- | --- | --- |
| `lightResetBadge` | `#2563eb` 1.00 | White text on Light blue gives 5.17:1. DarkInk on Dark Accent gives 8.36:1. |
| `lightMenuAccent` | `#1d4ed8` 1.00 | Use Reset and Confirm Reset on menu glass give 6.52 / 8.11 with Dark Accent as the counterpart. |
| `destructiveFill` | `#ef4444` | Remove and Quit tints, with state alpha below. |
| `updateWarningFill` | `#f59e0b` | Retry and installer fill. |
| `updateSuccessFill` | `#10b981` | Success fill. |
| `lightArcTrack` | `#0f172a` 0.12 | Light inactive sweep. |
| `darkArcTrack` | `#545463` 1.00 | Dark strip and menu bar inactive sweep. |
| `darkCardTrack` | `#2e3036` 1.00 | Dark full-card inactive sweep, including the nested ring. |
| `white`, `black` | `#ffffff`, `#000000` | Opaque endpoints before swatch or shadow alpha. |

On measured menu glass the danger label is 6.29 / 9.16 and the warning expiry is 5.99 / 10.41.
The amber `#9e4908` also reaches **4.53:1** on `#dcdddf`, the Light stress background used by the reset tests.
The header darkens the Light failed and stale tokens to `#af1b38` and `#984307`, giving 6.63:1 and 6.41:1 on Normal glass.
On the active pill, use `#9a1831` and `#853b07` in Light. In Dark, use `#ffc5c5` for failure and keep the amber stale token. Match the dot to the label.

[Direct2D](src/ui/Renderer.cpp) and [Core Graphics](src/mac/RendererMac.mm) use the Claude silhouette as a mask for `#893116` / `#ffc7a3` (8.01 / 11.69 on the Windows Normal reference glass). Both draw the Antigravity gradient and apply a 40% black / white tint through its alpha mask. The [native tests](tests/RadialLayoutTests.cpp) check these marks on the status strip and on raised Settings rows. The pixel minima above are Windows measurements.

At 2× scale the star needs at least two warm pixels on the left and two cool pixels on the right, each with at least 246/255 coverage and 4.5:1 contrast against its local background. A flat fill and a flat core with a colored fringe must both fail.

### Quota scale

Clamp the remaining fraction to [0, 1]. Interpolate **each sRGB byte** between adjacent stops and round with `std::lround`.
Dark text and arcs share a ramp. Light arcs have a brighter scale. The ratios are for text.

| Remaining | Light text | Dark text and arc | Light arc | Text ratio | Adjusted Light text | Adjusted ratio |
| --- | --- | --- | --- | --- | --- | --- |
| 0% | `#c81e40` | `#f38ba8` | `#dc264f` | 5.42 / 7.60 | `#af1b38` | 6.63 |
| 20% | `#bd3c18` | `#fab387` | `#ee6034` | 5.27 / 9.94 | `#a63515` | 6.41 |
| 42% | `#b45309` | `#f9e2af` | `#e7970a` | 4.81 / 13.85 | `#9e4908` | 5.90 |
| 68% | `#27753b` | `#aee4a2` | `#72ac41` | 5.45 / 12.09 | `#236734` | 6.58 |
| 100% | `#047857` | `#94e3ae` | `#059669` | 5.26 / 11.62 | `#04694d` | 6.43 |

`scaleRgbSevenEighths` computes `c - floor(c / 8)` per channel. Apply it to all Light quota percentages, including resting Compact at 88% opacity. The ink stays stable across hover and opacity changes.
Across all 101 whole percentages, the minimum text ratios on Normal glass are **4.81 / 7.60** before adjustment and **5.90** for adjusted Light.
The unfilled track and active arc use the unrounded fraction. A positive sweep occupies at least 0.5° and an empty one has no active stroke.

### Pointer states and materials

| Fill or effect | Idle | Hover | Pressed | Application |
| --- | --- | --- | --- | --- |
| `toggleTint` | 0.16 | 0.22 | 0.28 | Accent under checked pills. Subtract `lightToggleReduction` of 0.02 in Light. |
| `updateTint` | 0.14 | 0.20 | 0.24 | Warning or success fill after a manual check. |
| `themeTint` | 0 | 0.06 | 0.14 | Primary over a theme segment. |
| `removeTint` | 0 | 0.14 | 0.24 | Destructive fill over a remove target. |
| `quitTint` | 0 | 0.12 | 0.24 | Destructive fill under Quit. |
| `controlAlpha` | 1 | 1 | 0.65 | Multiply the current control fill when pressed. Disabled pills use `disabledAlpha` of 0.45. |

A pressed state takes precedence over hover. Stale and failed strip percentages use Primary at `dimmedQuotaAlpha` of 0.72 in both themes. The arc keeps its quota color.
Use Tonal for the active account pill. Floating Compact multiplies its alpha by 0.20 / 0.50 to keep the percentage legible over translucent glass. The Windows taskbar uses the full Tonal swatch.
The raised row occludes the text below it. Windows draws three black spreads (4, 2.5 and 1 DIP) offset down 2 with `windowsShadowAlpha` of 0.028 / 0.065. AppKit uses a 2-point offset, blur 4 and `macShadowAlpha` of 0.18 / 0.36.

- **Gadget glass.** The opacity slider covers 0–100%, default 88%. On Windows it replaces the glass alpha for both themes. The minimum hit-test alpha is `1/255`. Settings and status banners keep their palette defaults.
- **Windows taskbar.** Request zero glass at rest and `taskbarHoverAlpha` of 0.48 / 0.10 when controls appear. The renderer preserves the same one-step hit-test floor.
- **AppKit.** Up to 88%, scale the native material by `opacity / 88`. Above that point add a tint with alpha `(opacity - 88) / 12`. At zero preserve the hit-test layer. Settings keeps full material strength. The status-item image has no glass background.

## Type and numeric formatting

[DirectWrite](src/ui/Renderer.cpp) uses **Segoe UI Variable Text**, regular or semibold, with tabular figures. Monospaced fields prefer **Cascadia Mono**, then **Consolas**, then the UI face.
[Core Text](src/mac/RendererMac.mm) uses the AppKit system face (SF Pro on the target systems) with monospaced digits, or the system monospaced face when `Item::mono` is set. Keep native kerning.
Measure and draw with the same font, size and weight. Single-line overflow trims at the end with an ellipsis. Status banners and account failure captions can wrap.

| Surface | Sizes in logical units |
| --- | --- |
| Normal and flyout | Provider and percentage 11.5 semibold. Email and tier 9.5, tier semibold. Period and failure caption 10.5. Timer and sync 10. Reset count and expiry 9.5. Loading and missing pool text 11. |
| Strips and badge | Percentage 11 semibold. Loading ellipsis 12 semibold in Primary. Badge 9 on card and 8.5 in strips, both semibold. |
| Settings | Title 20 semibold. Account names 12 semibold. Preference labels and empty state 12. Controls, version, opacity and feedback 11. Installer-needed label 10. |
| Quick Menu | Label 13.5. Header 12, semibold only for the first title. Trailing detail 11. |
| Status banner | First line 12 semibold when followed by a newline. Other lines and single-line feedback 11.5. |

Use monospaced type for `5h` and `Wk`, quota percentages, reset timers, badge counts, separate expiry columns and the opacity value.
A nonstandard limiting period uses the regular UI face at 10.5 on its own line. Its monospaced percentage and timer go on the next line. The reset count in the card sub-row uses the regular UI face.
[formatCountdown](src/core/Types.cpp) returns an empty label for a nonpositive reset, `due` for elapsed time and `<1m` for a positive interval below a minute.
Truncate to whole minutes. Show `52m`, `4h08m` or `6d04h` with a two-digit trailing component once there is a larger unit.
Settings abbreviates an email to its local part unless another distinct address has the same case-insensitive prefix. Missing email falls back to the provider name.

## Geometry

### Normal and docked flyout

[GadgetLayout.cpp](src/ui/GadgetLayout.cpp) uses one continuous panel. Normal and the flyout share the same measurements. The center header button changes from Compact to Float.

The table uses Windows coordinates. On macOS the extra 8 pt leave more room for the account identity in Core Text. The header controls, identity right edge and timer move 8 pt to the right. The sync hit rectangle, saved reset row and failure caption gain 8 pt in width.

| Element | Geometry |
| --- | --- |
| Panel | Width **204 DIP** on Windows and **212 pt** on macOS, radius 14. The three-account scene is 311 high. With no accounts the panel is 71 high, including the 42-high prompt. |
| Header | Height 28, full-width hairline at y 28, content starts at y 29. Sync label starts at x 12, or x 22 after a 5-wide warning dot and gap 5. Its hit rectangle is `8, 4, 114, 20`. |
| Header controls | Refresh, Compact or Float, Settings at x 130, 152, 174 and y 4. Each is 20 × 20 with radius 5 and gap 2. The trailing 10-wide guard at button height absorbs near misses. |
| Account block | Top and bottom padding 9, name line 15, gap 6, primary metrics 32. Base height **71**. Full-width 1-DIP separator bands between blocks. The Detail region is inset 4 on all sides. |
| Identity | Left x 12, right edge 192. Round up the provider width, leave gap 4, then fit the email. A right-aligned plan reserves up to 72 plus another 4 gap. |
| Primary ring | x 12, diameter 32, stroke 3, centerline radius 14.5 and icon 14. Metrics begin 11 after the ring. |
| Metric rows | Two 16-high rows. Period x 55, width 18. Percentage x 74, width 34. Timer x 128, width 64. Align values and timers right. A single standard period is vertically centered. |
| Saved resets | Add **20** for gap 6 and row 14. Reset mark x 55, size 10. Count x 69 with 123 available. Reserve the measured expiry up to 65 at right plus gap 4. In the sample, count width 57 and expiry width 62. |
| Nested Claude | Add **47** for gap 7, inset hairline 1, gap 7 and a 32-high metric block. Center a 22 ring on the primary axis at x 17 with stroke 2.4 and icon 9. |
| Sync failure | Use SecondaryText at x 55, width 137. A 5-wide rose dot at x 47 aligns to the first line. With no reading, use the existing 32-high body. With a cached reading, leave all metrics in place and add a 4-unit gap and a 16- or 32-high caption after the last row. |

The reference height is `29 + (71 + 20) + 1 + 71 + 1 + (71 + 47) = 311`.
A docked card follows the resting strip or menu bar button with a 6-unit gap. Windows tries below, then above, and clamps to the work area. AppKit centers below the button when the button has a valid on-screen frame.

### Compact, Windows taskbar and macOS menu bar

The percentage field includes the percent sign. Each Compact or taskbar slot adds 4 on each side, a 20 ring and a gap of 4.

| Reading | Windows field | macOS Core Text field | Windows Compact or taskbar slot | macOS Compact slot |
| --- | --- | --- | --- | --- |
| One digit or missing data | 14 DIP | 14 pt | 46 DIP | 46 pt |
| Two digits | 20 DIP | 21 pt | 52 DIP | 53 pt |
| 100% | 27 DIP | 28 pt | 59 DIP | 60 pt |

The sample readings 66%, 38% and 74% occupy 156 DIP in Windows slots and 159 pt in macOS Compact slots.

| Surface | Formula and sample | Details |
| --- | --- | --- |
| Compact | `2 + slots + 52` → **210 × 30 DIP** on Windows and **213 × 30 pt** on macOS | Radius 15. Start the first ring at x 6 and y 5. Refresh and dock controls remain visible. |
| Taskbar at rest | `slots + 2` → **158 × 30** | First ring x 4. Reserve room for expansion when choosing visible slots and clamping placement. |
| Taskbar on hover or keyboard focus | `slots + 52` → **208 × 30** | Positions of the three accounts stay fixed. Show Refresh and Float. An active slot has a 2-DIP vertical inset, height 26 and radius 12. |
| Menu Bar | `6 + Σ(16 + 4 + value width + 8) - 8 + 6` → **151 × 22 pt** | Ring y 3, diameter 16, stroke 2, icon 8. No per-row controls or reset badge. With no rows the host selects a template gauge. |
| Failure or stale dot | Add 6 when controls are absent → **164 × 30 DIP** on the taskbar or **157 × 22 pt** in the menu bar | Diameter 5 with a 1-DIP halo. With controls visible, draw it at Refresh x + 13 and y 4. Otherwise begin 3 before the old right edge, vertically centered. |

- For one two-digit reading, the macOS status-item image is 53 pt wide without the status dot and 59 pt wide with it.
- Compact and taskbar rings have stroke 2.2 and icon 10. A visible reset badge lifts the Compact or taskbar icon by 1. The nested Claude dot occupies the top-right of the Gemini ring, independent of the strip status dot.
- The 52-wide control area has a 2-DIP inset, a 1 × 14 divider at y 8, a 5-DIP gap, two 18 × 18 buttons at y 6 with gap 2, then 6 trailing. The empty account viewport is 78 wide.
- The Compact and taskbar viewport snaps to account boundaries. A 52-DIP wheel step is independent of the current slot width. The layout uses slot midpoints, keeps the focused slot in view and paints only complete slots after the first visible one.
- Windows allows a 4-DIP margin at each end of the taskbar. Drag changes the saved horizontal offset and preserves vertical centering. The child and floating fallback share the same screen position after coordinate conversion.

### Settings

[SettingsLayout.cpp](src/ui/SettingsLayout.cpp) uses width **286**, radius 16 and side padding 14.
Let `P` be the preferences block's top. With three accounts and no feedback, `P = 199`.

| Element | Geometry |
| --- | --- |
| Header | Back `14, 10, 28, 28`, hover radius 9. Title `46, 10, 180, 28`. Clip starts at y 44. First account y 50. |
| Accounts | Width 258, height 34, radius 8, pitch 38. No trailing 4 gap after the last row. Empty label `16, 50, 250, 22`. |
| Row contents | Grip x 20, 16 × 22, six dots of radius 1.25, hit x 18, 21 × 28. Provider icon x 43, 16 × 16. Name x 67, width 169. Remove x 240, 28 × 26. Center vertically. |
| Add controls | Gap 6 below accounts. Three 82 × 27 pills at x 14, 102, 190. Another 6 gap follows. Disable existing Claude and Antigravity accounts and all additions during sign-in. |
| Feedback | Insert only for sign-in, pending Undo or nonempty status. Width 258, height 28, radius 8, gap 6 after. Message x 22 with width 242 or 184 beside Undo. Sign-in label x 44, width 162. Action x 210, 58 × 24. |
| Preferences | `14, P, 258, 108`, radius 10. Rules at x 26, width 234 and y `P + 34` and `P + 68`. |
| Theme | Track at `101, P + 4, 166, 26`, radius 8. Three 54 × 22 segments at x 103, 157, 211, radius 6. System follows the OS app appearance. |
| Opacity | Track x 101, center y `P + 51`, 126 × 4. Knob radius 7, increasing to 8 when hot or pressed. Light adds a 1.5-DIP border. Hit x 94, width 140, height 34. Value x 230, width 37. |
| Preferences toggles | x 22 and 147 at y `P + 75`. Both 117 × 26, radius 8. |
| Footer | y `P + 120`, height 24. Version x 14, width 36. Auto-update x 52, width 94. Check x 150, width 84. Quit x 236, width 36. Bottom padding 14. |

Natural height is `P + 158`. The sample measures **286 × 357** at rest and **286 × 391** with feedback.
Both long cards and Settings use `min(content height, max(94, view.maxHeight))`. The viewport ends 4 above the bottom. The scroll thumb is 3 wide, inset 2 from the right, with 4 track insets and minimum height 12.

### Quick Menu, confirmation and status banner

[Layout.cpp](src/ui/Layout.cpp) measures columns using native type metrics. Widths below are constraints unless identified as sample measurements.

| Element | Geometry and behavior |
| --- | --- |
| Quick Menu | Width 148–440, padding 5, radius 11. Action row height 28. Header height 21. Selection inset 5 with radius 7. Separator band 9, line at offset 4, left and right insets 13. |
| Columns | Glyph x 12, width 12. Label x 30, right inset 14. Header x 13, right inset 13 without detail. Trailing detail aligns right with a 14 gap. |
| Codex sample | **207 × 224**. Seven action rows, two separators and 10 total vertical padding. Use Reset (2) starts at x 30 with width 78. The expiry starts at x 122 with width 71. |
| Confirmation | Two headers, one separator and two actions give height **117**. Sample width 204. The Confirm Reset checkmark uses a 1.75-DIP stroke. Rebuild in place when Use Reset is selected. |
| Status | Radius 9. Horizontal inset 10, vertical padding 6. Width `min(host limit, 320, max(44, ceil(widest line) + 22))`. Each unwrapped line is 18 high. A two-line, unwrapped banner is 48 high. |
| Placement | Windows keeps a 6-DIP menu gap from the pointer or strip. Tray menus prefer above. AppKit anchors at the event or status button and keeps a 6-point gap around Compact. Status uses 8 from the owner, preferring a side for a card and below for a strip. Clamp to the work area. |

For a regular menu row at the **440-DIP cap**, the text columns share `440 - 30 - 14 - 14 = 382`.
Round the measured label and detail widths up. Reserve at least 1 for each. The detail can use at most `382 - min(label, 191)`.
The label then takes the smaller of its measured width and the space left. Two long strings get 191 each. A short expiry keeps its full width and gives the label the remainder.
A wrapped status line uses `max(18, ceil(measured height) + 2)`. An empty line separates failed accounts by 6. Keep each failed account together, including the reason and last-success line. If the work area is too short, reserve space for **+N more failed** and **Select Refresh to retry**. Count every omitted account, including any displaced by the footer. Other messages stop at the last complete line.

## Quota and feedback semantics

### Reading a ring

1. Compute remaining percentage points as `clamp(100 - usedPercent, 0, 100)`. Nonfinite usage yields zero. `limiting` chooses the **lowest unrounded** remaining value in the eligible pool. In a 5h/weekly pair this is `min(5h, Wk)`. A tie favors 5h, then preserves provider order.
2. Start the ring at −90° and sweep clockwise through the unrounded fraction of 360°. Round the printed number with `std::lround`. The text color follows the whole number.
3. Recognize `5h` and weekly suffixes `Week`, `Weekly`, `Wk` and `7d`. A limiting nonstandard period uses its name above the value and timer. The legacy Claude/GPT alias maps to Claude.
4. For Antigravity, `PoolLimits` always reserves the star for **Gemini**. Compute Claude independently and draw its nested row if available. With Claude alone, show **Gemini unavailable** on the card and **!** without a Gemini arc on the strip. A completely unobserved strip account uses **…**.
5. Show the upper-right Claude dot only when its limiting `remainingPercent` is **≤ 20** after rounding. At 20.4% it appears. At 20.5% it disappears. The dot never changes the Gemini value.

### Saved resets

- Only Codex with a positive reported count can produce `ActiveSavedResets`. Ignore nonpositive expiry timestamps. Subtract one for every positive timestamp `<= now`, even if dates arrive out of order. When the count reaches zero, discard the entire result, including any earlier candidate date. This is a read-time projection of cached data.
- An unknown clock (`View::now == 0`) preserves positive dates and disables countdown mode. A positive count with no known expiry keeps the badge and count without an expiry label.
- Take the earliest surviving date. With **at least 24 hours** remaining, show the local abbreviated month and day, such as `exp. Mar 25`. Protect `localtime_s` and `localtime_r` from nonpositive inputs and check conversion success. If local conversion or formatting fails, use `exp. MM-DD` in UTC when representable. Otherwise omit the suffix.
- For `0 < expiry - now < 86400` with a known clock, show a semibold amber countdown beside the count and in the menu detail column. The confirmation repeats the expiry in its summary line.
- The card badge is 13 high, width 13 or 18, with a right overhang of 1 and a bottom overhang of 2. Compact and taskbar badges are 9 high, width 9 or 12, with 2.5 right and 2 bottom overhang. All use a 1-DIP halo. Show `9+` above nine while retaining the full count in text. Suppress a strip badge if its halo would cross the horizontal viewport.
- Right-click a qualifying Codex detail to see **Use Reset (n)**. While busy the label reads **Refreshing…**. Missing or failed quota yields **Unavailable**. A successful sample needs at least one rounded percentage below 100, otherwise the label reads **At 100%**. Disabled entries retain their count. A tray or menu bar menu has no selected account.
- Recheck account, email, live account ID and eligibility for both menu stages. **Confirm Reset** is the spending action. The [provider boundary](ARCHITECTURE.md) prevents automatic retries after an uncertain result.

### Sync state

The header chooses the first applicable state in this order. A failed sync takes priority over stale data, then refreshing, loading, no accounts and finally the age of the oldest displayed sample.
A missing sample epoch is stale for a populated row. Age 900 seconds is fresh and 901 is stale. Failed refreshes can retain the last reading with a separate error.

- Show the provider's local explanation in each affected Normal or flyout account. Use two lines when the text needs them and the measured height fits within 30. Longer copy uses native end trimming. Keep the full reason in the details.
- The sync label and its dot share a pointing hand and **Show sync details** hint. Hover or focus on **Sync failed** or **Stale** uses the header buttons' fill, 5-unit radius and pressed alpha. A healthy header keeps its original appearance.
- Click the label for details. A failure banner lists only affected accounts, each with provider, available email, reason and last successful local time or **No successful sync yet**. Include the available account label even when the first sync fails. Show **Select Refresh to retry** once at the end. A stale banner keeps the last-success times and retry hint.
- Click a failed or stale Compact account for its details. Open the docked flyout to read the captions. The tray lists failed accounts first and puts each reason ahead of its cached values. Keep complete tokens within 127 Windows UTF-16 units or the Mac host's 1,024-wide-character budget.

## Interaction and accessibility

Pair color with text, a mark or an explicit action. The focus ring marks the keyboard target on both platforms.

| Context | Windows | macOS |
| --- | --- | --- |
| Hover | Highlight the target or reveal taskbar controls. Only the sync label uses a delayed hint. The tray keeps its shell summary. | AppKit supplies the sync hint, other control hints and the status-item summary. Hover alone never opens a status banner. |
| Floating Normal or Compact | Drag background (`Action::Surface`) or an account (`Action::Detail`). Movement must exceed 4 DIPs on either axis. Double-click either within the Gadget to switch views. | Same gesture with a 4-point threshold. Measure movement in screen space. |
| Docked strip | The strip accepts the press without taking focus. Body slots and padding share one click target even when a refresh changes widths. Horizontal movement over 4 DIPs latches a drag. A click must end inside and within 4 horizontal DIPs of the press, even without a move event. Refresh and Float remain distinct. | Click the menu bar item to toggle. AppKit owns status-item placement. |
| Flyout | Close with a second strip click, Esc, an outside press or confirmed external deactivation after activation. A delayed foreground handoff keeps the card open. Drag out to float at the drop point, or choose Float to return to the previous position. | Same docking choices. Outside-click dismissal waits through sign-in and active pointer tracking. |
| Quick Menu | Right-click the widget, strip or notification icon. Choose on matching left release. Leaving a pressed entry cancels its press. Escape, outside clicks, lost capture or deactivation close the menu. A standalone menu also listens for outside presses while foreground is pending. | Right-click or Control-click the card or status item. Release on the pressed entry to select it. Outside monitors and deactivation close the menu. |
| Focus | Tab or Shift+Tab steps through targets. Arrow keys move focus. Home and End select the first or last stop. Skip disabled controls and drag grips. Bring clipped focus into view. | Tab or Shift+Tab cycles through the Normal or flyout header. The custom card and menu handle Escape. |
| Activation | Enter or Space activates a button. A taskbar detail toggles the flyout. A Normal or flyout detail opens its menu. A failed or stale Compact detail opens its sync banner. | Return or Space activates the focused header control. Click to select other controls. |
| Menu keys | Up and Down wrap through actions. Home and End jump to the endpoints. Skip headers and dividers. Enter or Space chooses. Esc closes. | Esc closes. |
| Reorder and remove | Drag a Settings grip. With a row or remove target focused, Alt+Up or Alt+Down moves the account and Delete removes it. Undo restores the last removal. | Drag a grip, click remove or use Undo. |
| Preferences | Left and Right cycle the focused theme. On the slider they change opacity by 5 points or 1 with Shift. Home and End select 0 and 100. | Click a segment or drag the slider. Both hosts preview before committing. |
| Escape | Clear focus and feedback, cancel capture, dismiss the flyout or return from Settings as applicable. | Cancel an active gesture first. Otherwise dismiss the flyout, return from Settings or hide the floating card. |
| Scroll | Wheel moves a vertical list by 36 DIPs per notch. Horizontal and vertical wheel input can scroll a strip. | Preserve precise deltas. Discrete vertical list steps are 12 points. Compact takes the larger axis magnitude. |

`Hit::sameTarget` compares action and index. Windows maps strip body hits to `ToggleFlyout` before comparing the press and release. Hover follows the individual slot under the pointer. The borrowed `tip` string never decides focus or click identity. A captured opacity drag stays pressed outside the slider.
The [focus ring](src/ui/Layout.cpp) uses Accent, stroke 1.75 and radius 6. A Detail target uses radius 10 with a further 1.5 inset. A menu uses its selection fill instead.
[ReorderState](src/ui/Reorder.h) raises the dragged row above its siblings. Crossing a neighbor's midpoint changes the target. Neighbors ease over 140 ms, the released row settles over 100 ms and displacements below 0.25 snap to rest. Cancel restores the prior order.

[AppModel::applyAction](src/ui/AppModel.cpp) clears the removal stack on Done or an accepted mode command, including Float. Dragging the docked card out calls `setDisplayStyle` directly and preserves Undo.

For native event routing see [Windows input](src/ui/GadgetWindow.cpp), [keyboard and drag handling](src/ui/GadgetPresentation.cpp), [Windows overlays](src/ui/Overlays.cpp), [AppKit views](src/mac/ViewsMac.mm) and [AppKit overlays](src/mac/OverlaysMac.mm).
