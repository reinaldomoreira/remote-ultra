#!/usr/bin/env bash
# One .deb for Ubuntu 24.04 with host and client: Sunshine's package plus the unpacked AppImage under /opt/<slug>.
#   packaging/linux/build-deb.sh <host.deb> <client.AppImage> <version> <output folder>
# Repacked instead of built by CPack, so nothing of upstream's packaging is edited. Needs dpkg-deb and jq.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
host=$(realpath "$1") client=$(realpath "$2") version=$3
mkdir -p "$4"
out=$(realpath "$4")
brand() { jq -er ".$1" "$here/../brand.json"; }
slug=$(brand slug)
publisher=$(brand publisher)
homepage=$(brand homepage)
arch=$(dpkg-deb -f "$host" Architecture)
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
root=$work/root

dpkg-deb -R "$host" "$root"
chmod 755 "$root/DEBIAN/postinst" # CPack keeps the mode of the source file, which dpkg-deb refuses
"$here/add-client.sh" "$root" "$client"

# After the host's own needs: what the AppImage leaves to the system. Recommended: what the host loads to be found on the
# network, and runs without
cat > "$root/DEBIAN/control" <<EOF
Package: $slug
Version: $version
Architecture: $arch
Maintainer: $publisher <$homepage>
Installed-Size: $(du -sk --exclude=DEBIAN "$root" | cut -f1)
Depends: $(dpkg-deb -f "$host" Depends), libasound2t64, libegl1, libfontconfig1, libfreetype6, libgl1, libopengl0, libva-wayland2, libva-x11-2
Recommends: avahi-daemon, libavahi-client3
Conflicts: sunshine
Replaces: sunshine
Section: net
Priority: optional
Homepage: $homepage
Description: Remote desktop for games and work
 Controls other computers and lets this one be controlled, with low latency.
 Based on Sunshine and Moonlight, not affiliated with them. It replaces an
 installed Sunshine and keeps its settings and paired devices.
EOF
(cd "$root" && find . -path ./DEBIAN -prune -o -type f -printf '%P\0' | sort -z | xargs -0 md5sum > DEBIAN/md5sums)
dpkg-deb --root-owner-group -b "$root" "$out/${slug}_${version}_$arch.deb"
