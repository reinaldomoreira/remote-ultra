#!/usr/bin/env bash
# Builds our package for another distribution than Ubuntu, host included, in a throwaway container of it (Docker needed).
#   packaging/linux/build-other.sh <fedora|arch> <our .deb> <version> <output folder>
# The client comes out of the .deb. Takes tens of minutes. Also writes the same package as version 0.0.1 to
# <output folder>/older, for test-other.sh.
# Arch builds what git has: commit first, and run it from an ordinary clone, as a worktree's .git points out of the container.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)

if [ "$1" != inside ]; then
  mkdir -p "$4/older"
  docker run --rm -v "$here/../..:/source:ro" -v "$(realpath "$2"):/client.deb:ro" -v "$(realpath "$4"):/out" \
    "$("$here/image.sh" "$1")" bash /source/packaging/linux/build-other.sh inside "$1" "$3" "$(git -C "$here" rev-parse HEAD)"
  exit
fi

version=$3 commit=$4
case $2 in
  fedora)
    cp -a /source /build
    cd /build/sunshine
    export BRANCH=release BUILD_VERSION="${version/\~/-}" COMMIT="$commit"
    dnf -yq install bsdtar cpio jq
    ./scripts/linux_build.sh --sudo-off --step=all
    for package in "0.0.1 /out/older" "$version /out"; do
      read -r number folder <<< "$package"
      ../packaging/linux/build-rpm.sh build/cpack_artifacts/*.rpm /client.deb "$number" "$folder"
    done
    ;;
  arch)
    pacman -Sy --noconfirm archlinux-keyring # the image's keys may be older than the packages
    pacman -Su --noconfirm --needed cuda git jq sudo
    useradd -m builder # makepkg refuses root
    echo 'builder ALL=(ALL) NOPASSWD: ALL' > /etc/sudoers.d/builder
    git config --system --add safe.directory '*'
    chown builder: /out /out/older
    runuser -u builder -- bash -l /source/packaging/linux/build-arch.sh file:///source "$commit" /client.deb "$version" /out
    ;;
esac
