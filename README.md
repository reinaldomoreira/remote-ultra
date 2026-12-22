# remote-ultra

Working name. Free, open-source remote desktop for games and work, built on forks of
[Sunshine](https://github.com/SunshineStream/Sunshine) (`sunshine/`, the host) and
[Moonlight](https://github.com/moonlight-stream/moonlight-qt) (`moonlight-qt/`, the client).

## First use

The installers are not signed yet, so the system warns about them. Download them only from this repository's
[releases](https://github.com/reinaldomoreira/remote-ultra/releases) and never turn the protection off for the whole system.
They replace an installed stock Sunshine or Moonlight.

1. **Install** Sunshine on the computer you want to control (the host) and Moonlight on the one you will use (the client).
2. **Allow the warning**, for these files only:
   - Windows: *More info*, then *Run anyway*.
   - macOS: open the app once, then *System Settings > Privacy & Security > Open Anyway*.
3. **macOS host only:** allow Sunshine under *Screen Recording* and *Accessibility* in *Privacy & Security*, then restart it.
   macOS may ask again after each update.
4. **Pair:** in Moonlight, select the host; it shows a 4-digit PIN. On the host, click the pairing notification, or choose
   *Pair a Device* in Sunshine's tray menu, and enter the PIN in the dialog. A host without a tray uses the web page
   `https://localhost:47990/pin` instead.

## Installers

Every pull request that touches a fork builds its installers, kept for 7 days as `installer-*` artifacts of its `CI` run:
`.msi` and `.exe` for Windows, `.dmg` for macOS, `.deb` (host, Ubuntu 24.04) and `.AppImage` (client) for Linux.
Releases will come from the same builds.

## More

Using it away from home: [docs/remote-access.md](docs/remote-access.md).
What comes next: [ROADMAP.md](ROADMAP.md). How to work in this repository: [AGENTS.md](AGENTS.md). License: GPL-3.0, as both upstreams.
