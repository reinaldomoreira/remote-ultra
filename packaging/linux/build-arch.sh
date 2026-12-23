#!/usr/bin/env bash
# One Arch Linux package with host and client, and the PKGBUILD that makes it. Run it on Arch, as a user who may use sudo.
#   packaging/linux/build-arch.sh <repository> <commit> <client.AppImage> <version> <output folder>
# Also writes the same package as version 0.0.1 to <output folder>/older: a second build would take as long as the first.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repository=$1 commit=$2 client=$(realpath "$3")
version=${4/\~/pre.} # Arch's way to sort before the release
mkdir -p "$5/older"
out=$(realpath "$5")
brand() { jq -er ".$1" "$here/../brand.json"; }
slug=$(brand slug)
name=$slug-$version-client-linux-x86_64.AppImage # as packaging/release.sh calls it
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT

cp "$client" "$work/$name" # beside the PKGBUILD, so makepkg downloads nothing
cp "$here/../../sunshine/packaging/linux/Arch/sunshine.install" "$work"
sed -e "s|@publisher@|$(brand publisher)|" -e "s|@homepage@|$(brand homepage)|" -e "s|@slug@|$slug|" \
  -e "s|@version@|$version|" -e "s|@commit@|$commit|" -e "s|@client@|$name|" \
  -e "s|@client_sha256@|$(sha256sum "$client" | cut -d ' ' -f 1)|" -e '/^# build-arch.sh fills/d' "$here/PKGBUILD" > "$work/PKGBUILD"
cd "$work"
makepkg --printsrcinfo > .SRCINFO
tar -czf "$out/$slug-$version-PKGBUILD.tar.gz" --owner 0 --group 0 PKGBUILD .SRCINFO sunshine.install

export _repository=$repository
PKGDEST=$out makepkg --syncdeps --noconfirm
sed -i 's/^pkgver=.*/pkgver=0.0.1/' PKGBUILD
PKGDEST=$out/older makepkg --repackage --noconfirm
