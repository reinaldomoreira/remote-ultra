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

During a stream, Ctrl+Alt+Shift+O opens a menu to switch monitor, change the quality or quit. Use the arrow keys, Enter and Esc.

On Linux without a desktop environment, only one monitor opens at a time, and the menu can't switch it or change the quality.

## Clipboard, keyboard and privacy

- **Clipboard:** text and images you copy on either side reach the other. On by default in the client's settings; up to 16 MB
  each, no files. A Linux host needs X11 or a Wayland session such as KDE Plasma or Sway, not GNOME ([limits](ROADMAP.md#phase-3-work-and-sharing)).
  On Android it works while the stream is in front, needs Android 9, and leaves out what Android marks as sensitive.
  A photo from the phone that exceeds the limit as PNG, or 36 megapixels, is made smaller until it fits; Android takes texts of up to about half a million characters.
- **Keyboard:** the client can match the host's shortcuts between a Mac and a PC, and can type characters instead of key
  positions when the layouts differ. Both need a remote-ultra host, and Linux hosts always get key positions.
- **Typing on the phone:** the Android app takes accents, emoji and corrected words from the on-screen keyboard and asks it
  not to learn from them. A bar above it has Esc, Tab, Ctrl, Alt, Shift, Win (Cmd on a Mac), arrows, Del and F1 to F12: tap a
  modifier for one key, tap again to lock it. Brazilian ABNT2 keyboards work. On a Linux host and on a stock one, symbols
  assume a US layout there; accents and emoji reach only the Linux apps that accept Ctrl+Shift+U codes, and in others, such as
  a terminal, they type the code and Enter.
- **Privacy:** the host can turn its screens off while you are connected ([privacy_mode](sunshine/docs/configuration.md#privacy_mode))
  and lock itself afterwards ([lock_on_disconnect](sunshine/docs/configuration.md#lock_on_disconnect)). Leave privacy mode off
  on a Windows host: it can't do it yet and refuses every connection.

## Installers

Every pull request that touches a fork builds its installers, kept for 7 days as `installer-*` artifacts of its `CI` run:
`.msi` and `.exe` for Windows, `.dmg` for macOS, `.deb` (host, Ubuntu 24.04) and `.AppImage` (client) for Linux.

`installer-android` holds a test build of the Android app, *Remote Ultra*. It does what stock Moonlight does and
installs beside it. With our host, the monitors have their own section in the app list. The Back action or the small bar
at the left edge opens a menu over the stream: change monitor, show the quality, open the keyboard or the bar of
extra keys, reset the zoom, disconnect. With a
keyboard it is Ctrl+Alt+Shift+O, also the way for a mouse that the stream has captured. Fingers have
[gestures and zoom](docs/remote-access.md#gestures-on-a-phone). A lost stream opens again
by itself, also when you come back to the app. Each run signs it with a new key: uninstall the previous one first, which also forgets its paired hosts.
It is a debug build, for tests only: a computer allowed to debug the phone can copy its pairing, so unpair it on the host
when you are done, and its logs name your computers and their addresses, so do not publish them.

## More

Using it away from home: [docs/remote-access.md](docs/remote-access.md).
What comes next: [ROADMAP.md](ROADMAP.md). How to work in this repository: [AGENTS.md](AGENTS.md). License: GPL-3.0, as the upstreams.
