#!/usr/bin/env bash
# Streams between Windows and a Linux in WSL on one GitHub runner, in both directions, with e2e-cross-os.mjs. In Git Bash:
#   tooling/cross-os.sh <folder of our Windows host> <folder of our Windows client> <our host's .deb> <our client's AppImage>
# Only on a machine to throw away: it adds firewall rules and a WSL distribution, and uses the clipboard and the screen.
set -euo pipefail
host=$1 client=$2 deb=$3 appimage=$4
cd "$(dirname "$0")/.."
export WSL_UTF8=1
# Linux paths stay as they are, in arguments and in variables
export MSYS_NO_PATHCONV=1 MSYS2_ENV_CONV_EXCL='*'

curl -fsSL --retry 3 -o rootfs.tar.gz https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/ubuntu-base-24.04.5-base-amd64.tar.gz
echo "e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86 *rootfs.tar.gz" | sha256sum -c
printf '[wsl2]\nguiApplications=false\n' > "$USERPROFILE/.wslconfig" # no second desktop inside Linux
wsl --import cross-os 'C:\cross-os' rootfs.tar.gz
wsl --set-default cross-os
# After the host's package: what its desktop and discovery need, then what the AppImage expects of any desktop
wsl --exec bash -euo pipefail -s "$deb" "$appimage" <<'LINUX'
useradd -m tester
printf '[user]\ndefault=tester\n' > /etc/wsl.conf
apt-get -o Acquire::Retries=3 update -q > /dev/null
DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=3 install -y -q --no-install-recommends "./$1" \
  sway swaybg foot wl-clipboard avahi-daemon libavahi-client3 dbus iproute2 iptables procps \
  xvfb openbox xclip fonts-dejavu-core libasound2t64 libegl1 libfontconfig1 libgl1 libgl1-mesa-dri libice6 libopengl0 \
  libpulse0 libsm6 libva-drm2 libva-x11-2 libvdpau1 libwayland-cursor0 libwayland-egl1 libxcb-cursor0 libxcb-icccm4 \
  libxcb-image0 libxcb-keysyms1 libxcb-randr0 libxcb-render-util0 libxcb-shape0 libxcb-xkb1 libxcursor1 libxfixes3 libxi6 \
  libxinerama1 libxkbcommon-x11-0 libxrandr2 libxss1 > /dev/null
install -m 755 "$2" /opt/client.AppImage
cd /opt
./client.AppImage --appimage-extract > /dev/null
chmod -R a+rX squashfs-root
LINUX
wsl --terminate cross-os # the next command starts it with the new user

# As the installers do
"$host/scripts/add-firewall-rule.bat"
netsh advfirewall firewall add rule name=client dir=in action=allow program="$(cygpath -w "$(realpath "$client/Moonlight.exe")")"
# Without the default route Windows is a neighbor on the local network, not the router that the internet comes through
wsl -u root --exec sh -ec 'mkdir -p /run/dbus; mkdir -pm 1777 /tmp/.X11-unix; dbus-daemon --system --fork; avahi-daemon -D; ip route del default'

echo '== host on Linux, client on Windows'
cat > sway.conf <<'SWAY'
output HEADLESS-1 mode --custom 1280x720@60Hz bg #2060c0 solid_color
exec foot -e sh -c 'while sleep 0.02; do date +%N; done'
SWAY
(
  export WAYLAND_DISPLAY=wayland-1 XDG_SESSION_TYPE=wayland XDG_RUNTIME_DIR=/tmp/session
  export WSLENV=WAYLAND_DISPLAY:XDG_SESSION_TYPE:XDG_RUNTIME_DIR
  wsl --exec mkdir -m 700 /tmp/session
  wsl --exec env WLR_BACKENDS=headless WLR_RENDERER=pixman sway -c sway.conf > sway.log 2>&1 &
  timeout 30 wsl --exec sh -c 'until [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]; do sleep 0.2; done'
  node tooling/e2e-cross-os.mjs --wsl host --host /usr/bin/sunshine --client "$client/Moonlight.exe"
  wsl --exec pkill sway
)

echo '== host on Windows, client on Linux'
export DISPLAY=:9 WSLENV=DISPLAY
wsl --exec Xvfb :9 -noreset -screen 0 1280x720x24 > /dev/null 2>&1 &
powershell -ExecutionPolicy Bypass -File tooling/motion.ps1 "$(cat /proc/$$/winpid)" &
timeout 30 wsl --exec sh -c 'until [ -S /tmp/.X11-unix/X9 ]; do sleep 0.2; done'
wsl --exec openbox > /dev/null 2>&1 &
node tooling/e2e-cross-os.mjs --wsl client --host "$host/sunshine.exe" --client /opt/squashfs-root/AppRun
# For what the job does next: the speed test without Linux beside it, and the installer's test, which expects no rule
wsl --shutdown
"$host/scripts/delete-firewall-rule.bat"
