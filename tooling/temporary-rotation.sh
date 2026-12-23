#!/usr/bin/env bash
# TEMPORARY
set -uo pipefail
uname -r
sudo apt-get update > /dev/null
sudo apt-get install -y "linux-modules-extra-$(uname -r)" > /dev/null || true
sudo apt-get install -y sway swaybg seatd wev ffmpeg libgl1-mesa-dri libegl-mesa0 libgbm1 libgles2 > /dev/null
sudo modprobe vkms enable_cursor=1 || { find "/lib/modules/$(uname -r)" -name '*vkms*'; echo "no vkms"; }
sleep 1
card=
for c in /sys/class/drm/card?; do
  echo "$c $(readlink -f "$c") $(cat "$c"/device/uevent 2> /dev/null | tr '\n' ' ')"
  case "$(readlink -f "$c")" in *vkms*) card=/dev/dri/${c##*/} ;; esac
done
monitor=$(basename "$(echo "/sys/class/drm/${card##*/}"-Virtual-*)")
monitor=${monitor#*-}
echo "vkms card: $card $monitor"
export XDG_RUNTIME_DIR="$RUNNER_TEMP/session"
mkdir -m 700 "$XDG_RUNTIME_DIR"
sudo chmod 666 /dev/uinput
sudo chmod a+rw /dev/dri/*
sudo env SEATD_VTBOUND=0 seatd -u "$USER" > seatd.log 2>&1 &
timeout 30 sh -c 'until [ -S /run/seatd.sock ]; do sleep 0.2; done'
export LIBSEAT_BACKEND=seatd WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman
export WAYLAND_DISPLAY=wayland-1 XDG_SESSION_TYPE=wayland
root=$PWD
export TEST_LIBS="$root/bundle/libs"
echo 'for_window [app_id="wev"] border none, fullscreen enable' > common.conf
proof() { # <kms|wlr> <output> <what>
  echo "===== $*"
  mkdir -p "$root/work-$1"
  (cd "$root/work-$1" && sudo -E timeout 500 node "$root/tooling/temporary-rotation.mjs" "$root/bundle/tests/build/tests/test_sunshine" "$@") || tail -n 30 "$root/sway.log"
}
{ cat common.conf; echo 'output HEADLESS-1 mode --custom 1280x720@60Hz position 0 0'; } > headless.conf
export RESTART="pkill -x sway; sleep 1; cd $root; sudo -u $USER -E env WLR_BACKENDS=headless,libinput sway -c headless.conf > sway.log 2>&1 & sleep 4"
WLR_BACKENDS=headless,libinput sway -c headless.conf > sway.log 2>&1 &
sleep 4
proof wlr HEADLESS-1 rotate
proof wlr HEADLESS-1 restart
sudo pkill -x sway
sleep 2
if [ -n "$card" ]; then
  { cat common.conf; echo 'output '"$monitor"' mode --custom 1280x720@60Hz position 0 0'; } > kms.conf
  WLR_BACKENDS=drm,headless,libinput WLR_DRM_DEVICES=$card sway -c kms.conf > sway.log 2>&1 &
  sleep 4
  SWAYSOCK=$(ls -t "$XDG_RUNTIME_DIR"/sway-ipc.* | head -1) swaymsg -p -t get_outputs | grep -v @ || tail -n 60 sway.log
  export RESTART="pkill -x sway; sleep 1; cd $root; sudo -u $USER -E env WLR_BACKENDS=drm,headless,libinput WLR_DRM_DEVICES=$card sway -c kms.conf > sway.log 2>&1 & sleep 4"
  proof kms $monitor rotate
  proof kms $monitor restart
fi
