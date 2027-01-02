# Remote Ultra

Free, open-source remote desktop for games and work, built on forks of
[Sunshine](https://github.com/SunshineStream/Sunshine) (`sunshine/`, the host),
[Moonlight](https://github.com/moonlight-stream/moonlight-qt) (`moonlight-qt/`, the client) and
[Moonlight for Android](https://github.com/moonlight-stream/moonlight-android) (`moonlight-android/`, in development).

## First use

There are no releases yet. Sign in to GitHub, which it asks for to download, open the latest
[nightly run on `main`](https://github.com/reinaldomoreira/remote-ultra/actions/workflows/ci.yaml?query=branch%3Amain+event%3Aschedule+is%3Asuccess)
and take the file of your system under *Artifacts*:

Each system has one app, which uses your other computers and, [once you turn it on](#this-computer), lets this one be controlled.

| System | Artifact |
|---|---|
| Windows (x64) | `installer-windows` |
| macOS | `installer-macos` ([good to know](#one-app-on-macos)) |
| Ubuntu 24.04 | `installer-linux` |
| Fedora 45, Arch Linux | `installer-fedora`, `installer-arch`, [not in every run](#installers) |
| Android | `installer-android` |

Windows on ARM and Linux distributions other than Ubuntu, Fedora and Arch have no version for now.

The [installers](#installers) have no paid certificate, so the system warns about them. Download them only from there,
and never turn the protection off for the whole system.
On Linux it replaces an installed stock Sunshine. On Windows (x64) it installs next to stock Sunshine and Moonlight and
[takes over their settings](#coming-from-sunshine-on-windows).

1. **Install** *Remote Ultra* on the computer you want to control (the host) and on the one you will use (the client).
2. **Allow the warning**, for these files only:
   - Windows: *More info*, then *Run anyway*.
   - macOS: drag the app to *Applications* and open it. macOS says it can't verify the app: choose *Done*, not *Move to Trash*.
     Then click *Open Anyway* at the bottom of *System Settings > Privacy & Security* and confirm with your password.
     It asks once per version you install by hand, not for one that the app installs itself.
3. **Turn control on,** on the host only: open the app, choose [*This computer*](#this-computer) at the top, then *Turn on*.
4. **macOS host only:** allow *Remote Ultra* under *Screen Recording* and *Remote Ultra Host* under *Accessibility* in
   *Privacy & Security*, then turn control off and on again. After each update macOS wants it again, at the Mac itself:
   remove both entries and allow them again.
5. **Pair:** in the client, select the host; it shows a 4-digit PIN. On the host, enter the PIN in *This computer*. The
   pairing notification and *Pair a Device* in the tray menu do the same.

## This computer

After a first installation nobody can control the computer. *This computer*, at the top of the app, changes that:

- **Turn on** lets your devices control it, from now on and after every restart or, on macOS and Linux, login. **Turn off** ends
  that. Updates keep your choice.
- **Devices:** approve the ones that ask, with their PIN, and remove the ones you no longer want. While somebody controls the
  computer, it approves none.
- **More settings** opens the web page of this computer, `https://127.0.0.1:47990`, with everything else. Choose its user and
  password in *This computer* first.

Windows asks for an administrator to turn it on or off, and to manage devices: once each time the app runs, and again after 15
minutes without use. For a computer that you set up without the app, see [Installers](#installers).

### Turn on failed

On Windows, everything is then as before. The usual causes:

- **Other users can change Sunshine's settings,** for example in a folder directly under `D:\`, so they are not copied. If you
  trust them, stop Sunshine and, as administrator in our installation folder, run
  `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\import-stock-config.ps1 -Source "<Sunshine's folder>"`. Then turn control on again.
- **A Sunshine that was opened by hand still runs.** Choose *Quit* in its tray menu, then turn control on again.
- **Another program uses one of the ports,** TCP 47984, 47989, 47990 or 48010. Close it: `netstat -abno`, as administrator, names it.

For any other cause, `tools\remote_ultra_host.exe on`, in a console with administrator rights, says which step failed.

## One app on macOS

Drag *Remote Ultra* to *Applications* first; from the `.dmg` it can't turn the host on. The host inside it needs Apple Silicon
and macOS 15. On other Macs the app only connects to other computers, and *This computer* is hidden.

- **Control of this Mac:** if you turned it off under *Login Items* in *System Settings*, only you can allow it again there.
- **Updates:** the app tells you of a newer version once a day; download it and replace the app. macOS then wants the
  permissions of the host again (step 4 of [First use](#first-use)), at the Mac itself: don't do it from far away. Updating by
  itself waits for a certificate.
- **After replacing the app by hand,** or an update while the host uses another port or address than the usual one, the old host, without the fixes of the new one, keeps running. Turn control off and on again in *This computer*, or log in again, to start the new one.
- **With Sunshine:** it uses the same settings and paired devices, `~/.config/sunshine`. Only one of the two can run: while
  Sunshine runs, ours shows a message and doesn't start. Quit Sunshine, then turn control on again in *This computer*.
- **To remove it,** turn control off before you delete the app, or it keeps running until you log out. Then remove *Remote
  Ultra* from *Screen Recording* and *Remote Ultra Host* from *Accessibility*. The settings and paired devices stay in `~/.config/sunshine`.

## Several monitors

A host with two or more monitors shows each one as a tile next to its apps. A tile opens that monitor in its own window;
*Open All Monitors*, above the tiles or in a monitor's context menu, opens the rest. Each window remembers its place.

A monitor window never moves to another monitor: if its own is unplugged, the picture freezes until it returns. A Desktop
session showing that same monitor shares its capture: while the window is open, it can't switch monitors with
Ctrl+Alt+Shift+F1 to F12, and it freezes too if the monitor is unplugged. Once the window closes, it can switch again, and
it moves to another monitor if its own is gone. On a Windows host, if other windows already show every monitor that is
left, the Desktop session closes after 5 seconds and opens again by itself on one of them; other Moonlight clients show an error instead.

A *Virtual monitor* tile appears, whatever the number of monitors, on hosts that can create one: macOS, Linux with KDE
Plasma, and Windows with the driver that comes when you turn control on. Opening it adds a monitor to the host until the stream ends;
*Open All Monitors* leaves it out. While it exists, a host with a single monitor shows that one as a tile too.

On KDE Plasma, virtual monitors, privacy mode and hosts without a monitor need *Advanced > Force a Specific Capture Method* to be
*Autodetect*, as it is at first, or *KWin Screencast*. Refresh rates other than 60 Hz need Plasma 6.7.

During a stream, Ctrl+Alt+Shift+O opens a menu to switch monitor, change the quality, turn the microphone on,
exchange files or quit. Use the arrow keys, Enter and Esc.

On Linux without a desktop environment, only one monitor opens at a time, and the menu can't switch it or change the quality.

## Gamepads on a Windows or Mac host

Install [ViGEmBus](https://github.com/nefarius/ViGEmBus/releases/latest), a free driver; the host doesn't bring it. It creates
Xbox 360 and DualShock 4 gamepads, whatever gamepad you hold, and gets no more updates. Keyboard and mouse work without it.
If you install it during a stream, connect the gamepad again afterwards.

A Mac host has no gamepads in this version: it ignores yours. Keyboard and mouse work.

In both cases our desktop client and Android app tell you once per stream, when you have a gamepad connected.

## Clipboard, keyboard and privacy

- **Clipboard:** text and images you copy on either side reach the other. With windows of two hosts open, what you copied on
  one host does not reach the other host. On by default in the client's settings; up to 16 MB
  each; files have [their own way](#files). Some Linux desktops can't share it ([limits](ROADMAP.md#phase-3-work-and-sharing)).
  A host with GNOME on Wayland asks once, on its own screen, when a client first wants the clipboard: turn on
  *Allow Remote Interaction*, which enables *Share*, and press that. With portal capture it is part of the capture's
  question. A refusal is remembered; *Reset XDG Portal Capture*, under *Troubleshooting* in the host's web page, makes it ask again.
  On Android it works while the stream is in front, needs Android 9, and leaves out what Android marks as sensitive.
  A photo from the phone that exceeds the limit as PNG, or 36 megapixels, is made smaller until it fits; Android takes texts of up to about half a million characters.
- **Keyboard:** the client can match the host's shortcuts between a Mac and a PC (while it captures system keys, Cmd+Tab
  and Alt+Tab switch windows on the other system; Ctrl+Tab stays, for browser tabs), and can type characters instead of key
  positions when the layouts differ. Both need a remote-ultra host, and Linux hosts always get key positions.
- **Typing on the phone:** the Android app takes accents, emoji and corrected words from the on-screen keyboard and asks it
  not to learn from them. A bar above it has Esc, Tab, Ctrl, Alt, Shift, Win (Cmd on a Mac), arrows, Del and F1 to F12: tap a
  modifier for one key, tap again to lock it. Brazilian ABNT2 keyboards work. On a Linux host and on a stock one, symbols
  assume a US layout there; accents and emoji reach only the Linux apps that accept Ctrl+Shift+U codes, and in others, such as
  a terminal, they type the code and Enter.
- **Ctrl+Alt+Del:** some Windows computers ask for it before anybody can sign in or unlock, and a client can't send it as
  keys. Turn on *Let Clients Send Ctrl+Alt+Del* under *Input* in the host's settings
  ([what it changes in Windows](sunshine/docs/configuration.md#ctrl_alt_del)); the stream menu (Ctrl+Alt+Shift+O) of
  clients with full access then has *Send Ctrl+Alt+Del*, and so does the menu of the Android app. The entry follows
  the access that the client had when the stream started.
- **Microphone:** in the stream menu (Ctrl+Alt+Shift+O), *Turn microphone on* sends this computer's microphone to a
  remote-ultra host, and the overlay says so while it is on. It is off at the start of every stream, also after a
  reconnection, and only one window per host can use it. In the host's apps, pick the virtual microphone that the overlay
  names as the input. The host needs one:
  - Windows: *Steam Streaming Microphone*. If Steam is installed, turning the microphone on for the first time installs its
    driver ([install_steam_audio_drivers](sunshine/docs/configuration.md#install_steam_audio_drivers)). Without Steam,
    install [VB-CABLE](https://vb-audio.com/Cable/) and pick *CABLE Output*.
  - macOS: install [BlackHole 2ch](https://existential.audio/blackhole/).
  - Linux: nothing to install; *Remote-Ultra-Microphone* exists while the microphone is on.

  The device can't be the one the host streams its own sound from, or you would hear yourself.
  A host that [refuses the client's keyboard](sunshine/docs/configuration.md#keyboard) also refuses its microphone.
- **Privacy:** the host can turn its screens off while you are connected ([privacy_mode](sunshine/docs/configuration.md#privacy_mode))
  and lock itself afterwards ([lock_on_disconnect](sunshine/docs/configuration.md#lock_on_disconnect)). Leave privacy mode off
  on a Windows host: it can't do it yet and refuses every connection. On other hosts, guests with view or gamepad access then
  connect only while a device with full control does.

## Files

- **To the host:** drop files on the stream's window, or copy them and choose *Send copied files* in the stream's menu
  (Ctrl+Alt+Shift+O). While the stream holds the mouse, Ctrl+Alt+Shift+Z frees it for dropping. On a Linux client, *Send
  copied files* needs SDL3, as the clipboard does.
- **From the host:** copy files there and choose *Save copied files*.

They arrive in the Downloads folder of the other side, marked as coming from another computer on Windows and macOS. A file
never replaces another: it becomes `name (1)`. Progress and the result show over the stream, and the menu can cancel; what
the host received by then stays in a hidden file, which the next file that arrives there after 7 days removes. After a lost connection the transfer goes on by itself;
if you closed the stream, send or save the same file again within 7 days and it continues where it stopped. Closing the
stream can take a while if the file being sent is on a network drive that stopped answering.

Refused: folders, names that Windows can't have, and saving more than 1000 files at once. The receiving disk always keeps
1 GB free. Both sides need remote-ultra; the Android app can't exchange files yet. A Linux host in a Wayland session or without a system tray
receives files but can't offer them.

## Guests

When a device pairs, the host asks whose it is. Your own gets full control, with no end. A guest gets one of these, for
2 hours unless you choose otherwise:

| Access | May |
|---|---|
| **View only** | See and hear a stream |
| **Gamepad only** | Also play with a gamepad; not offered on a Mac host. It is not a hard barrier: Steam and Game Bar accept a gamepad on the desktop too |
| **Full control** | Do anything you can, including approving other devices |

- With view or gamepad access, a guest joins what is running, or opens a monitor or the desktop (unless you set global
  commands, which run with it). They can't start games or apps that run commands, use the clipboard or their
  microphone, send or fetch files, create virtual monitors, close a game or change your screens, but quitting closes the
  plain desktop once nobody streams it. A monitor nobody else is watching can stay black until something moves on it.
  While the host has no monitor but a virtual one of yours, the desktop they open is that one.
- You approve a guest once; until their time ends they can connect again without asking, even while you are away.
- *Troubleshooting* in the web page `https://127.0.0.1:47990` changes, renews or removes the access of each device, at once
  even during a stream, and shows who connected: the last 100 streams of each device, up to 90 days.
- When a guest's time ends, their stream closes and our desktop client and Android app tell them why. In other clients, and
  for a host with a certificate from a public authority, the computer looks unpaired. Renew the time there; they don't need to
  pair again.
- While a guest streams, your own connection can't mute the host's speakers or apply its display settings.
- Stock Sunshine shows guests as disabled devices, because it would give them full control. If you ran it with the same
  state file, check each disabled device before you enable it again.
- Guests connect on your network or VPN ([remote access](docs/remote-access.md)). Their Moonlight needs no changes, but it
  says nothing when a view-only guest presses a key.

## Coming from Sunshine or Moonlight

On Windows our host, and everywhere our client, is called *Remote Ultra* and has its own settings. Each
copies those of the stock program, or of an older build of ours, once, and never changes the original. Later changes in one don't reach the other.

### Coming from Moonlight

The first time our client starts, it copies the paired computers, this computer's key and the preferences of Moonlight.

- Both then share one key: a host sees them as the same device, and removing it there disconnects both.
- On Windows, uninstalling Moonlight deletes them. To keep them, run this in a Command Prompt before you uninstall it, and open
  the file it makes on your desktop before you start our client for the first time:
  `reg export "HKCU\Software\Moonlight Game Streaming Project" "%USERPROFILE%\Desktop\moonlight.reg"`.
  The file holds this computer's key: delete it afterwards.
- A portable copy only looks for Moonlight's settings in its own folder. Those of the Flatpak and Snap versions are not found.
- To copy again, close our client, delete its settings and start it: `HKEY_CURRENT_USER\Software\Remote Ultra` on Windows,
  `~/.config/Remote Ultra` on Linux; on macOS run `defaults delete "io.github.reinaldomoreira.remoteultra.Remote Ultra"`.

### Coming from Sunshine on Windows

Turning control on for the first time copies the settings, apps and pairings of an installed Sunshine, so paired devices keep
working. Installing ours changes nothing in Sunshine.

Only one of the two can run. The app asks before it turns Sunshine off; [without the app](#installers) that needs
`--replace-stock`. To go back, turn control off in *This computer*, then open *Services*, set *Sunshine Service* to
*Automatic* and start it. An update of ours keeps that choice.

While Sunshine's service runs, our host doesn't start and says so in its log, and in a window when opened by hand. Nothing
stops you from starting Sunshine while ours runs: connections then fail at random. After uninstalling ours, turn
*Sunshine Service* on again as above. Uninstalling an older build of ours takes the virtual display driver with it: run
`tools\remote_ultra_vdd.exe install` in our installation folder as administrator to get it back.

If the copy fails, control stays off and Sunshine goes on as before: see [Turn on failed](#turn-on-failed).

## Installers

Each `CI` run that builds host and client keeps the installers for 7 days, as `installer-*` artifacts.
Artifacts with `sunshine` or `moonlight` in their name are only parts of them, for tests.

`installer-windows` is one `.msi` (x64). It asks whether the app may [contact servers on the internet](PRIVACY.md#desktop-client);
to change that later for all users, open *Apps*, *Remote Ultra*, *Modify*. To install without questions and turn control on, as administrator:

```bat
start /wait msiexec /i <file> /qn
"%ProgramFiles%\Remote Ultra\tools\remote_ultra_host.exe" on
```

- Without the second line, control stays as it was: off in a new installation. `off` instead of `on` turns it off.
- `on` ends with 0 if the host works, 1 if it failed and put everything back, 2 if it was called wrongly, 3 if Sunshine is in the
  way (`on --replace-stock` copies its settings and turns it off), 4 if it failed and could not put everything back, and 5 if
  the settings of Sunshine could not be copied and everything is as before.
- `on` may leave a question of Windows on the screen, about the publisher of the virtual display driver. Without an answer only
  virtual monitors are missing.
- `CONTACT_INTERNET=0` after `/qn` is the no to servers on the internet. With the same version already installed it is
  `ADDLOCAL=Offline`, and `REMOVE=Offline` for yes. The `.msi` must then have the name of the file that was installed (after an
  update from within the app, its name in the release), or Windows stops with an error that does not say why. `ADDLOCAL=ALL` also means no.

Besides the program it adds two firewall rules, a service that stays disabled until you turn control on, and the opening of
invitation links (only once `packaging/brand.json` has their page). Turning control on adds the virtual display driver and, if
Steam is installed, Steam's drivers for streaming sound. Microsoft's Visual C++ files are only in the app's folder, and
GameInput is not installed. An uninstall leaves settings, pairings, logs, received files, Steam's sound drivers, a stock Sunshine
turned off, and the trust in the display driver's publisher if you gave it.

`installer-linux` is one `.deb` for Ubuntu 24.04. It adds one entry, *Remote Ultra*, to the menu. It replaces an installed
Sunshine and keeps its settings and paired devices. To turn control on without the app, run
`systemctl --user enable --now app-dev.lizardbyte.app.Sunshine` as the user who is to be controlled. After an update, the host
that is running stays the old one until you log in again.

Fedora 45 and Arch Linux have packages that do the same, in `installer-fedora` and `installer-arch` of the runs that change the
packages. Nothing updates them by itself: install the newer file over the old one. Unpack the artifact and, in its folder:

- **Fedora:** `sudo dnf install ./remote-ultra-*.rpm`. It is not signed. Other Fedora versions need a package of their own.
- **Arch:** `sudo pacman -Syu`, then `sudo pacman -U remote-ultra-*.pkg.tar.zst`, and answer yes if it asks to replace
  Sunshine. If an update of Arch breaks the host, build the package again with the release's `PKGBUILD`: unpack
  `remote-ultra-*-PKGBUILD.tar.gz` into an empty folder and run `makepkg -si` there. For an NVIDIA card, install `cuda`
  before that. The `PKGBUILD` of a `CI` run doesn't work, as it downloads the client from the release.

`installer-android` holds a test build of the Android app, *Remote Ultra*. It does what stock Moonlight does and
installs beside it. With our host, the monitors have their own section in the app list. The Back action or the small bar
at the left edge opens a menu over the stream: change monitor, show the quality, open the keyboard or the bar of
extra keys, reset the zoom, disconnect. With a
keyboard it is Ctrl+Alt+Shift+O, also the way for a mouse that the stream has captured. Ctrl+Alt+Shift+Z releases the mouse,
touch and the hardware keyboard, while text from the on-screen keyboard and the extra keys still reach the host. Fingers have
[gestures and zoom](docs/remote-access.md#gestures-on-a-phone). A lost stream opens again by itself, and so does one you
left by switching app, if you come back within 10 minutes. Each run signs it with a new key: uninstall the previous one first, which also forgets its paired hosts.
It is a debug build, for tests only: a computer allowed to debug the phone can copy its pairing, so unpair it on the host
when you are done, and its logs name your computers and their addresses, so do not publish them.

## Contributing

See [AGENTS.md](AGENTS.md) for how to work in this repository. Pull requests go to `main`; passing `CI` is required before a change can merge, and the maintainer decides what merges.

## More

The texts we added are in English and Brazilian Portuguese; in other languages they appear in English. The host's tray
menu, notifications, *Pair a Device* window and warning at the start about an installed Sunshine follow the language chosen
in its settings page.

An optional account, without e-mail or password, that puts your computers in the list on all your devices is being built. It is
[not available yet](docs/remote-access.md#account-not-available-yet), and everything works without it.
[Invitation links](docs/remote-access.md#invitation-links-not-available-yet), which let a friend ask for access, are not
available yet either.

Using it away from home: [docs/remote-access.md](docs/remote-access.md).
Which servers it contacts and what stays on your computer: [PRIVACY.md](PRIVACY.md).
[Code signing policy](docs/signing.md).
What comes next: [ROADMAP.md](ROADMAP.md). License: GPL-3.0, as the upstreams.
