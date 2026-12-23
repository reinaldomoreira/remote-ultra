#!/usr/bin/env bash
# TEMPORARY. As root: test binary as $1
set -uo pipefail
modprobe vkms || { apt-get install -y "linux-modules-extra-$(uname -r)"; modprobe vkms; }
sleep 2
for c in /sys/class/drm/card*; do echo "$c $(readlink -f "$c/device/driver" 2> /dev/null) $(cat "$c/status" 2> /dev/null)"; done
cat /proc/fb
card=$(basename "$(dirname "$(ls -d /sys/devices/platform/vkms/drm/card*/card*-Virtual-* /sys/devices/faux/vkms/drm/card*/card*-Virtual-* 2> /dev/null | head -n 1)")")
name=$(basename "$(ls -d /sys/class/drm/"$card"-Virtual-* | head -n 1)"); name=${name#"$card"-}
echo "card $card, output $name"
export XDG_RUNTIME_DIR=/run/kms-trial WAYLAND_DISPLAY=wayland-1 LIBSEAT_BACKEND=seatd WLR_LIBINPUT_NO_DEVICES=1
export WLR_DRM_DEVICES=/dev/dri/$card WLR_BACKENDS=drm WLR_RENDERER=pixman
unset DISPLAY
mkdir -p -m 700 "$XDG_RUNTIME_DIR"
printf 'output %s mode 1024x768 position 300 100 bg #c06020 solid_color\n' "$name" > "$XDG_RUNTIME_DIR/config"
SEATD_VTBOUND=0 seatd > /tmp/seatd.log 2>&1 &
sleep 1
cd "$(dirname "$1")"
for old in 1 ''; do
  echo "=== $([ "$old" ] && echo 'WITHOUT THE FIX' || echo 'WITH THE FIX')"
  rm -f "$XDG_RUNTIME_DIR"/{start,wayland-*}
  (
    sway -c "$XDG_RUNTIME_DIR/config"
    until [ -e "$XDG_RUNTIME_DIR/start" ]; do sleep 0.1; done
    exec sway -c "$XDG_RUNTIME_DIR/config"
  ) > /tmp/sway.log 2>&1 &
  timeout 20 sh -c 'until [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]; do sleep 0.2; done'
  sleep 2
  REMOTE_ULTRA_NO_FIX=$old REMOTE_ULTRA_TEST_KMS=$name timeout 120 "$1" --gtest_filter='KmsSessionTest.*' 2>&1 | tail -n 150
  touch "$XDG_RUNTIME_DIR/start"; sleep 1; pkill -x sway; sleep 1
  tail -n 15 /tmp/sway.log
done
