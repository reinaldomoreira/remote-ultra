# remote-ultra

Working name. Free, open-source remote desktop for games and work, built on forks of
[Sunshine](https://github.com/SunshineStream/Sunshine) (`sunshine/`, the host),
[Moonlight](https://github.com/moonlight-stream/moonlight-qt) (`moonlight-qt/`, the client) and
[Moonlight for Android](https://github.com/moonlight-stream/moonlight-android) (`moonlight-android/`, in development).

## First use

There are no releases yet: use the [installers](#installers) of a `CI` run. They have no paid certificate, so the system
warns about them. Download them only from this repository and never turn the protection off for the whole system.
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
session showing that same monitor shares its capture: while the window is open, it can't switch monitors with
Ctrl+Alt+Shift+F1 to F12, and it freezes too if the monitor is unplugged. Once the window closes, it can switch again, and
it moves to another monitor if its own is gone. On a Windows host, if other windows already show every monitor that is
left, the Desktop session closes after 5 seconds and opens again by itself on one of them; other Moonlight clients show an error instead.

A *Virtual monitor* tile appears, whatever the number of monitors, on hosts that can create one: macOS, Linux with KDE
Plasma, and Windows with the driver the installer offers. Opening it adds a monitor to the host until the stream ends;
*Open All Monitors* leaves it out. While it exists, a host with a single monitor shows that one as a tile too.

During a stream, Ctrl+Alt+Shift+O opens a menu to switch monitor, change the quality, exchange files or quit. Use the arrow keys, Enter and Esc.

On Linux without a desktop environment, only one monitor opens at a time, and the menu can't switch it or change the quality.

## Clipboard, keyboard and privacy

- **Clipboard:** text and images you copy on either side reach the other. On by default in the client's settings; up to 16 MB
  each; files have [their own way](#files). A Linux host needs X11 or a Wayland session such as KDE Plasma or Sway, not GNOME ([limits](ROADMAP.md#phase-3-work-and-sharing)).
- **Keyboard:** the client can match the host's shortcuts between a Mac and a PC, and can type characters instead of key
  positions when the layouts differ. Both need a remote-ultra host, and Linux hosts always get key positions.
- **Privacy:** the host can turn its screens off while you are connected ([privacy_mode](sunshine/docs/configuration.md#privacy_mode))
  and lock itself afterwards ([lock_on_disconnect](sunshine/docs/configuration.md#lock_on_disconnect)). Leave privacy mode off
  on a Windows host: it can't do it yet and refuses every connection.

## Files

- **To the host:** drop files on the stream's window, or copy them and choose *Send copied files* in the stream's menu
  (Ctrl+Alt+Shift+O). While the stream holds the mouse, Ctrl+Alt+Shift+Z frees it for dropping. On a Linux client, *Send
  copied files* needs SDL3, as the clipboard does.
- **From the host:** copy files there and choose *Save copied files*.

They arrive in the Downloads folder of the other side, marked as coming from another computer on Windows and macOS. A file
never replaces another: it becomes `name (1)`. Progress and the result show over the stream, and the menu can cancel; what
the host received by then stays in a hidden file for up to 7 days. After a lost connection the transfer goes on by itself;
if you closed the stream, send or save the same file again within 7 days and it continues where it stopped. Closing the
stream can take a while if the file being sent is on a network drive that stopped answering.

Refused: folders, names that Windows can't have, and saving more than 1000 files at once. The receiving disk always keeps
1 GB free. Both sides need remote-ultra. A Linux host in a Wayland session receives files but can't offer them.

## Guests

When a device pairs, the host asks whose it is. Your own gets full control, with no end. A guest gets one of these, for
2 hours unless you choose otherwise:

| Access | May |
|---|---|
| **View only** | See and hear a stream |
| **Gamepad only** | Also play with a gamepad. It is not a hard barrier: Steam and Game Bar accept a gamepad on the desktop too |
| **Full control** | Do anything you can, including approving other devices |

- With view or gamepad access, a guest joins what is running, or opens a monitor or the desktop (unless you set global
  commands, which run with it). They can't start games or apps that run commands, use the clipboard, send or fetch files,
  create virtual monitors, close a game or change your screens, but quitting closes the plain desktop once nobody streams
  it. A monitor nobody else is watching can stay black until something moves on it.
- You approve a guest once; until their time ends they can connect again without asking, even while you are away.
- *Troubleshooting* in the web page `https://localhost:47990` changes, renews or removes the access of each device, at once
  even during a stream, and shows who connected: the last 100 streams of each device, up to 90 days.
- When a guest's time ends, their stream closes and the computer looks unpaired to them. Renew the time there; they don't
  need to pair again.
- While a guest streams, your own connection can't mute the host's speakers or apply its display settings.
- Stock Sunshine shows guests as disabled devices, because it would give them full control. If you ran it with the same
  state file, check each disabled device before you enable it again.
- Guests connect on your network or VPN ([remote access](docs/remote-access.md)). Their Moonlight needs no changes, but it
  says nothing when a view-only guest presses a key.

## Installers

Every pull request that touches a fork builds its installers, kept for 7 days as `installer-*` artifacts of its `CI` run:
`.msi` and `.exe` for Windows, `.dmg` for macOS, `.deb` (host, Ubuntu 24.04) and `.AppImage` (client) for Linux.

`installer-android` holds a test build of the Android app, *Remote Ultra*. So far it does what stock Moonlight does and
installs beside it. Each run signs it with a new key: uninstall the previous one first, which also forgets its paired hosts.
It is a debug build, for tests only: a computer allowed to debug the phone can copy its pairing, so unpair it on the host
when you are done, and its logs contain stream keys, so do not publish them.

## More

Using it away from home: [docs/remote-access.md](docs/remote-access.md).
What comes next: [ROADMAP.md](ROADMAP.md). How to work in this repository: [AGENTS.md](AGENTS.md). License: GPL-3.0, as the upstreams.
