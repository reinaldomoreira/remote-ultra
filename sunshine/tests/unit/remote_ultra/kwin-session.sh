#!/usr/bin/env bash
# Runs the tests that change a KDE session's monitors and clipboard, inside a throwaway Plasma of a container (Docker needed).
# Custom modes on virtual monitors need Plasma 6.7.
# KWin only makes virtual monitors with OpenGL, which needs a DRM device: `modprobe vgem` gives one without a GPU.
set -euo pipefail
. "$(dirname "$0")/arch-session.sh"

prepare() {
  setcap -r /usr/bin/kwin_wayland # a container has no CAP_SYS_NICE to give, and the program would not start
  chmod a+rw /dev/dri/*
}
enter_arch "${1:-}" 'kwin libkscreen mesa pipewire wireplumber wl-clipboard' --device /dev/dri

export KWIN_WAYLAND_NO_PERMISSION_CHECKS=1 REMOTE_ULTRA_TEST_KWIN=1
kwin_renders() {
  gdbus call --session -d org.kde.KWin -o /KWin -m org.kde.KWin.supportInformation | tee /tmp/kwin-info.log |
    grep 'Compositing is active' | grep 'OpenGL version'
}
start_pipewire
kwin_wayland --virtual --width 1280 --height 800 --socket "$WAYLAND_DISPLAY" > /tmp/desktop.log 2>&1 &
wait_for kwin_renders

# The layout's thread never ends, so it stays out of the tests that fork
run_tests 'DesktopLayoutKwinSessionTest.*' 'VirtualDisplayKwinSessionTest.*:ClipboardWaylandSessionTest.*'
