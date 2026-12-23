#!/bin/bash
# Installs the combined app and turns its host on and off through the client's own code, in place of its window.
# It changes this Mac's login items, /Applications and the host's settings: only for a machine that is thrown away.
#   packaging/macos/test-host-toggle.sh <file.dmg>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
name=$(plutil -extract name raw -o - "$here/../brand.json")
host_id=$(plutil -extract id raw -o - "$here/../brand.json").host
app="/Applications/$name.app"
host="$app/Contents/Library/LoginItems/$name Host.app"
client="$app/Contents/MacOS/Moonlight"
log="$HOME/.config/sunshine/sunshine.log"
work=$(mktemp -d)
mount="$work/image"

fail() {
  echo "FAILED: $1" >&2
  launchctl print "gui/$(id -u)/$host_id" >&2 || true
  tail -n 40 "$log" >&2 || true
  exit 1
}
cleanup() {
  "$client" off > /dev/null || true
  kill "${listener:-}" 2> /dev/null || true
  hdiutil detach "$mount" -force > /dev/null 2>&1 || true
  rm -rf "$app" "${work:?}"
}
[ "${RUNNER_ENVIRONMENT:-}" = github-hosted ] || { echo 'Only for a GitHub-hosted runner' >&2; exit 1; }
[ ! -e "$app" ] || { echo "$app exists already" >&2; exit 1; }
trap cleanup EXIT

cat > "$work/main.mm" <<'CPP'
#include "hosttoggle.h"
#include <cstdio>
#include <cstring>
int main(int, char **argv) {
  const bool done = !strcmp(argv[1], "on") ? HostToggle::turnOn() : !strcmp(argv[1], "off") ? HostToggle::turnOff() :
      !strcmp(argv[1], "updated") ? HostToggle::replaceOld() : true;
  const char *states[] = {"Unavailable", "Off", "On", "NeedsApproval"};
  puts(done ? states[static_cast<int>(HostToggle::state())] : "failed");
}
CPP
clang++ -std=c++17 -mmacosx-version-min=13.0 -I"$here/../../moonlight-qt/app/remote_ultra" "$work/main.mm" \
  "$here/../../moonlight-qt/app/remote_ultra/hosttoggle_macos.mm" -framework AppKit -framework ServiceManagement -framework Security -o "$work/client"
hdiutil attach "$1" -readonly -nobrowse -mountpoint "$mount" > /dev/null

# install <build number>: each has another ad-hoc signature, as two releases do
install() {
  rm -rf "$app"
  ditto "$mount/$name.app" "$app"
  cp "$work/client" "$client"
  plutil -replace CFBundleVersion -string "$1" "$app/Contents/Info.plist"
  plutil -replace CFBundleVersion -string "$1" "$host/Contents/Info.plist"
  codesign --force --sign - --preserve-metadata=entitlements,flags,runtime "$host"
  codesign --force --sign - "$app"
}
expect() { # <on|off|updated|state> <state>
  local got
  got=$("$client" "$1")
  [ "$got" = "$2" ] || fail "$1 gave $got, not $2"
}
page() { curl --insecure --silent --output /dev/null --max-time 2 https://127.0.0.1:47990; }
wait_for() { # <seconds> <command...>
  local end=$((SECONDS + $1))
  until "${@:2}"; do
    [ $SECONDS -lt $end ] || fail "no '${*:2}' within $1 s"
    sleep 1
  done
}
no_page() { ! page; }
job() { launchctl print "gui/$(id -u)/$host_id" 2> /dev/null | awk -F ' = ' -v key="$1" '{ gsub(/^[ \t]+/, "", $1) } $1 == key && !seen++ { print $2 }'; }
is() { [ "$(job "$1")" = "$2" ]; }
stopped() { ! pgrep -f "$host" > /dev/null && ! launchctl print "gui/$(id -u)/$host_id" > /dev/null 2>&1; }

echo '== off until the user turns it on'
install 1
expect state Off
no_page || fail 'something answers already'

echo '== on'
expect on On
wait_for 60 page

echo '== a host that runs is left alone'
pid=$(job pid)
expect on On
is pid "$pid" || fail 'it was started again'

echo '== quit by the user: it stays off until asked, and starts again'
kill "$pid"
wait_for 20 is state 'not running'
expect updated On
is state 'not running' || fail 'an update started it'
expect on On
wait_for 60 page

echo '== the app is replaced by a newer build while its host runs'
install 2
expect state On
expect updated On
wait_for 60 page
is 'parent bundle version' 2 || fail 'the old build still runs'

echo '== off'
expect off Off
wait_for 20 stopped
no_page || fail 'the host still answers'

echo '== it does not start beside another host, and is not started again and again'
rm -f "$log"
python3 -m http.server --bind 127.0.0.1 47990 > /dev/null 2>&1 &
listener=$!
wait_for 20 nc -z 127.0.0.1 47990
expect on On
wait_for 30 grep -q 'only one of them can' "$log"
wait_for 10 is 'last exit code' 0
sleep 12 # launchd starts a failed one again after 10 s
is runs 1 || fail 'launchd started it again'
expect off Off
echo 'The host turns on and off'
