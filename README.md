# QuotaGadget

Persistent, draggable desktop widget for Windows and macOS that tracks live **Codex**, **Claude Code**, and **Antigravity** quotas.

<table>
  <tr>
    <td align="center" valign="middle">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/dark-radial-hover.png">
        <source media="(prefers-color-scheme: light)" srcset="docs/screenshots/light-radial-hover.png">
        <img alt="Normal mode with floating hover toolbar" src="docs/screenshots/dark-radial-hover.png" width="160">
      </picture>
      <br><sub><b>Normal</b></sub>
    </td>
    <td align="center" valign="middle">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/dark-tooltip-compact.png">
        <source media="(prefers-color-scheme: light)" srcset="docs/screenshots/light-tooltip-compact.png">
        <img alt="Compact ring with its account card open" src="docs/screenshots/dark-tooltip-compact.png" width="215">
      </picture>
      <br><sub><b>Compact</b></sub>
      <br><br>
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/dark-menu.png">
        <source media="(prefers-color-scheme: light)" srcset="docs/screenshots/light-menu.png">
        <img alt="Context menu" src="docs/screenshots/dark-menu.png" width="170">
      </picture>
      <br><sub><b>Quick Menu</b></sub>
    </td>
    <td align="center" valign="middle">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/dark-settings.png">
        <source media="(prefers-color-scheme: light)" srcset="docs/screenshots/light-settings.png">
        <img alt="Settings" src="docs/screenshots/dark-settings.png" width="220">
      </picture>
      <br><sub><b>Settings</b></sub>
    </td>
  </tr>
</table>

## Install

**Windows x64** — Run `QuotaGadget.exe` to install it to `%LOCALAPPDATA%\Programs\QuotaGadget\QuotaGadget.exe`. You can then delete the downloaded copy. You can also install with PowerShell.

```powershell
irm https://raw.githubusercontent.com/TTomGuo/QuotaGadget/main/install.ps1 | iex
```

**macOS 13+ Universal (Terminal):**

```sh
curl -fsSL https://raw.githubusercontent.com/TTomGuo/QuotaGadget/main/install.sh | sh
```

Automatic SHA-256-verified updates run every 12h and can be toggled in **Settings**.

Re-run either command anytime to upgrade in place (verified against `SHA256SUMS.txt`), or download [`QuotaGadget.exe`](https://github.com/TTomGuo/QuotaGadget/releases/latest/download/QuotaGadget.exe) and [`QuotaGadget.dmg`](https://github.com/TTomGuo/QuotaGadget/releases/latest/download/QuotaGadget.dmg) directly from [Releases](https://github.com/TTomGuo/QuotaGadget/releases/latest).

## Usage

QuotaGadget discovers local accounts on first launch. In **Settings**, you can add multiple Codex accounts and one local account each for Claude Desktop and Antigravity Desktop. Both desktop apps work without installing a CLI. Open Claude Desktop to refresh its local usage history, or open Antigravity Desktop to refresh its quota through its local service.

| Action | Windows | macOS |
| --- | --- | --- |
| **Show / Hide** | Click system tray icon | Click menu-bar gauge |
| **Cycle display modes** | Click **Compact** in the Normal hover toolbar, **Taskbar** on the Compact pill, then **Float** on the hovered strip or in the flyout toolbar to undock to Normal. | Use **Compact**, then **Menu Bar**, then **Float** in the flyout toolbar. |
| **Switch modes directly** | Double-click the floating card or pill body to switch between Normal and Compact, or choose a mode from the right-click menu. | Same gestures; Ctrl-click also opens the menu. |
| **Toggle the flyout** | Click the taskbar strip body to open or close the anchored card. Drag the strip horizontally to reposition it. | Click the menu bar item to open or close the card beneath it. |
| **Leave the flyout** | Click outside or press Esc to close. Drag the card to float where dropped, or choose **Float** in the toolbar or **Compact** in the right-click menu to return to its previous desktop position. | Same gestures and controls. |
| **Inspect an account** | Normal and the anchored flyout show the provider, tier badge, email, remaining quotas and reset countdowns directly. Hover a Compact or Taskbar ring to see the same account card. | Read the card in Normal or the menu-bar flyout, or hover a Compact ring. |
| **Quick menu** | Right-click widget or tray icon | Right-click or `Ctrl`-click menu-bar icon or card |
| **Move / Reorder** | Drag widget anywhere · Drag `⋮⋮` in **Settings** (`Esc` cancels) | Drag widget anywhere · Drag `⋮⋮` in **Settings** (`Esc` cancels) |
| **Keep above other windows** | Toggle **Always on top** in **Settings** | Toggle **Always on top** in **Settings** |

In Compact, Taskbar and Menu Bar modes, the Antigravity star shows the lowest remaining Gemini quota across its available windows. A dot on the ring warns when Antigravity’s Claude pool has 20% or less remaining. If only Claude has data, the star shows **!** without an arc and the card says **Gemini unavailable**.

Configuration, cached quotas, and isolated Codex profiles are stored locally in `%APPDATA%\QuotaGadget\` on Windows and `~/Library/Application Support/QuotaGadget/` on macOS. QuotaGadget reads Claude usage from disk without accessing Claude OAuth tokens or the macOS Keychain.

## Build from Source

**Windows** — Visual Studio x64 Native Tools (`MSVC` + Windows SDK):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build\build-cpp.ps1
```

Runs the native C++20 unit tests and builds `dist\QuotaGadget.exe`, a compact executable that uses only inbox Windows DLLs. The build treats warnings as errors (`/W4 /WX`) and reports the executable size. Optional flags include `-OutDir obj\stage` and `-RenderPreviews obj\previews`.

**macOS 13+** — Xcode Command Line Tools (`clang++` + macOS SDK):

```sh
bash build/build-mac.sh
```

Runs the native C++20 / Objective-C++ test suite (`-Wall -Wextra -Werror`), verifies both `arm64` and `x86_64` slices plus the ad-hoc signature, and packages `dist/QuotaGadget.app` and `dist/QuotaGadget.dmg`. Optional flag: `--render-previews obj/mac-previews`.

To preview synthetic rows offline without live network or CLI calls on either platform, pass `--isolated --config <path/to/accounts.json> --no-tray`.

## Architecture

`build/build-cpp.ps1` and `build/build-mac.sh` enforce the one-way dependency order (`src/core` ← `src/platform` ← `src/providers` ← `src/ui`, with leaf hosts `src/app` and `src/mac`) and forbid `virtual`; the Windows build also enforces inbox-only DLL imports.

---

Uses unofficial provider endpoints; product names and logos belong to their respective owners. [MIT License](LICENSE).
