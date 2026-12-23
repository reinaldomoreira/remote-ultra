# remote-ultra

Working name. Free, open-source remote desktop for games and work, built on forks of
[Sunshine](https://github.com/SunshineStream/Sunshine) (`sunshine/`, the host) and
[Moonlight](https://github.com/moonlight-stream/moonlight-qt) (`moonlight-qt/`, the client).

## First use

The installers have no paid certificate, so the system warns about them. Download them only from this repository's
[releases](https://github.com/reinaldomoreira/remote-ultra/releases) and never turn the protection off for the whole system.
They replace an installed stock Sunshine or Moonlight.

1. **Install** Sunshine on the computer you want to control (the host) and Moonlight on the one you will use (the client).
2. **Allow the warning**, for these files only:
   - Windows: *More info*, then *Run anyway*.
   - macOS: drag the app to *Applications* and open it. macOS says it can't verify the app: choose *Done*, not *Move to Trash*.
     Then click *Open Anyway* at the bottom of *System Settings > Privacy & Security* and confirm with your password.
     It asks once per installed version.
3. **macOS host only:** allow Sunshine under *Screen Recording* and *Accessibility* in *Privacy & Security*, then restart it.
   macOS may ask again after each update.
4. **Pair:** in Moonlight, select the host; it shows a 4-digit PIN. On the host, click the pairing notification, or choose
   *Pair a Device* in Sunshine's tray menu, and enter the PIN in the dialog. A host without a tray uses the web page
   `https://localhost:47990/pin` instead.

## Several monitors

A host with two or more monitors shows each one as a tile next to its apps. A tile opens that monitor in its own window;
*Open All Monitors*, above the tiles or in a monitor's context menu, opens the rest. Each window remembers its place.

A monitor window never moves to another monitor: if its own is unplugged, the picture freezes until it returns. A Desktop
session showing that same monitor shares its capture, so it freezes too and can't switch monitors with
Ctrl+Alt+Shift+F1 to F12 until it reconnects without the window open.

During a stream, Ctrl+Alt+Shift+O opens a menu to switch monitor, change the quality or quit. Use the arrow keys, Enter and Esc.

On Linux without a desktop environment, only one monitor opens at a time, and the menu can't switch it or change the quality.

## Installers

Every pull request that touches a fork builds its installers, kept for 7 days as `installer-*` artifacts of its `CI` run:
`.msi` and `.exe` for Windows, `.dmg` for macOS, `.deb` (host, Ubuntu 24.04) and `.AppImage` (client) for Linux.
Releases will come from the same builds.

## More

Using it away from home: [docs/remote-access.md](docs/remote-access.md).
What comes next: [ROADMAP.md](ROADMAP.md). How to work in this repository: [AGENTS.md](AGENTS.md). License: GPL-3.0, as both upstreams.
