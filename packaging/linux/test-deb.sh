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
step() { echo "== $*"; }
fail() {
  echo "FAIL: $*"
  exit 1
}
apt() {
  apt-get -yq "$@" > /tmp/apt.log 2>&1 || {
    tail -n 40 /tmp/apt.log
    fail "apt-get $*"
  }
}
apt update
apt install apt-utils curl desktop-file-utils gnupg jq openssl procps
slug=$(jq -r .slug /packaging/brand.json)
id=$(jq -r .id /packaging/brand.json)
name=$(jq -r .name /packaging/brand.json)
useradd -m tester
as_tester() { runuser -u tester -- env HOME=/home/tester "$@"; }
installed() { dpkg-query -W -f '${db:Status-Status} ${Version}' "$1" 2> /dev/null || true; }
expect_version() {
  local version
  version=$(dpkg-deb -f "$1" Version)
  [ "$(installed "$slug")" = "installed $version" ] || fail "expected version $version, not $(installed "$slug")"
}

config=/home/tester/.config/sunshine
stock_client="/home/tester/.config/Moonlight Game Streaming Project"
client="/home/tester/.config/$name/$name.conf"
# The installed host starts with the tester's folder, and still knows the login, the setting and the device
check_host() {
  local answer='' host=''
  for _ in $(seq 150); do
    if ! kill -0 "$host" 2> /dev/null; then
      # Stock Sunshine crashes in about 4% of its starts without a display. Started again, as its service does
      [ -z "$host" ] || [ "${1:-}" = stock ] || {
        tail -n 40 /tmp/host.log
        fail 'the host stopped at its start'
      }
      as_tester sunshine > /tmp/host.log 2>&1 &
      host=$!
    fi
    answer=$(curl -sfku e2e:e2e https://127.0.0.1:47990/api/clients/list) && break
    sleep 0.2
  done
  jq -e '.named_certs[] | select(.name == "Paired phone")' <<< "$answer" > /dev/null || {
    tail -n 40 /tmp/host.log
    fail "the host lost its login or its paired device: $answer"
  }
  curl -sku e2e:e2e https://127.0.0.1:47990/api/config | jq -e '.sunshine_name == "Before"' > /dev/null || fail 'the host lost its settings'
  pkill -x sunshine
  wait || true
}

step 'stock Sunshine, with a setting, a login and a paired device'
apt install /debs/stock.deb
as_tester mkdir -p "$config" "$stock_client"
echo 'sunshine_name = Before' > "$config/sunshine.conf"
printf '[General]\nwidth=1234\n' > "$stock_client/Moonlight.conf"
chown -R tester: /home/tester/.config
as_tester sunshine --creds e2e e2e > /dev/null
openssl req -x509 -newkey rsa:2048 -nodes -keyout /dev/null -subj '/CN=NVIDIA GameStream Client' -days 30 -out /tmp/phone.pem 2> /dev/null
jq --rawfile cert /tmp/phone.pem \
  '.root.uniqueid = "11111111-2222-3333-4444-555555555555" | .root.named_devices = [{name: "Paired phone", cert: $cert, uuid: "66666666-7777-8888-9999-000000000000"}]' \
  "$config/sunshine_state.json" > /tmp/state.json
cat /tmp/state.json > "$config/sunshine_state.json"
check_host stock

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
check_host

step 'upgrade'
publish /debs/newer.deb
apt update
apt upgrade
expect_version /debs/newer.deb
check_host

step 'the client has every library it needs'
missing=$(find "/opt/$slug" -type f \( -name '*.so*' -o -perm -100 \) -exec ldd {} + 2> /dev/null | grep 'not found' | sort -u || true)
[ -z "$missing" ] || fail "$missing"
apt install xvfb # only now: it brings libraries the check above must miss if ours are forgotten
as_tester xvfb-run -a "$slug" --version

step "the client takes over stock Moonlight's settings, once"
start_client() { # no host answers: it reads its settings, gives up and ends
  as_tester timeout 60 xvfb-run -a "$slug" list 127.0.0.1 > /tmp/client.log 2>&1 || true
  grep -q 'Failed to connect to 127.0.0.1' /tmp/client.log || {
    tail -n 40 /tmp/client.log
    fail 'the client did not start'
  }
}
expect_width() {
  grep -qx "width=$1" "$client" || {
    tail -n 40 /tmp/client.log
    fail "$2: $(grep width "$client" || true)"
  }
}
start_client
expect_width 1234 'the client did not take over the settings'
sed -i 's/^width=.*/width=1111/' "$client"
sed -i 's/^width=.*/width=4321/' "$stock_client/Moonlight.conf"
start_client
expect_width 1111 'the client took over the settings again'
grep -qx width=4321 "$stock_client/Moonlight.conf" || fail "the client changed stock Moonlight's settings"
desktop-file-validate "/usr/share/applications/$id.desktop"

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
for left in "/opt/$slug" "/usr/bin/$slug" /usr/bin/sunshine "/usr/share/applications/$id.desktop"; do
  [ ! -e "$left" ] || fail "$left is left"
done
grep -q Before "$config/sunshine.conf" || fail 'the settings of the host are gone'
grep -q 'Paired phone' "$config/sunshine_state.json" || fail 'the paired devices are gone'
[ -f "$client" ] || fail 'the settings of the client are gone'
[ -f "$stock_client/Moonlight.conf" ] || fail "stock Moonlight's settings are gone"
echo PASS
