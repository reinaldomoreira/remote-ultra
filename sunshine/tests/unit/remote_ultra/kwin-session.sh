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
# Started again when it ends, as Plasma does: a test ends it
while :; do
  kwin_wayland --virtual --width 1280 --height 800 --socket "$WAYLAND_DISPLAY" || sleep 1
done > /tmp/desktop.log 2>&1 &
wait_for kwin_renders

# Arch's libraries first, because PipeWire loads its plugins from there
loader=(/lib64/ld-linux-x86-64.so.2 --library-path /usr/lib:/libs)
# The layout's thread never ends, so it stays out of the tests that fork; those lock the session for good, so they are last
for filter in 'DesktopLayoutKwinSessionTest.*' 'VirtualDisplayKwinCaptureSessionTest.*' 'VirtualDisplayKwinSessionTest.*:ClipboardWaylandSessionTest.*'; do
  wait_for kwin_renders
  run_tests "$filter"
done
