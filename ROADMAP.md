# Roadmap

What we build and in which order. Approved by the owner on 2026-12-22. Each phase gets its own design before implementation. Every phase covers Windows, macOS and Linux unless it says otherwise, delivered in that order; on phones, Android comes before iOS.

**First usable version:** phases 0, 1, 1B and 2, plus the clipboard (3.2).

**Status marks:** *Tested* ran in real streams, in the cases named (720p at 60 fps unless they say otherwise). *Built* has code and automated tests, but no check on real machines beyond what the mark says. *Partial* misses what the mark says. *Open* has not started.

## Phase 0: Reliable base

- **0.1** Validate real streams between two machines, across Windows, macOS and Linux, and from the stock Moonlight apps on Android and iOS. Include the lock screen, UAC prompts, and access before login and after a reboot. *[Partial: Windows, macOS and Linux stream to themselves, also with stock Sunshine and Moonlight, macOS and Linux only in CI and in software; our installed Windows host streams the sign-in screen, UAC prompts and the lock screen and takes the client's keys there, also *Send Ctrl+Alt+Del* from our desktop client's menu, tested on Windows Server in CI, in software (the Android app's entry only in unit tests); stock Moonlight on an emulated Android phone streams from our Linux host; Windows and Linux stream to each other from two systems on one machine, in CI and in software; Windows, macOS and Linux also stream to each other between two of GitHub's virtual machines over the internet, all six ways, 720p60 in software; two real machines, a restart of Windows, real phones and iOS not tried]*
- **0.2** Repeatable latency measurement; set the target from the first results. *[Partial: with host and client on one Windows PC (RX 7900 XTX), 1080p60, 1440p at 60, 120 and 144 fps, and 4K (scaled up from 1440p) at 60 and 120 fps all reached the requested rate without network loss; two machines not measured, no target]*
- **0.3** Unsigned installers from CI; Linux build and tests in CI. *[Built]*
- **0.4** Encryption on the local network: an option of the host, off by default as upstream; the owner decided on 2026-12-27 that turning it on by default needs a strong reason. *[Tested: its cost is low. On one idle Windows PC (host and client together, RX 7900 XTX), 1440p at 120 fps in HEVC, asking for 150 Mbps, it added 0.07 ms per frame (95% bounds 0.05 to 0.10, limit 0.2) and cost no frame, with every limit of `tooling/latency.mjs` met. Phones and older processors not measured]*
- **0.5** Virtual gamepads without a paid driver. Windows hosts use ViGEmBus: free, only Xbox 360 and DualShock 4, no more updates; the user installs it. macOS hosts have no gamepads in this version: the only driver upstream supports needs a paid license. Our desktop client and Android app tell a player whose gamepad the host can't take. *[Built; the notice is not tested on a real host yet]*

## Phase 1: Multiple monitors

- **1.1** Host: each session picks its monitor. *[Tested: two monitors at once, on Windows. On Linux hosts with wlr or KMS capture, rotated monitors arrive upright: tested only in CI, with wlr and in software; not with KMS or a GPU. Software encoding of a rotated 4K monitor may stay below 60 fps]*
- **1.2** Client: one window per remote monitor, opened with one click, positions remembered. *[Tested on Linux with clicks in the app; positions also on Windows with a scaled screen. On macOS the same as on Linux, on one Mac in CI, in software, with a virtual second monitor. The frame rate was not measured. Under a Wayland compositor the windows run through XWayland, untested]*
- **1.3** Mouse and keyboard move between windows; audio plays once. *[Tested on Linux, without measuring the frame rate; and on Windows, without a look at the picture or the frame rate, the keys only as far as the host receives them, and the sound as far as what each window plays, not through a sound card. On macOS on one Mac in CI, in software, without measuring the frame rate: it shows where the host moves the pointer, that it then clicks once on that monitor and what it types, not where on the monitor the click lands or that an app there reacts]*
- **1.4** Monitors have clear names (name, position, resolution) and appear in the app list, so stock phone apps can choose one. *[Built: the list tested on Windows, and with stock Moonlight on an emulated Android phone against a Linux host]*
- **1.5** Minimal in-session menu: monitor, quality, quit. *[Tested on Linux, and on macOS on one Mac in CI, in software, both without measuring the frame rate; and on Windows, without a look at the picture or the frame rate]*

## Phase 1B: Easy start

- **1B.1** Pairing inside the app, without the web page. *[Built]*
- **1B.2** Simple installer, still unsigned. *[Built]*

## Phase 2: Virtual monitors

- **2.1** Windows: an existing open-source driver, creating and removing monitors with the connection. *[Tested on Windows Server 2025 in CI, and on 2022 while the test was made, in software: the stream shows the new monitor, which goes away after the client closes or dies and after the host is killed; two clients at once. Not tried on Windows 11 or with a GPU]*
- **2.2** macOS: `CGVirtualDisplay`. *[Tested on macOS 15 and 26 in CI, in software: the stream shows the new monitor, which goes away after the client leaves or dies and after the host quits or is killed. Not tried on a real Mac or with its GPU]*
- **2.3** Linux: one desktop environment first. *[Tested: KDE Plasma 6.7, 720p on a 75 Hz monitor, 50 to 74 fps in CI and in software]*
- **2.4** The virtual monitor matches the client's resolution and refresh rate. *[Tested on Windows in CI: 720p at 60 and 120 Hz, 900p at 30, 1080p and 1440p at 60; and on KDE Plasma 6.7, 720p at 75 Hz; and on macOS in CI: 1600x900 and 3024x1964 at 60 Hz, 1440p at 120 Hz, not 4K, which the CI machines refuse]*
- **2.5** A host without a monitor gets a virtual one automatically. *[Built: tested on KDE Plasma 6.7, as 2.3; on Windows, in CI, with the only screen turned off while another client streams a virtual one, not a host that starts without any screen; on macOS, in CI, with the only screen disconnected]*
- **2.6** Privacy mode: physical screens go dark during remote use, with an option to lock the host on disconnect. *[Partial: not on Windows, whose hosts refuse connections while it is on; accepted for this version. Tested on KDE Plasma 6.7, as 2.3; the lock only without privacy mode. On macOS, tested in CI: the screen is black during the stream, comes back afterwards and after the host is killed, and shows no desktop before the lock screen]*

## Phase 3: Work and sharing

- **3.1** Per-person permissions on a shared screen: view only, gamepad only, full control. Comes before everything else in this phase. *[Built: our desktop client and Android app tell a person with limited access, once, when a stream starts; a stock client gets no notice when its input is refused]*
- **3.2** Two-way clipboard, text and images. Linux limits: the host needs X11, or a Wayland session with a data-control protocol (KDE Plasma, Sway, Hyprland) or with GNOME's clipboard portal (tested with GNOME 46 and 51); the client needs SDL3, which our AppImage has and a build on the original SDL2 lacks. *[Built]*
- **3.3** Temporary invitations with expiry, approval and removal, on the local network or VPN; a local record of who connected. *[Built: our desktop client and Android app tell a guest that their time ended, the app tested on emulated Android 11 and 15; other clients show the host as unpaired]*
- **3.4** Correct shortcuts (Cmd+Tab and Alt+Tab switch windows on the other system) and keyboard layouts between macOS, Windows and Linux, including ABNT2. *[Tested: in CI, with host and client on one machine and simulated key presses; ABNT2, German and US on Windows, macOS and Linux; shortcuts between a Mac and the others in two halves, not between two machines. Gap: typing by character on Linux hosts, accepted for this version]*
- **3.5** File transfer, without folders; Wayland hosts receive files but do not offer them. *[Tested: in CI on Windows, macOS and Linux, in software; and on one Windows PC (host and client together, RX 7900 XTX), 1440p in HEVC and H.264: the stream kept its 60 fps and its quality, without a lost frame, while a 2 GB file was on its way, also on a link limited to 140 Mbit/s. Not between two machines]*
- **3.6** Client microphone on the host. *[Tested: from client to host on Linux and macOS; on Windows only the host's sound output, with a stand-in for the closed drivers. Not tried with a real microphone or call app yet]*

## Phase 4: Away from home

- **4A Network, without an account**
  - **4A.1** Direct connection without opening ports (IPv6, UPnP, NAT traversal), with a measured success rate. *[Partial: opening ports tested against a real router's software in a simulated network; a tunnel for two devices of the same account when no port opens, tested in CI: it opens through ordinary, shared and IPv6 routers in a simulated network, not where a router changes the port for each destination, blocks UDP or, on both sides, answers unexpected packets (on one side it opens at the next attempt, in which the other side sends first), and streams on one machine on each system and from an emulated phone; on one idle Windows PC (RX 7900 XTX), 1440p at 120 fps in HEVC, it added 0.48 ms per frame (95% bounds 0.42 to 0.54, limit 1) and cost no frame, the processor work of the host rose from 21 to 28% of a core and of the client from 9 to 19%; hidden until the account's server is published; between GitHub's machines, over the internet and with a real STUN server, the tunnel's library carries streams between Windows, macOS and Linux, but nothing opened where a Linux machine's router changes ports, and from a Mac to a Windows host it took the second attempt, in which the Mac sends first; no home router tried; the client keeps a local report of how its attempts went, but no rate over many networks is measured yet]*
  - **4A.2** Automatic reconnection and quality adaptation on bad networks. *[Tested: on one Windows PC with a simulated bad network. Changing the quality takes under 0.2 s and cost no frame in 212 changes at 1440p60 on an RX 7900 XTX (H.264, HEVC and AV1). When the network falls from 60 to 10 Mbps, 1440p60 averages 59 fps over the minute, at 6 to 9 Mbps while the network is slow, and full quality is back 6 to 12 s after the network recovers. After a sign-out on a Windows host the stream opens again on the sign-in screen: tested only on Windows Server in CI, with the desktop client]*
  - **4A.3** VPN guide and detection. The app shows whether the connection is direct, through a VPN, or impossible. *[Built]*
- **4B Optional account**
  - **4B.1** List of your computers and help for them to find each other. Everything keeps working without an account, and video never passes through our server. *[Partial: server, host and desktop client are built, tested together on one Linux machine, and hidden until the server is published; so is the Android app, with its screens, tested on an emulated phone and not on a real one]*
  - **4B.2** No e-mail and no password: an already trusted device approves each new one, and the person confirms with five words. Someone who loses their only device recovers with a printed code plus the five words ([format](docs/account-format.md)). *[Partial: the same]*
  - **4B.3** Invitation links over the internet. *[Partial: the host, the desktop client, the Android app and the page are built, and hidden until the server and the page are published]*

## Phase 5: Product

- **5.1** One installer and one app, with host and client together. *[Partial: one Windows installer (x64), one app on macOS and one Linux package each for Ubuntu 24.04, Fedora 45 and Arch; control of the computer is off until the user turns it on in the app, which also approves and removes devices, not tried on a real Mac yet; the other settings are still on a web page, [which will go](https://github.com/reinaldomoreira/remote-ultra/issues/120); none for Windows on ARM]*
- **5.2** Name, icon, code signing, automatic updates and Linux packages. *[Partial: the Windows host and the desktop client have their own name and settings, the host also its service and installer; the macOS app has its own name and ids; [privacy page](PRIVACY.md) and [signing policy](docs/signing.md) written; one version number and a [draft release by hand](docs/releasing.md), which makes a signed apt repository once it has a key; packages for Fedora 45 and Arch with host and client, installed, upgraded, streamed with in software and removed in containers, without updates of their own; an updater for Windows and macOS, tested on both from an installed app to the next version with a test key, that now has its own and on macOS only tells of a new version until there is a certificate; on macOS the host needs its permissions again after each update until there is a certificate; the name is final; Windows is signed once SignPath accepts us, which needs a release first, and macOS stays without a certificate for now]*

## Phase 6: Own mobile app

- **6.1** Fork of Moonlight for Android, with login and work gestures. *[Partial: the app builds under our own id, name and icon; monitors have their own section in the app list, and a menu over the stream switches between them, shows the quality, opens the keyboard and disconnects, the clipboard is shared, fingers have work gestures and a local zoom, hardware and on-screen keyboards type with a bar of extra keys, a lost stream comes back, also on return to the app, and on tablets and unfolded phones the stream turns with the device, except with a stretched picture; the on-screen gamepad has a layout of its own there for portrait; the question for access to the local network, due once it targets Android 17, is built and [off](moonlight-android/app/remote_ultra.gradle); tested on emulated Android 11, 15 and 17 against a Linux host, not on a real phone; the bundle for Google Play is built, [not published](docs/releasing.md#google-play); the account's screens, as 4B.1]*
- **6.2** The same for iOS. *[Open]*

Until then the stock apps work with PIN pairing and an address or VPN, without the account.

## Decisions and accepted risks

- **Multiple monitors use multiple connections,** one client process each, because the client protocol library supports one connection per process. This keeps stock Moonlight compatible at the cost of more GPU and bandwidth. Measure it before promising three or more monitors.
- **No relay server.** Video goes directly between the machines. Some networks (carrier-grade NAT on both sides, corporate) will not connect without a VPN, and VPNs such as Tailscale may relay traffic themselves. Review only if the failure rate measured in 4A.1 is high.
- **The microphone needs a driver we don't ship** on Windows (Steam's or VB-CABLE, both closed but free) and macOS (BlackHole). No free and open Windows driver has the signature Windows asks for. Review with 5.2.
- **Third-party virtual display driver on Windows,** because our own would need Microsoft's signature. The host installer ships Virtual Display Driver 26.12.3 (MIT, signed by SignPath Foundation), x64 only: ARM64 Windows rejects it. Windows asks once whether to trust the publisher; without that, as in a silent install, everything else works. An upgrade keeps the installed driver, even when it cannot ask about a newer one.
- **Private addresses that may belong to a stranger are encrypted by default,** such as another subnet, WireGuard or a router that hides where a connection came from. It adds about 0.07 ms per frame (0.4).
- **Private API on macOS** for virtual monitors, as there is no public one. A system update can break it, and the app can't ship on the App Store.

## Out of scope for now

- Separate desktop per person on one host: future enhancement, [issue 2](https://github.com/reinaldomoreira/remote-ultra/issues/2).
- Browser client, USB passthrough, webcam, pen tilt.
- Company features: SSO, SCIM, admin panel, certifications.
