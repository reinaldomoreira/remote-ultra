# remote-ultra

Working name. Free, open-source remote desktop for games and work, built on forks of
[Sunshine](https://github.com/SunshineStream/Sunshine) (`sunshine/`, the host) and
[Moonlight](https://github.com/moonlight-stream/moonlight-qt) (`moonlight-qt/`, the client).

Every pull request that touches a fork builds its installers, kept for 7 days as `installer-*` artifacts of its `CI` run:
`.msi` and `.exe` for Windows, `.dmg` for macOS, `.deb` (host, Ubuntu 24.04) and `.AppImage` (client) for Linux. They are
unsigned, so Windows SmartScreen and macOS Gatekeeper warn about them. The macOS host has no signature at all, which
Apple Silicon refuses to run; sign it locally after copying it to Applications:

```bash
xattr -cr /Applications/Sunshine.app && codesign --force --deep --sign - /Applications/Sunshine.app
```

What comes next: [ROADMAP.md](ROADMAP.md). How to work in this repository: [AGENTS.md](AGENTS.md). License: GPL-3.0, as both upstreams.
