#!/usr/bin/env bash
# Runs the tests that change a KDE session's monitors and clipboard, inside a throwaway Plasma of a container (Docker needed).
# Custom modes on virtual monitors need Plasma 6.7, newer than what the supported Ubuntu releases ship, so the
# test binary built there runs in Arch with its own loader and libraries. Image and packages are of one fixed day.
# KWin only makes virtual monitors with OpenGL, which needs a DRM device: `modprobe vgem` gives one without a GPU.
set -euo pipefail

if [ "${1:-}" != inside ]; then
  tests=$(cd "$(dirname "$0")/../../../build/tests" && pwd)
  script=$(realpath "$0")
  libs=$(mktemp -d)
  trap 'rm -rf "$libs"' EXIT
  ldd "$tests/test_sunshine" | grep -o '/[^ ]*' | xargs cp -Lt "$libs"
  chmod 755 "$libs"
  docker run --rm --device /dev/dri -v "$tests:/tests:ro" -v "$libs:/libs:ro" -v "$script:/kwin-session.sh:ro" \
    archlinux:base-20261220.0.641360@sha256:ff915a70e9b20e35d4bd0b596df4d5955ad252c3df03b9fcc8f71890ea5ae334 bash /kwin-session.sh inside
  exit
fi

if [ "$(id -u)" = 0 ]; then
  # shellcheck disable=SC2016 # pacman expands these
  echo 'Server = https://archive.archlinux.org/repos/2026/12/20/$repo/os/$arch' > /etc/pacman.d/mirrorlist
  # The archive stalls at times; what was downloaded stays, so another try goes on from there
  for try in 1 2 3; do
    pacman -Syu --noconfirm --needed kwin libkscreen mesa pipewire wireplumber wl-clipboard > /tmp/pacman.log 2>&1 && break
    if [ "$try" = 3 ]; then
      cat /tmp/pacman.log
      exit 1
    fi
    sleep 10
  done
  setcap -r /usr/bin/kwin_wayland # a container has no CAP_SYS_NICE to give, and the program would not start
  chmod a+rw /dev/dri/*
  useradd -m tester # KWin refuses to run as root
  install -d -o tester -m 700 /run/user/1000
  exec runuser -u tester -- dbus-run-session bash "$0" inside
fi

export XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-test
export KWIN_WAYLAND_NO_PERMISSION_CHECKS=1 LIBGL_ALWAYS_SOFTWARE=1 REMOTE_ULTRA_TEST_KWIN=1
export GCOV_PREFIX=/tmp/gcov # the build directory the coverage counters go to does not exist here
trap 'kill $(jobs -p) 2> /dev/null || true' EXIT
wait_for() {
  for _ in $(seq 100); do
    "$@" > /dev/null 2>&1 && return
    sleep 0.2
  done
  echo "Gave up waiting for: $*"
  cat /tmp/kwin.log
  kwin_info || true
  exit 1
}
kwin_info() {
  gdbus call --session -d org.kde.KWin -o /KWin -m org.kde.KWin.supportInformation
}
kwin_renders() {
  kwin_info | grep 'Compositing is active' | grep 'OpenGL version'
}
pipewire > /tmp/pipewire.log 2>&1 &
wait_for test -S "$XDG_RUNTIME_DIR/pipewire-0"
wireplumber > /tmp/wireplumber.log 2>&1 &
kwin_wayland --virtual --width 1280 --height 800 --socket "$WAYLAND_DISPLAY" > /tmp/kwin.log 2>&1 &
wait_for kwin_renders

mkdir /tmp/run
cd /tmp/run
# The layout's thread never ends, so it stays out of the tests that fork
for filter in 'DesktopLayoutKwinSessionTest.*' 'VirtualDisplayKwinSessionTest.*:ClipboardWaylandSessionTest.*'; do
  /libs/ld-linux-x86-64.so.2 --library-path /libs /tests/test_sunshine --gtest_color=yes --gtest_filter="$filter" | tee -a out.log || {
    tail -n 30 /tmp/kwin.log
    exit 1
  }
done
# GoogleTest passes when no test matches
for suite in DesktopLayoutKwinSessionTest VirtualDisplayKwinSessionTest ClipboardWaylandSessionTest; do
  grep -q "tests\? from $suite" out.log || {
    echo "No test of $suite ran"
    exit 1
  }
done
if grep -q SKIPPED out.log; then
  echo "The session tests were skipped"
  exit 1
fi
