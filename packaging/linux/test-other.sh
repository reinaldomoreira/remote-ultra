#!/usr/bin/env bash
# Installs, upgrades and removes our package in a throwaway container of its distribution (Docker needed), coming from stock
# Sunshine, checks that settings, login and paired devices stay, and streams with the installed programs.
#   packaging/linux/test-other.sh <fedora|arch> <older package> <newer package> <stock Sunshine's package>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)

if [ "$1" != inside ]; then
  packages=$(mktemp -d)
  trap 'rm -rf "${packages:?}"' EXIT
  mkdir "$packages/older" "$packages/newer" "$packages/stock"
  cp "$2" "$packages/older"
  cp "$3" "$packages/newer"
  cp "$4" "$packages/stock"
  chmod -R a+rX "$packages"
  docker run --rm -v "$here/..:/packaging:ro" -v "$here/../../tooling:/tooling:ro" -v "$packages:/packages:ro" \
    "$("$here/image.sh" "$1")" bash /packaging/linux/test-other.sh inside "$1"
  exit
fi

system=$2
quiet() {
  "$@" > /tmp/packages.log 2>&1 || {
    tail -n 40 /tmp/packages.log
    echo "FAIL: $*"
    exit 1
  }
}
case $system in
  fedora)
    install() { quiet dnf -y install "$@"; }
    remove() { quiet dnf -y remove "$1"; }
    installed() { rpm -qa --qf '%{VERSION}\n' "$1"; } # `-q` says so when it is missing
    version_of() { rpm -qp --qf '%{VERSION}\n' "$1"; }
    remove_leftovers() { quiet dnf -y autoremove; }
    stock=Sunshine
    install curl desktop-file-utils jq openssl procps-ng util-linux
    xvfb='xorg-x11-server-Xvfb xorg-x11-xauth nodejs'
    ;;
  arch)
    # pacman asks before it replaces a package with another, and --noconfirm would answer no
    install() {
      if [ -f "$1" ]; then quiet pacman -U "$@" < <(yes); else quiet pacman -S --noconfirm --needed "$@"; fi
    }
    remove() { quiet pacman -R --noconfirm "$1"; }
    installed() { pacman -Q "$1" 2> /dev/null | sed 's/.* \(.*\)-.*/\1/'; }
    version_of() { pacman -Qp "$1" | sed 's/.* \(.*\)-.*/\1/'; }
    # What only stock Sunshine needed must not hide a need that ours forgot
    remove_leftovers() { { pacman -Qdtq || true; } | quiet xargs -r pacman -Rns --noconfirm; }
    stock=sunshine
    quiet pacman -Sy --noconfirm archlinux-keyring # the image's keys may be older than the packages
    quiet pacman -Su --noconfirm
    install desktop-file-utils jq openssl procps-ng
    xvfb='xorg-server-xvfb xorg-xauth nodejs'
    ;;
esac
# shellcheck source=packaging/linux/test-common.sh
. /packaging/linux/test-common.sh
expect_version() {
  [ "$(installed "$slug")" = "$(version_of "$1")" ] || fail "expected version $(version_of "$1"), not $(installed "$slug")"
}

step 'stock Sunshine, with a setting, a login and a paired device'
install /packages/stock/*
prepare_stock

step 'ours replaces it'
install /packages/older/*
[ -z "$(installed "$stock")" ] || fail 'stock Sunshine is still installed'
remove_leftovers
expect_version /packages/older/*
check_off
check_host
check_discovery
turn_on

step 'upgrade'
install /packages/newer/*
expect_version /packages/newer/*
check_on
check_host
[[ $(getcap /usr/bin/sunshine) == *cap_sys_admin* ]] || fail 'the host may not capture the screen without a portal'

step 'the client has every library it needs'
check_libraries

step "the client takes over stock Moonlight's settings, once"
# shellcheck disable=SC2086 # a list
install $xvfb
check_client

step 'stream with the installed programs'
# Arch's Xvfb 26.1 calls its monitor 1280x1024 whatever its screen is, and the host can't capture more than the screen
as_tester xvfb-run -a -s '-screen 0 1280x1024x24' node /tooling/e2e-stream.mjs --encoder software --decoder software \
  --host /usr/bin/sunshine --client "/usr/bin/$slug" || {
  for log in /tmp/remote-ultra-e2e-*/*.out; do
    echo "== $log"
    grep -v ': Verbose:' "$log" | tail -n 100 || true
  done
  fail 'the stream'
}

step 'remove'
remove "$slug"
check_removed
echo PASS
