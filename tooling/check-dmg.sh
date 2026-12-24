#!/bin/bash
# Checks that the app inside a .dmg has a valid signature and starts: Apple Silicon kills unsigned code.
# Usage: check-dmg.sh <file.dmg> <app name>
#        check-dmg.sh <file.dmg>             the combined app of packaging/macos, whose name and ids brand.json holds
set -euo pipefail
fail() {
  echo "check-dmg: $1" >&2
  exit 1
}
info() { plutil -extract "$2" raw -o - "$1/Contents/Info.plist"; }

# check_app <app>: signature, start, and that nothing is linked from outside the app and the system
check_app() {
  local binary file outside
  binary="$1/Contents/MacOS/$(info "$1" CFBundleExecutable)"
  codesign --display --verbose=2 --entitlements - "$1"
  codesign --verify --deep --strict --verbose=2 "$1"
  "$binary" --version
  [ -z "$combined" ] || while IFS= read -r -d '' file; do
    file -b "$file" | grep -q '^Mach-O' || continue
    # A library's own name, which otool lists too, loads nothing
    outside=$(otool -arch all -l "$file" | awk '$1 == "cmd" { cmd = $2 }
      cmd ~ /^LC_(LOAD|REEXPORT|LAZY_LOAD|LOAD_WEAK|LOAD_UPWARD)_?DYLIB$/ && $1 == "name" || cmd == "LC_RPATH" && $1 == "path" { print $2 }' |
      grep -vE '^(@(rpath|loader_path|executable_path)(/|$)|/usr/lib/|/System/Library/)' || true)
    [ -z "$outside" ] || fail "$file is linked to: $outside"
  done < <(find "$1/Contents" -type f -print0)
}

# check_brand <app> <name> <id> <architecture...>
check_brand() {
  local app=$1 binary
  [ "$(info "$app" CFBundleName)" = "$2" ] || fail "wrong name in $app"
  [ "$(info "$app" CFBundleDisplayName)" = "$2" ] || fail "wrong display name in $app"
  [ "$(info "$app" CFBundleIdentifier)" = "$3" ] || fail "wrong id in $app"
  codesign --display --verbose=2 "$app" 2>&1 | grep -xF "Identifier=$3" > /dev/null || fail "signed with another id: $app"
  binary="$app/Contents/MacOS/$(info "$app" CFBundleExecutable)"
  lipo "$binary" -verify_arch "${@:4}" || fail "$app is not for ${*:4}: $(lipo -archs "$binary")"
  [ -f "$app/Contents/Resources/$(info "$app" CFBundleIconFile)" ] || fail "no icon in $app"
  # The program's file keeps its upstream name; everything the user sees has ours
  plutil -convert xml1 -o - "$app/Contents/Info.plist" | sed "s|<string>$(info "$app" CFBundleExecutable)</string>||" |
    grep -iE 'sunshine|moonlight|lizardbyte' && fail "a stock name is left in $app"
  return 0
}

mount=$(mktemp -d)
hdiutil attach "$1" -readonly -nobrowse -mountpoint "$mount"
trap 'hdiutil detach "$mount" -force' EXIT
combined=
if [ $# -gt 1 ]; then
  check_app "$mount/$2.app"
  exit
fi

combined=yes
brand=$(dirname "$0")/../packaging/brand.json
name=$(plutil -extract name raw -o - "$brand")
id=$(plutil -extract id raw -o - "$brand")
app="$mount/$name.app"
host="$app/Contents/Library/LoginItems/$name Host.app"
check_brand "$app" "$name" "$id" x86_64 arm64
check_brand "$host" "$name Host" "$id.host" arm64
# Invitation links open the app, once they have a page
scheme=
[ -z "$(plutil -extract invitePage raw -o - "$brand")" ] || scheme=$(plutil -extract scheme raw -o - "$brand")
links=$(info "$app" CFBundleURLTypes.0.CFBundleURLSchemes.0 2> /dev/null) || links= # plutil writes that it found nothing to the output
[ "$links" = "$scheme" ] || fail "wrong links open the app"
check_app "$app"
check_app "$host"
codesign --display --verbose=2 "$host" 2>&1 | grep 'flags=.*runtime' > /dev/null || fail "the host lacks the hardened runtime"
codesign --display --entitlements - --xml "$host" 2> /dev/null | grep com.apple.security.device.audio-input > /dev/null || fail "the host lost its entitlement"
[ "$(ls "$app/Contents/Library/LoginItems")" = "$name Host.app" ] || fail "more than one login item"
