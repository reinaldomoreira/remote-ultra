#!/usr/bin/env bash
# A throwaway Plasma session in a container (Docker needed):
#   kwin-session.sh              runs the tests that change its monitors and clipboard
#   kwin-session.sh serve <dir>  keeps it for programs outside, as tooling/e2e-kde.mjs needs: with its sockets, its log,
#     its monitor (connector) and commands that run inside it (bin/) in the new folder <dir>, until `docker rm -f remote-ultra-kde`
# Custom modes on virtual monitors need Plasma 6.7, newer than what the supported Ubuntu releases ship, so the
# test binary built there runs in Arch with its own loader and libraries. Image and packages are of one fixed day.
# KWin only makes virtual monitors with OpenGL, which needs a DRM device. Without a GPU, `modprobe vgem` gives one for the
# tests, and `modprobe vkms` one with a monitor, which `serve` shows: KWin reads mice and keyboards only with a real monitor.
set -euo pipefail

if [ "${1:-}" != inside ]; then
  image=archlinux:base-20261220.0.641360@sha256:ff915a70e9b20e35d4bd0b596df4d5955ad252c3df03b9fcc8f71890ea5ae334
  script=$(realpath "$0")
  if [ "${1:-}" = serve ]; then
    dir=$2
    mkdir -m 700 "$dir" "$dir/bin"
    # The runner's /dev and udev: KWin finds there the mouse that the host creates. The runner's processes: PipeWire looks at its clients'
    docker run -d --name remote-ultra-kde --privileged --network host --pid host -v /dev:/dev -v /run/udev:/run/udev:ro \
      -v "$dir:$dir" -v "$script:/kwin-session.sh:ro" -e "XDG_RUNTIME_DIR=$dir" -e WAYLAND_DISPLAY=wayland-test \
      -e "DBUS_SESSION_BUS_ADDRESS=unix:path=$dir/bus" -e "TESTER=$(id -u)" "$image" bash /kwin-session.sh inside serve
    for command in kscreen-doctor wl-copy wl-paste gdbus eglgears_wayland; do
      printf '#!/bin/sh\nexec docker exec -i -u %s remote-ultra-kde %s "$@"\n' "$(id -u)" "$command" > "$dir/bin/$command"
      chmod +x "$dir/bin/$command"
    done
    for _ in $(seq 300); do
      [ ! -e "$dir/ready" ] || exit 0
      [ "$(docker inspect -f '{{.State.Running}}' remote-ultra-kde)" = true ] || break
      sleep 1
    done
    docker logs remote-ultra-kde
    exit 1
  fi
  tests=$(cd "$(dirname "$0")/../../../build/tests" && pwd)
  libs=$(mktemp -d)
  trap 'rm -rf "$libs"' EXIT
  ldd "$tests/test_sunshine" | grep -o '/[^ ]*' | xargs cp -Lt "$libs"
  chmod 755 "$libs"
  docker run --rm --device /dev/dri -v "$tests:/tests:ro" -v "$libs:/libs:ro" -v "$script:/kwin-session.sh:ro" \
    -e XDG_RUNTIME_DIR=/run/user/1000 -e WAYLAND_DISPLAY=wayland-test -e DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus -e TESTER=1000 \
    "$image" bash /kwin-session.sh inside
  exit
fi

if [ "$(id -u)" = 0 ]; then
  # shellcheck disable=SC2016 # pacman expands these
  echo 'Server = https://archive.archlinux.org/repos/2026/12/20/$repo/os/$arch' > /etc/pacman.d/mirrorlist
  packages=(kwin libkscreen mesa pipewire wireplumber wl-clipboard)
  [ "${2:-}" != serve ] || packages+=(swaybg mesa-utils)
  # The archive stalls at times; what was downloaded stays, so another try goes on from there
  for try in 1 2 3; do
    pacman -Syu --noconfirm --needed "${packages[@]}" > /tmp/pacman.log 2>&1 && break
    if [ "$try" = 3 ]; then
      cat /tmp/pacman.log
      exit 1
    fi
    sleep 10
  done
  setcap -r /usr/bin/kwin_wayland # a container has no CAP_SYS_NICE to give, and the program would not start
  chmod a+rw /dev/dri/*
  useradd -m -u "$TESTER" tester # KWin refuses to run as root
  install -d -o tester -m 700 "$XDG_RUNTIME_DIR"
  exec runuser -u tester -- bash "$0" "$@"
fi

export KWIN_WAYLAND_NO_PERMISSION_CHECKS=1 LIBGL_ALWAYS_SOFTWARE=1 REMOTE_ULTRA_TEST_KWIN=1
export GCOV_PREFIX=/tmp/gcov # the build directory the coverage counters go to does not exist here
trap 'kill $(jobs -p) 2> /dev/null || true' EXIT
log=$XDG_RUNTIME_DIR/kwin.log
wait_for() {
  for _ in $(seq 100); do
    "$@" > /dev/null 2>&1 && return
    sleep 0.2
  done
  echo "Gave up waiting for: $*"
  cat "$log"
  kwin_info || true
  exit 1
}
kwin_info() {
  gdbus call --session -d org.kde.KWin -o /KWin -m org.kde.KWin.supportInformation
}
kwin_renders() {
  kwin_info | grep 'Compositing is active' | grep 'OpenGL version'
}
dbus-daemon --session --address="$DBUS_SESSION_BUS_ADDRESS" --fork
pipewire > /tmp/pipewire.log 2>&1 &
wait_for test -S "$XDG_RUNTIME_DIR/pipewire-0"
wireplumber > /tmp/wireplumber.log 2>&1 &

if [ "${2:-}" = serve ]; then
  # The machine may have another card, as GitHub's do
  connector=$(echo /sys/devices/*/vkms/drm/card*/card*-Virtual-*)
  ln -s "$connector" "$XDG_RUNTIME_DIR/connector"
  card=$(basename "$(dirname "$connector")")
  # The scripts of the test tell it where the pointer is
  KWIN_DRM_DEVICES=/dev/dri/$card QT_LOGGING_RULES='kwin_scripting.debug=true' kwin_wayland --drm --socket "$WAYLAND_DISPLAY" > "$log" 2>&1 &
  wait_for kwin_renders
  # One color for the monitor of the machine and another for those that come later
  swaybg -o "${connector##*/"$card"-}" -m solid_color -c c06020 -o '*' -m solid_color -c 2060c0 > /tmp/swaybg.log 2>&1 &
  touch "$XDG_RUNTIME_DIR/ready"
  wait
fi

kwin_wayland --virtual --width 1280 --height 800 --socket "$WAYLAND_DISPLAY" > "$log" 2>&1 &
wait_for kwin_renders

mkdir /tmp/run
cd /tmp/run
# The layout's thread never ends, so it stays out of the tests that fork
for filter in 'DesktopLayoutKwinSessionTest.*' 'VirtualDisplayKwinSessionTest.*:ClipboardWaylandSessionTest.*'; do
  /libs/ld-linux-x86-64.so.2 --library-path /libs /tests/test_sunshine --gtest_color=yes --gtest_filter="$filter" | tee -a out.log || {
    tail -n 30 "$log"
    exit 1
  }
done
if grep -q SKIPPED out.log; then
  echo "The session tests were skipped"
  exit 1
fi
