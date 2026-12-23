#!/usr/bin/env bash
# TEMPORARY
set -uo pipefail
sudo apt-get update > /dev/null
sudo apt-get install -y ffmpeg pipewire-bin libgl1-mesa-dri libegl-mesa0 libgbm1 libgles2 > /dev/null
sudo modprobe vkms
sudo chmod 666 /dev/uinput
echo 'SUBSYSTEM=="input", MODE="0666"' | sudo tee /etc/udev/rules.d/99-kde.rules
sudo udevadm control --reload
session=$RUNNER_TEMP/kde
bash tooling/temporary-kde-session.sh "$session"
TESTER=$(id -u)
export TESTER TEST_LIBS="$PWD/bundle/libs" XDG_RUNTIME_DIR=$session WAYLAND_DISPLAY=wayland-test XDG_SESSION_TYPE=wayland
export DBUS_SESSION_BUS_ADDRESS=unix:path=$session/bus KWIN_WAYLAND_NO_PERMISSION_CHECKS=1 PATH=$session/bin:$PATH LIBGL_ALWAYS_SOFTWARE=1
root=$PWD
for capture in kwin kms; do
  echo "===== $capture"
  mkdir -p "$root/kde-$capture"
  as=()
  [ $capture = kwin ] || as=(sudo -E "PATH=$PATH")
  (cd "$root/kde-$capture" && "${as[@]}" timeout 400 node "$root/tooling/temporary-kde.mjs" "$root/bundle/tests/build/tests/test_sunshine" $capture "$session") \
    || grep -v pointer "$session/kwin.log" | tail -n 40
done
echo "===== what turning a 1080p picture costs a processor"
for filter in null transpose=1; do
  for threads in 1 4; do
    echo "$filter, $threads threads: $(ffmpeg -benchmark -filter_threads $threads -f lavfi -i nullsrc=s=1920x1080:r=60,format=bgra -vf "$filter" -frames:v 1200 -f null - 2>&1 | grep -o 'bench: utime.*rtime=.*')"
  done
done
