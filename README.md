# QuotaGadget

Track **Codex**, **Claude** and **Antigravity** quotas on your desktop, Windows taskbar or Mac menu bar.

[Windows x64](https://github.com/TTomGuo/QuotaGadget/releases/latest/download/QuotaGadget.exe) · [macOS 13+ Universal](https://github.com/TTomGuo/QuotaGadget/releases/latest/download/QuotaGadget.dmg) · [Releases](https://github.com/TTomGuo/QuotaGadget/releases/latest)

<p align="center"><b>Normal · Quick Menu · Settings</b><br><sub>Compact · Taskbar at rest · Taskbar on hover</sub></p>

<p align="center">
  <img align="middle" src="docs/screenshots/light-normal.png" width="204" alt="Light Normal card with two saved Codex resets, next expiry Mar 25, Claude and both Antigravity pools"> &emsp;
  <img align="middle" src="docs/screenshots/light-menu.png" width="207" alt="Light Codex Quick Menu showing Use Reset (2) and exp. Mar 25"> &emsp;
  <img align="middle" src="docs/screenshots/light-settings.png" width="286" alt="Light Settings with account order, theme, 88% opacity, startup and update controls">
</p>
<p align="center">
  <img src="docs/screenshots/light-compact.png" width="210" alt="Light Compact strip with 66%, 38% and 74% remaining and a low Claude quota warning on the Gemini ring"> &emsp;
  <img src="docs/screenshots/light-taskbar-rest.png" width="158" alt="Light Windows taskbar strip at rest with three account rings"> &emsp;
  <img src="docs/screenshots/light-taskbar-hover.png" width="208" alt="Light Windows taskbar strip on hover with Refresh and Float controls">
</p>

<p align="center">
  <img align="middle" src="docs/screenshots/dark-normal.png" width="204" alt="Dark Normal card with two saved Codex resets, next expiry Mar 25, Claude and both Antigravity pools"> &emsp;
  <img align="middle" src="docs/screenshots/dark-menu.png" width="207" alt="Dark Codex Quick Menu showing Use Reset (2) and exp. Mar 25"> &emsp;
  <img align="middle" src="docs/screenshots/dark-settings.png" width="286" alt="Dark Settings with account order, theme, 88% opacity, startup and update controls">
</p>
<p align="center">
  <img src="docs/screenshots/dark-compact.png" width="210" alt="Dark Compact strip with 66%, 38% and 74% remaining and a low Claude quota warning on the Gemini ring"> &emsp;
  <img src="docs/screenshots/dark-taskbar-rest.png" width="158" alt="Dark Windows taskbar strip at rest with three account rings"> &emsp;
  <img src="docs/screenshots/dark-taskbar-hover.png" width="208" alt="Dark Windows taskbar strip on hover with Refresh and Float controls">
</p>

<details>
<summary>Docked flyout in Light and Dark</summary>
<p align="center">
  <img src="docs/screenshots/light-flyout.png" width="204" alt="Light docked flyout with the Float button and a Mar 25 Codex reset expiry"> &emsp;
  <img src="docs/screenshots/dark-flyout.png" width="204" alt="Dark docked flyout with the Float button and a Mar 25 Codex reset expiry">
</p>
</details>

<sub>Current Windows build at 192 DPI with sample accounts.</sub>

## Get started

Run `QuotaGadget.exe` on Windows or drag `QuotaGadget.app` to Applications on Mac. QuotaGadget discovers local accounts on first launch. Add more Codex accounts in **Settings**.

| To | Use |
| --- | --- |
| Move or switch views | Drag the floating body. Double-click it to switch between Normal and Compact. |
| Dock or float | Right-click the widget and choose **Taskbar** or **Menu Bar**. Click the strip to open the flyout. Click again, click outside or press `Esc` to close it. Choose **Float** to undock. |
| Move the Windows strip | Drag the strip left or right. A small slip between accounts or a quota update during a click still lets you open the flyout. |
| Choose a theme | In **Settings**, choose **System**, **Light** or **Dark** for cards, menus and status messages. **System** follows the OS app appearance. The Windows strip and tray icon match the taskbar. The Mac status item matches the menu bar. |
| Show or hide | Click the Windows tray icon or the Mac menu bar item. |
| Reorder accounts | Drag the grip in **Settings**. Press `Esc` to cancel. |
| Check a reading | Click the update time for sync details. Antigravity's star shows Gemini. A dot warns when its Claude pool reaches 20% remaining or less. |
| Use a saved reset | With the Codex CLI installed, right-click Codex and choose **Use Reset**, then confirm. The nearest expiry becomes a countdown under 24 hours. |
| Navigate on Windows | `Tab` / `Shift+Tab` move focus. `Enter` or `Space` activates a control. `Esc` dismisses a menu or flyout. |
| Open the menu on Mac | Right-click or `Control`-click the card or menu bar item. |

## Privacy and updates

Settings, cached quotas and extra Codex profiles stay on your computer. No telemetry. Codex and Antigravity use provider services or local tools. Claude usage comes from Desktop history on disk, without Claude OAuth or Keychain access. Windows imports only inbox DLLs. Auto-update checks GitHub every 12 hours and verifies each download's SHA-256 against `SHA256SUMS.txt`.

## Build and preview

Run from the repository root with Visual Studio x64 Native Tools or Xcode Command Line Tools. Both builds run tests and can render sample accounts offline.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build\build-cpp.ps1 -RenderPreviews obj\previews
```

```sh
bash build/build-mac.sh --render-previews obj/mac-previews
```

[Architecture and verification](ARCHITECTURE.md) · [UI design and controls](UI_DESIGN.md) · [Changelog](CHANGELOG.md) · [MIT license](LICENSE)

Unofficial integrations. Product names and logos belong to their owners.
