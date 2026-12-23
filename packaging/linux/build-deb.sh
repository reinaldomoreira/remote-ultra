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
name=$(brand name)
slug=$(brand slug)
id=$(brand id)
publisher=$(brand publisher)
homepage=$(brand homepage)
arch=$(dpkg-deb -f "$host" Architecture)
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
root=$work/root
share=$root/usr/share

dpkg-deb -R "$host" "$root"
chmod 755 "$root/DEBIAN/postinst" # CPack keeps the mode of the source file, which dpkg-deb refuses
# One app, one entry: the host's own stays, hidden. Its store page describes stock Sunshine
sed -i '/^\[Desktop Entry\]/a NoDisplay=true' "$share/applications/dev.lizardbyte.app.Sunshine.desktop"
rm "${share:?}/metainfo/dev.lizardbyte.app.Sunshine.metainfo.xml"
rmdir "$share/metainfo"

install -m 755 "$client" "$work/client"
(cd "$work" && ./client --appimage-extract > /dev/null)
mkdir -p "$root/opt"
mv "$work/squashfs-root" "$root/opt/$slug"
chmod -R u+rwX,go+rX,go-w "$root/opt"
# Not a link: AppRun looks for its files beside the path it was called by
printf '#!/bin/sh\nexec "/opt/%s/AppRun" "$@"\n' "$slug" > "$root/usr/bin/$slug"
chmod 755 "$root/usr/bin/$slug"
install -Dm 644 "$here/icon.svg" "$share/icons/hicolor/scalable/apps/$id.svg"
sed -e "s|@name@|$name|" -e "s|@slug@|$slug|" -e "s|@id@|$id|" "$here/app.desktop" > "$share/applications/$id.desktop"

# After the host's own needs: what the AppImage leaves to the system
cat > "$root/DEBIAN/control" <<EOF
Package: $slug
Version: $version
Architecture: $arch
Maintainer: $publisher <$homepage>
Installed-Size: $(du -sk --exclude=DEBIAN "$root" | cut -f1)
Depends: $(dpkg-deb -f "$host" Depends), libasound2t64, libegl1, libfontconfig1, libfreetype6, libgl1, libopengl0, libva-wayland2, libva-x11-2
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
