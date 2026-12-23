# remote-ultra

Working name. Free, open-source remote desktop for games and work, built on forks of
[Sunshine](https://github.com/SunshineStream/Sunshine) (`sunshine/`, the host),
[Moonlight](https://github.com/moonlight-stream/moonlight-qt) (`moonlight-qt/`, the client) and
[Moonlight for Android](https://github.com/moonlight-stream/moonlight-android) (`moonlight-android/`, in development).

## First use

There are no releases yet: use the [installers](#installers) of a `CI` run. They have no paid certificate, so the system
warns about them. Download them only from this repository and never turn the protection off for the whole system.
They replace an installed stock Sunshine or Moonlight, except on Windows, where the one installer for both
(*Remote Ultra*, a working name) installs next to them and [takes over their settings](#coming-from-sunshine-on-windows).

1. **Install** Sunshine on the computer you want to control (the host) and Moonlight, which then calls itself
   *Remote Ultra*, on the one you will use (the client). On Windows one *Remote Ultra* is both: tick *Let this computer be controlled too* on the host.
2. **Allow the warning**, for these files only:
   - Windows: *More info*, then *Run anyway*.
   - macOS: drag the app to *Applications* and open it. macOS says it can't verify the app: choose *Done*, not *Move to Trash*.
     Then click *Open Anyway* at the bottom of *System Settings > Privacy & Security* and confirm with your password.
     It asks once per installed version.
3. **macOS host only:** allow Sunshine under *Screen Recording* and *Accessibility* in *Privacy & Security*, then restart it.
   macOS may ask again after each update.
4. **Pair:** in the client, select the host; it shows a 4-digit PIN. On the host, click the pairing notification, or choose
   *Pair a Device* in Sunshine's tray menu, and enter the PIN in the dialog. A host without a tray uses the web page
   `https://localhost:47990/pin` instead.

## This computer

With our host installed on the same computer, *This computer* at the top of the client starts it and opens its settings page.
So far the button exists on Windows only.

## Several monitors

A host with two or more monitors shows each one as a tile next to its apps. A tile opens that monitor in its own window;
*Open All Monitors*, above the tiles or in a monitor's context menu, opens the rest. Each window remembers its place.

A monitor window never moves to another monitor: if its own is unplugged, the picture freezes until it returns. A Desktop
session showing that same monitor shares its capture: while the window is open, it can't switch monitors with
Ctrl+Alt+Shift+F1 to F12, and it freezes too if the monitor is unplugged. Once the window closes, it can switch again, and
it moves to another monitor if its own is gone. On a Windows host, if other windows already show every monitor that is
left, the Desktop session closes after 5 seconds and opens again by itself on one of them; other Moonlight clients show an error instead.

A *Virtual monitor* tile appears, whatever the number of monitors, on hosts that can create one: macOS, Linux with KDE
Plasma, and Windows with the driver the installer offers. Opening it adds a monitor to the host until the stream ends;
*Open All Monitors* leaves it out. While it exists, a host with a single monitor shows that one as a tile too.

During a stream, Ctrl+Alt+Shift+O opens a menu to switch monitor, change the quality or quit. Use the arrow keys, Enter and Esc.

On Linux without a desktop environment, only one monitor opens at a time, and the menu can't switch it or change the quality.

## Clipboard, keyboard and privacy

- **Clipboard:** text and images you copy on either side reach the other. On by default in the client's settings; up to 16 MB
  each, no files. A Linux host needs X11 or a Wayland session such as KDE Plasma or Sway, not GNOME ([limits](ROADMAP.md#phase-3-work-and-sharing)).
- **Keyboard:** the client can match the host's shortcuts between a Mac and a PC, and can type characters instead of key
  positions when the layouts differ. Both need a remote-ultra host, and Linux hosts always get key positions.
- **Privacy:** the host can turn its screens off while you are connected ([privacy_mode](sunshine/docs/configuration.md#privacy_mode))
  and lock itself afterwards ([lock_on_disconnect](sunshine/docs/configuration.md#lock_on_disconnect)). Leave privacy mode off
  on a Windows host: it can't do it yet and refuses every connection.

## Coming from Sunshine or Moonlight

On Windows our host, and everywhere our client, is called *Remote Ultra* (a working name) and has its own settings. Each
copies those of the stock program, or of an older build of ours, once, and never changes the original. Later changes in one don't reach the other.

### Coming from Moonlight

The first time our client starts, it copies the paired computers, this computer's key and the preferences of Moonlight.

- Both then share one key: a host sees them as the same device, and removing it there disconnects both.
- A portable copy only looks for Moonlight's settings in its own folder. Those of the Flatpak and Snap versions are not found.
- To copy again, close our client, delete its settings and start it: `HKEY_CURRENT_USER\Software\Remote Ultra` on Windows,
  `~/.config/Remote Ultra` on Linux; on macOS run `defaults delete "io.github.reinaldomoreira.remoteultra.Remote Ultra"`.

### Coming from Sunshine on Windows

The first installation copies the settings, apps and pairings of an installed Sunshine, so paired devices keep working.

Only one of the two can run. The installer turns Sunshine off when you choose to have the computer controlled; a silent
installation refuses to, without `REPLACE_STOCK=1`. To go back, open *Services*, stop *Remote Ultra Service*, set its startup
type to *Disabled*, set *Sunshine Service* to *Automatic* and start it. An update of ours keeps that choice.

While Sunshine's service runs, our host doesn't start and says so in its log, and in a window when opened by hand. Nothing
stops you from starting Sunshine while ours runs: connections then fail at random. After uninstalling ours, turn
*Sunshine Service* on again as above. Uninstalling an older build of ours takes the virtual display driver with it: run
`tools\remote_ultra_vdd.exe install` in our installation folder as administrator to get it back.

If the copy failed (the log in `C:\Windows\Logs\Sunshine\install` says so), for example because a file was in use: stop our service, delete `config` in our installation folder and run
`scripts\import-stock-config.ps1` there as administrator. The copy also refuses a Sunshine that ordinary Windows users can change,
for example in a folder directly under `D:\`; if you trust its settings, add `-Source <Sunshine's folder>`.
If the whole installation failed, delete `config` too before the next one, or the first copy stays.

## Installers

Every pull request that touches a fork builds its installers, kept for 7 days as `installer-*` artifacts of its `CI` run:
`.msi` and `.exe` for Windows, `.dmg` for macOS, `.deb` (host, Ubuntu 24.04) and `.AppImage` (client) for Linux.

A run that builds both also has `installer-windows`, one `.msi` (x64) with host and client. To add or remove the host later,
open *Apps*, *Remote Ultra*, *Modify*. Silent: `msiexec /i <file> /qn HOST=1`, or `ADDLOCAL=Host` instead of `HOST=1` if the same version is installed without it. An uninstall keeps your settings and pairings.

It also has `installer-linux`, one `.deb` for Ubuntu 24.04 with host and client. It adds one entry,
*Remote Ultra*, to the menu; its right-click menu starts the host. It replaces an installed Sunshine and keeps its
settings and paired devices. After an update, the host that is running stays the old one until you log in again.

`installer-android` holds a test build of the Android app, *Remote Ultra*. So far it does what stock Moonlight does and
installs beside it. Each run signs it with a new key: uninstall the previous one first, which also forgets its paired hosts.
It is a debug build, for tests only: a computer allowed to debug the phone can copy its pairing, so unpair it on the host
when you are done, and its logs contain stream keys, so do not publish them.

## More

Using it away from home: [docs/remote-access.md](docs/remote-access.md).
What comes next: [ROADMAP.md](ROADMAP.md). How to work in this repository: [AGENTS.md](AGENTS.md). License: GPL-3.0, as the upstreams.
