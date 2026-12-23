#!/bin/bash
# TEMPORARY: the real app updates itself on a runner
set -uo pipefail
repo=$PWD; out=$RUNNER_TEMP/e2e; mkdir -p "$out/shots"; cd "$out"
export PATH="$(brew --prefix coreutils)/libexec/gnubin:$(brew --prefix openssl@3)/bin:$PATH"
name="Remote Ultra"; id=io.github.reinaldomoreira.remoteultra; app="/Applications/$name.app"
shot() { screencapture -x "$out/shots/$1.png" || true; }
info() { plutil -extract "$2" raw -o - "$1/Contents/Info.plist"; }
echo "== system"; sw_vers; csrutil status; spctl --status || true

tcc="/Library/Application Support/com.apple.TCC/TCC.db"
openssl req -x509 -newkey rsa:2048 -nodes -keyout k.pem -out c.pem -days 30 -subj "/CN=ru-test" -addext "extendedKeyUsage=critical,codeSigning" -addext "keyUsage=critical,digitalSignature" 2> /dev/null
openssl pkcs12 -export -legacy -inkey k.pem -in c.pem -out c.p12 -passout pass:x
kc="$PWD/t.keychain-db"; security create-keychain -p x "$kc"; security unlock-keychain -p x "$kc"
security list-keychains -d user -s "$kc" login.keychain
security import c.p12 -k "$kc" -P x -A; security set-key-partition-list -S apple-tool:,apple: -s -k x "$kc" > /dev/null
sudo security add-trusted-cert -d -r trustRoot -p codeSign -k /Library/Keychains/System.keychain c.pem
security find-identity -v -p codesigning
grant() { # <app> <id>
  codesign -d -r- "$1" 2>&1 | grep '=>' | sed 's/^#* *designated => //' | tee req.txt
  csreq -r- -b req.bin < req.txt; hex=$(xxd -p req.bin | tr -d '\n')
  for s in kTCCServiceScreenCapture kTCCServiceAccessibility kTCCServicePostEvent; do
    sudo sqlite3 "$tcc" "INSERT OR REPLACE INTO access (service,client,client_type,auth_value,auth_reason,auth_version,csreq,indirect_object_identifier,flags) VALUES('$s','$2',0,2,4,1,X'$hex','UNUSED',0);"
  done
  sudo pkill tccd; sleep 2
}
echo "== build the two versions"
clang++ -std=c++17 -mmacosx-version-min=13.0 -I"$repo/moonlight-qt/app/remote_ultra" -x objective-c++ - -x objective-c++ "$repo/moonlight-qt/app/remote_ultra/hosttoggle_macos.mm" \
  -framework AppKit -framework ServiceManagement -framework Security -o toggle <<'C'
#include "hosttoggle.h"
#include <cstdio>
#include <cstring>
int main(int, char **v) { if (!strcmp(v[1], "on")) HostToggle::turnOn(); if (!strcmp(v[1], "off")) HostToggle::turnOff();
  const char *s[] = {"Unavailable", "Off", "On", "NeedsApproval"}; printf("%s running-current=%d\n", s[(int)HostToggle::state()], HostToggle::isRunning()); }
C
mkdir host; tar -xf "$repo/built-host/host.tar" -C host
site=ours/releases/download/v0.0.2; feed=ours/releases/latest/download; mkdir -p "$site" "$feed"
ditto "$repo/moonlight-qt/build/build-Release/app/Moonlight.app" v2/Moonlight.app
ditto v2/Moonlight.app v1/Moonlight.app
for v in 1 2; do
  cp toggle "v$v/Moonlight.app/Contents/MacOS/toggle"
  plutil -replace CFBundleShortVersionString -string 0.0.$v v$v/Moonlight.app/Contents/Info.plist
  plutil -replace CFBundleVersion -string 0.0.$v v$v/Moonlight.app/Contents/Info.plist
  # another build of the host has another signature, too
  plutil -replace CFBundleVersion -string 0.0.$v host/Sunshine.app/Contents/Info.plist
  time SIGNING_IDENTITY=ru-test "$repo/packaging/macos/build-dmg.sh" v$v/Moonlight.app host/Sunshine.app v$v.dmg > build$v.log 2>&1 || tail -20 build$v.log
done
echo "== a certificate without a team, with and without the check of libraries"
sed "s/^ *plutil -insert 'com.*/:/" "$repo/packaging/macos/build-dmg.sh" > "$repo/packaging/macos/tmp-old.sh"
SIGNING_IDENTITY=ru-test bash "$repo/packaging/macos/tmp-old.sh" v1/Moonlight.app host/Sunshine.app old.dmg > buildold.log 2>&1 || tail -20 buildold.log
for image in old v1; do
  hdiutil attach $image.dmg -readonly -nobrowse -mountpoint "$out/mnt" > /dev/null; rm -rf "$image-app"; ditto "mnt/$name.app" "$image-app/$name.app"; hdiutil detach mnt > /dev/null
  for bundle in "$image-app/$name.app" "$image-app/$name.app/Contents/Library/LoginItems/$name Host.app"; do
    codesign -d --verbose=2 --entitlements - "$bundle" 2>&1 | grep -E "Identifier|flags|Authority|Key"
    "$bundle/Contents/MacOS/$(info "$bundle" CFBundleExecutable)" --version 2>&1 | head -12; echo "$image $(basename "$bundle"): exit ${PIPESTATUS[0]}"
  done
done
control="old-app/$name.app/Contents/Library/LoginItems/$name Host.app"
codesign --force --options runtime --sign - --entitlements "$repo/sunshine/src_assets/macos/entitlements.plist" "$control"
"$control/Contents/MacOS/$(info "$control" CFBundleExecutable)" --version > /dev/null 2>&1; echo "control, ad hoc with the check of libraries: exit $?"

dmg=$site/remote-ultra-0.0.2-macos.dmg; cp v2.dmg "$dmg"
(cd "$repo" && echo 0.0.2 > moonlight-qt/app/version.txt && UPDATE_KEY="$(cat "$RUNNER_TEMP/test-key.pem")" packaging/sign-update.sh "$out/$dmg")
mv "$site"/update-macos.json* "$feed/"; cat "$feed/update-macos.json"
cat > server.js <<'C'
const fs = require("fs"); require("http").createServer((q, a) => { console.log(q.url);
  const f = "." + q.url; if (!fs.existsSync(f) || fs.statSync(f).isDirectory()) { a.statusCode = 404; return a.end(); }
  a.setHeader("Content-Length", fs.statSync(f).size); fs.createReadStream(f).pipe(a); }).listen(8098, "127.0.0.1");
C
node server.js > server.log 2>&1 &

time curl -s --retry 60 --retry-delay 1 --retry-connrefused http://127.0.0.1:8098/ | wc -l
hdiutil attach v1.dmg -readonly -nobrowse -mountpoint "$out/mnt" > /dev/null; ditto "mnt/$name.app" "$app"; hdiutil detach mnt > /dev/null
allow() { for i in 1 2 3 4 5 6; do osascript -e 'tell application "System Events" to tell process "UserNotificationCenter" to click button "Allow" of window 1' 2>&1 | tail -1; sleep 1; done; }
rows() { sudo sqlite3 "$tcc" "select service,client,auth_value from access where client like '$id%'"; }
turn_on() { echo "host: $("$app/Contents/MacOS/toggle" on)"; for i in $(seq 60); do curl -ks --max-time 2 https://127.0.0.1:47990 -o /dev/null && break; sleep 1; done; sleep 5; }
state() { echo "$1: no screen permission $(grep -c 'No screen capture permission' ~/.config/sunshine/sunshine.log), log from $(head -1 ~/.config/sunshine/sunshine.log | cut -c1-25)"; }
asked() { sudo log show --last 2m --info --debug --predicate 'subsystem == "com.apple.TCC" AND eventMessage CONTAINS "remoteultra"' 2> /dev/null | grep -E "ATTRIBUTION|SUBJECT|service=|kTCCService(Screen|Post|Access)" | cut -c1-900 | sort -u -k 6 | tail -${1:-14}; }
turn_on; allow; shot 0-asked; state "never allowed"; rows; asked 25
echo "== allowed for the host only"; grant "$app/Contents/Library/LoginItems/$name Host.app" "$id.host"
"$app/Contents/MacOS/toggle" off; sleep 3; turn_on; state "host allowed"; rows
echo "== allowed for the app that holds it"; grant "$app" "$id"
"$app/Contents/MacOS/toggle" off; sleep 3; turn_on; state "app allowed"; rows
hostpid() { launchctl print "gui/$(id -u)/$id.host" 2> /dev/null | awk '$1 == "pid" { print $3; exit }'; }
oldhost=$(hostpid); echo "old host: $oldhost"
curl -s --max-time 10 -w '\nserverinfo %{http_code} in %{time_total} s\n' http://127.0.0.1:47989/serverinfo | tail -c 300
grep -i "permission\|screen" ~/.config/sunshine/sunshine.log | tail -5
shot 0-host
key() { osascript -e "tell application \"$name\" to activate" -e 'delay 1' -e "tell application \"System Events\" to key code $1"; }

echo "== macOS refuses the exchange"
open --stderr "$out/app1.log" "$app"; sleep 15; allow; sleep 5; shot 1-offer; chflags uchg "$app"; key 36; sleep 40; shot 2-refused
chflags nouchg "$app"; echo "version: $(info "$app" CFBundleShortVersionString)"; grep -hi "update" "/tmp/$name"-*.log | tail
ls "$TMPDIR/TemporaryItems"; mount | grep NSIRD
osascript -e "tell application \"$name\" to quit"; sleep 5; pkill -f "MacOS/Moonlight"; sleep 2

echo "== the right one"
domain="$id.$name"; defaults delete "$domain" lastupdatecheck; killall cfprefsd; sleep 1
open --stderr "$out/app2.log" "$app"; sleep 20; oldclient=$(pgrep -f "$app/Contents/MacOS/Moonlight"); shot 4-offer; key 36
for i in $(seq 60); do sleep 0.5; [ $((i % 4)) = 0 ] && shot "5-$i"; done
sleep 20; shot 6-after
echo "version: $(info "$app" CFBundleShortVersionString)"
echo "client: $oldclient -> $(pgrep -f "$app/Contents/MacOS/Moonlight")"
echo "host: $oldhost -> $(hostpid); $("$app/Contents/MacOS/toggle" state)"
xattr -l "$app"; codesign --verify --deep --strict "$app" && echo valid; spctl -a -vv "$app"
ls -la "$TMPDIR" "$TMPDIR/TemporaryItems" 2> /dev/null | head -40; mount | grep -i "remote\|image"
ls -la "$HOME/Library/Application Support/$name/$name/updates"
grep -i "permission\|screen" ~/.config/sunshine/sunshine.log | tail -8
cat server.log; grep -hi "update" "/tmp/$name"-*.log | tail
state "after the update"
log show --last 5m --predicate 'process == "tccd" AND eventMessage CONTAINS "AppBundles"' 2> /dev/null | tail -8
sudo sqlite3 "$tcc" "select service,client,auth_value from access where client like '$id%'"
[ "$(info "$app" CFBundleShortVersionString)" = 0.0.2 ]
