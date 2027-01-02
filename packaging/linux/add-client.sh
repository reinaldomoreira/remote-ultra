#!/usr/bin/env bash
# Adds the client, the unpacked AppImage under /opt/<slug>, and our menu entry to the files of an installed host.
#   packaging/linux/add-client.sh <root folder that holds the host's usr> <client.AppImage, or our .deb>
# The same for each distribution, so that nothing of upstream's packaging is edited. Needs jq, and bsdtar for a .deb.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(realpath "$1") client=$(realpath "$2")
brand() { jq -er ".$1" "$here/../brand.json"; }
name=$(brand name)
slug=$(brand slug)
id=$(brand id)
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
share=$root/usr/share

# One app, one entry: the host's own stays, hidden. Its store page describes stock Sunshine
sed -i '/^\[Desktop Entry\]/a NoDisplay=true' "$share/applications/dev.lizardbyte.app.Sunshine.desktop"
rm "${share:?}/metainfo/dev.lizardbyte.app.Sunshine.metainfo.xml"
rmdir "$share/metainfo"

mkdir -p "$root/opt"
if [[ $client == *.deb ]]; then
  bsdtar -xOf "$client" 'data.tar*' | bsdtar -xf - -C "$work"
  mv "$work/opt/$slug" "$root/opt/$slug"
else
  install -m 755 "$client" "$work/client"
  (cd "$work" && ./client --appimage-extract > /dev/null)
  mv "$work/squashfs-root" "$root/opt/$slug"
fi
chmod -R u+rwX,go+rX,go-w "$root/opt"
# Not a link: AppRun looks for its files beside the path it was called by
printf '#!/bin/sh\nexec "/opt/%s/AppRun" "$@"\n' "$slug" > "$root/usr/bin/$slug"
chmod 755 "$root/usr/bin/$slug"
install -Dm 644 "$here/icon.svg" "$share/icons/hicolor/scalable/apps/$id.svg"
sed -e "s|@name@|$name|" -e "s|@slug@|$slug|" -e "s|@id@|$id|" "$here/app.desktop" > "$share/applications/$id.desktop"
if [ -n "$(brand invitePage)" ]; then
  sed -e "s|@name@|$name|" -e "s|@slug@|$slug|" -e "s|@id@|$id|" -e "s|@scheme@|$(brand scheme)|" "$here/invite.desktop" \
    > "$share/applications/$id.invite.desktop"
fi
