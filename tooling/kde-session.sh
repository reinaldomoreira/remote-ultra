#!/usr/bin/env bash
# kde-session.sh <dir>: a Plasma session in a container (Docker needed) for programs outside it, as e2e-kde.mjs needs. The new
# folder <dir> gets its sockets, its log (kwin.log), its monitor (connector) and commands that run inside it (bin/).
# It lasts until `docker rm -f remote-ultra-kde`. Only on a machine for tests: KWin reads the machine's mice and keyboards.
# The host must be installed: KWin lets only programs with a desktop file that asks for it capture and add monitors.
# Its monitor is the kernel's virtual one, `modprobe vkms`: without a real one, KWin reads no mouse.
# Image and packages are those of the host's session tests.
set -euo pipefail

if [ "${1:-}" != inside ]; then
  dir=$1
  script=$(realpath "$0")
  pins=$(dirname "$script")/../sunshine/tests/unit/remote_ultra/arch-session.sh
  # shellcheck disable=SC2016 # pacman expands $repo and $arch
  server=$(grep -o 'https://archive\.archlinux\.org/[^ '\'']*' "$pins")
  permission=/usr/share/applications/dev.lizardbyte.app.Sunshine.kwin.desktop
  mkdir -m 700 "$dir" "$dir/bin"
  # /dev and udev: KWin finds the mouse that the host creates. The processes: PipeWire looks at those of its clients
  docker run -d --name remote-ultra-kde --privileged --network host --pid host -v /dev:/dev -v /run/udev:/run/udev:ro \
    -v /usr/bin/sunshine:/usr/bin/sunshine:ro -v "$permission:/usr/local/share/applications/$(basename "$permission"):ro" \
    -v "$dir:$dir" -v "$script:/kde-session.sh:ro" -e "XDG_RUNTIME_DIR=$dir" -e WAYLAND_DISPLAY=wayland-test \
    -e "DBUS_SESSION_BUS_ADDRESS=unix:path=$dir/bus" \
    "$(grep -om1 'archlinux:[^ "]*' "$pins")" bash /kde-session.sh inside "$(id -u)" "$server"
  for command in kscreen-doctor wl-copy wl-paste gdbus eglgears_wayland; do
    printf '#!/bin/sh\nexec docker exec -i -u %s remote-ultra-kde %s "$@"\n' "$(id -u)" "$command" > "$dir/bin/$command"
    chmod +x "$dir/bin/$command"
  done
  while [ "$(docker inspect -f '{{.State.Running}}' remote-ultra-kde)" = true ]; do
    [ ! -e "$dir/ready" ] || exit 0
    sleep 1
  done
  docker logs remote-ultra-kde
  exit 1
fi

if [ "$(id -u)" = 0 ]; then
  echo "Server = $3" > /etc/pacman.d/mirrorlist
  # The archive stalls at times; what was downloaded stays, so another try goes on from there
  for try in 1 2 3; do
    pacman -Syu --noconfirm --needed kwin libkscreen mesa mesa-utils pipewire wireplumber wl-clipboard swaybg > /tmp/pacman.log 2>&1 && break
    if [ "$try" = 3 ]; then
      cat /tmp/pacman.log
      exit 1
    fi
    sleep 10
  done
  setcap -r /usr/bin/kwin_wayland # the program would not start as another user
  # Programs without a menu are unknown to KWin; Plasma's own packages bring one
  mkdir -p /etc/xdg/menus
  echo '<Menu><Name>Applications</Name><DefaultAppDirs/><Include><All/></Include></Menu>' > /etc/xdg/menus/applications.menu
  chmod a+rw /dev/dri/"$(basename /sys/devices/*/vkms/drm/card*)" # not the machine's other card, whose empty console the host would capture
  mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
  mount -o remount,mode=755 /sys/kernel/debug # for the format of the screen, below
  useradd -m -u "$2" tester # KWin refuses to run as root
  exec runuser -u tester -- bash "$0" inside
fi

export LIBGL_ALWAYS_SOFTWARE=1
# A script of the test tells the log where the pointer is; Qt would write to a journal that is not there
export QT_LOGGING_RULES='js.debug=true;kwin_scripting.debug=true;kwin_libinput.debug=true' QT_FORCE_STDERR_LOGGING=1
wait_for() {
  for _ in $(seq 100); do
    "$@" > /dev/null 2>&1 && return
    sleep 0.2
  done
  echo "Gave up waiting for: $*"
  cat "$XDG_RUNTIME_DIR/kwin.log"
  exit 1
}
kwin_renders() {
  gdbus call --session -d org.kde.KWin -o /KWin -m org.kde.KWin.supportInformation | grep 'Compositing is active' | grep 'OpenGL version'
}
dbus-daemon --session --address="$DBUS_SESSION_BUS_ADDRESS" --fork
pipewire > /tmp/pipewire.log 2>&1 &
wait_for test -S "$XDG_RUNTIME_DIR/pipewire-0"
wireplumber > /tmp/wireplumber.log 2>&1 &
# By its driver: the machine may have another card, as GitHub's do
connector=$(echo /sys/devices/*/vkms/drm/card*/card*-Virtual-*)
ln -s "$connector" "$XDG_RUNTIME_DIR/connector"
card=$(basename "$(dirname "$connector")")
# KWin picks one of four orders of colors at random, and the machine's Mesa, with which the host reads the screen, knows two
cat /sys/kernel/debug/dri/*/framebuffer > /dev/null # ends here when it can't be read
for _ in $(seq 20); do
  KWIN_DRM_DEVICES=/dev/dri/$card kwin_wayland --drm --socket "$WAYLAND_DISPLAY" > "$XDG_RUNTIME_DIR/kwin.log" 2>&1 &
  wait_for kwin_renders
  grep -q 'format=[BR]A24' /sys/kernel/debug/dri/*/framebuffer || break
  kill $!
  wait $! || true
done
# One color for that monitor, another for those that come later
swaybg -o "${connector##*/"$card"-}" -m solid_color -c c06020 -o '*' -m solid_color -c 2060c0 > /tmp/swaybg.log 2>&1 &
touch "$XDG_RUNTIME_DIR/ready"
wait
