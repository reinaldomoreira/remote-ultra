#!/usr/bin/env bash
# Runs the tests of the clipboard in a real GNOME session without a screen, inside a container (Docker needed).
# They answer the questions of GNOME's portal with key presses, which --unsafe-mode lets them send through GNOME Shell.
set -euo pipefail
. "$(dirname "$0")/arch-session.sh"

prepare() {
  setcap -r /usr/bin/gnome-shell 2> /dev/null || true # a container has no CAP_SYS_NICE to give
  rm -r /run/systemd/seats # GNOME Shell goes on without logind if it is not there, but not without a system bus
  mkdir -p /run/dbus
  dbus-daemon --system --fork
}
# The capture loads EGL, and its PipeWire, which is Ubuntu's, looks for its plugins where Ubuntu has them
# (package libpipewire-0.3-modules)
ubuntu=/usr/lib/x86_64-linux-gnu
if [ "${1:-}" != inside ]; then
  plugins=("$ubuntu"/libEGL.so.1 "$ubuntu"/libEGL_mesa.so.0 "$ubuntu"/spa-0.2/support/*.so "$ubuntu"/pipewire-0.3/*.so)
fi
enter_arch "${1:-}" 'gnome-shell xdg-desktop-portal-gnome mesa pipewire wireplumber wl-clipboard' \
  -v "$ubuntu/spa-0.2:$ubuntu/spa-0.2:ro" -v "$ubuntu/pipewire-0.3:$ubuntu/pipewire-0.3:ro"

export XDG_CURRENT_DESKTOP=GNOME XDG_SESSION_TYPE=wayland REMOTE_ULTRA_TEST_GNOME=1
dbus-update-activation-environment --all # the portal starts from the bus
start_pipewire
shell() {
  gdbus call --session -d org.gnome.Shell -o /org/gnome/Shell -m org.gnome.Shell.Eval "$1"
}
gnome_is_ready() {
  shell 'Main.layoutManager._startingUp' | grep "'false'"
}
gnome-shell --headless --unsafe-mode --virtual-monitor 1280x800 --wayland-display "$WAYLAND_DISPLAY" --no-x11 > /tmp/desktop.log 2>&1 &
wait_for gnome_is_ready
shell 'Main.overview.hide()' > /dev/null # it takes the focus from the windows

# The second process uses the answer that the first one got: it asks nothing
run_tests 'ClipboardPortalSessionTest.*' 'ClipboardWaylandSessionTest.*' 'ClipboardPortalCaptureSessionTest.*'
