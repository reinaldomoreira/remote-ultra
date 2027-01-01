#!/usr/bin/env bash
# Installs, upgrades and removes our .deb through a signed apt repository in a throwaway Ubuntu 24.04 (Docker needed),
# coming from stock Sunshine, and checks that settings, login and paired devices stay.
#   packaging/linux/test-deb.sh <older.deb> <newer.deb> <stock Sunshine.deb>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)

if [ "${1:-}" != inside ]; then
  debs=$(mktemp -d)
  trap 'rm -rf "${debs:?}"' EXIT
  cp "$1" "$debs/older.deb"
  cp "$2" "$debs/newer.deb"
  cp "$3" "$debs/stock.deb"
  chmod 755 "$debs"
  docker run --rm -v "$here/..:/packaging:ro" -v "$debs:/debs:ro" \
    ubuntu:24.04@sha256:2cdbdced2e493da98397988c0b9d4da21e8d4e4294a9bda51ee17d2df95e246a bash /packaging/linux/test-deb.sh inside
  exit
fi

export DEBIAN_FRONTEND=noninteractive
apt() {
  apt-get -yq "$@" > /tmp/apt.log 2>&1 || {
    tail -n 40 /tmp/apt.log
    echo "FAIL: apt-get $*"
    exit 1
  }
}
apt update
apt install apt-utils curl desktop-file-utils gnupg jq openssl procps
# shellcheck source=packaging/linux/test-common.sh
. /packaging/linux/test-common.sh
installed() { dpkg-query -W -f '${db:Status-Status} ${Version}' "$1" 2> /dev/null || true; }
expect_version() {
  local version
  version=$(dpkg-deb -f "$1" Version)
  [ "$(installed "$slug")" = "installed $version" ] || fail "expected version $version, not $(installed "$slug")"
}

step 'stock Sunshine, with a setting, a login and a paired device'
apt install /debs/stock.deb
prepare_stock

step 'ours replaces it, from the repository'
mkdir -m 700 /root/.gnupg
gpg --batch --quiet --passphrase '' --quick-gen-key 'Throwaway <test@example.invalid>' rsa3072 sign never
publish() { # a new folder for each release, like GitHub's
  local repo
  repo=/repo-$(dpkg-deb -f "$1" Version)
  mkdir "$repo"
  cp "$1" "$repo/$slug.deb"
  /packaging/linux/apt-repo.sh "$repo" 2> /tmp/repo.log || {
    cat /tmp/repo.log
    fail 'the repository was not made'
  }
  latest "$repo"
}
latest() {
  chmod -R a+rX "$1"
  ln -sfn "$1" /latest
}
publish /debs/older.deb
cp "/latest/$slug.asc" /etc/apt/keyrings/
echo "deb [signed-by=/etc/apt/keyrings/$slug.asc] file:/latest ./" > "/etc/apt/sources.list.d/$slug.list"
apt update
apt install "$slug"
[[ $(installed sunshine) != installed* ]] || fail 'stock Sunshine is still installed'
expect_version /debs/older.deb
check_off
check_host
check_discovery
turn_on

step 'upgrade'
publish /debs/newer.deb
apt update
apt upgrade
expect_version /debs/newer.deb
check_on
check_host

step 'the client has every library it needs'
check_libraries
apt install xvfb

step "the client takes over stock Moonlight's settings, once"
check_client

step 'a repository somebody changed is refused'
# Our repository alone, as a computer that never saw it: apt doesn't read again what it already has
trusts() {
  latest "$1"
  apt-get update -o APT::Update::Error-Mode=any -o Dir::State::lists="$(mktemp -d)" \
    -o Dir::Etc::sourcelist="/etc/apt/sources.list.d/$slug.list" -o Dir::Etc::sourceparts=- > /tmp/apt.log 2>&1
}
good=$(readlink /latest)
trusts "$good" || fail "refused the good repository: $(cat /tmp/apt.log)"
cp -r "$good" /changed-list
sed -i 's/^Size: ./&1/' /changed-list/Packages
! trusts /changed-list || fail 'accepted a changed list of packages'
cp -r "$good" /other-key
gpg --batch --quiet --passphrase '' --quick-gen-key 'Another <other@example.invalid>' rsa3072 sign never
gpg --decrypt "$good/InRelease" 2> /dev/null > /tmp/release
gpg --batch --yes -u other@example.invalid --clearsign -o /other-key/InRelease /tmp/release
! trusts /other-key || fail "accepted another key's signature"

step 'remove'
apt remove "$slug"
check_removed
echo PASS
