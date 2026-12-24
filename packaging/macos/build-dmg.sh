#!/bin/bash
# Makes one .dmg with one app: the client, with the host inside as a login item that it turns on and off.
#   packaging/macos/build-dmg.sh <client.app> <host.app> <new .dmg>
# SIGNING_IDENTITY: "Developer ID Application: ..."; without it, the app is signed ad hoc.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
brand() { plutil -extract "$1" raw -o - "$here/../brand.json"; }
name=$(brand name)
id=$(brand id)
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT

app="$work/dmg/$name.app"
host="$app/Contents/Library/LoginItems/$name Host.app"
mkdir "$work/dmg"
ditto "$1" "$app"
mkdir -p "$(dirname "$host")"
ditto "$2" "$host"
ln -s /Applications "$work/dmg/Applications"

mkdir "$work/app.iconset"
for size in 16 32 128 256 512; do
  sips -s format png -z $size $size "$here/../linux/icon.svg" --out "$work/app.iconset/icon_${size}x$size.png" > /dev/null
  sips -s format png -z $((size * 2)) $((size * 2)) "$here/../linux/icon.svg" --out "$work/app.iconset/icon_${size}x$size@2x.png" > /dev/null
done
iconutil --convert icns "$work/app.iconset" --output "$work/app.icns"

# rebrand <app> <name> <id>
rebrand() {
  local plist="$1/Contents/Info.plist" key text
  plutil -replace CFBundleIdentifier -string "$3" "$plist"
  plutil -replace CFBundleName -string "$2" "$plist"
  plutil -replace CFBundleDisplayName -string "$2" "$plist"
  plutil -replace CFBundleIconFile -string app.icns "$plist"
  find "$1/Contents/Resources" -maxdepth 1 -name '*.icns' -delete
  cp "$work/app.icns" "$1/Contents/Resources/"
  # What macOS shows when it asks for a permission
  for key in $(plutil -convert json -o - "$plist" | grep -oE '"NS[A-Za-z]+UsageDescription"' | tr -d '"'); do
    text=$(plutil -extract "$key" raw -o - "$plist")
    plutil -replace "$key" -string "$(sed -E "s/Moonlight|Sunshine/$name/g" <<< "$text")" "$plist"
  done
}
rebrand "$app" "$name" "$id"
if [ -n "$(brand invitePage)" ]; then
  plutil -replace CFBundleURLTypes -json "[{\"CFBundleURLName\": \"$id\", \"CFBundleURLSchemes\": [\"$(brand scheme)\"]}]" "$app/Contents/Info.plist"
fi
rebrand "$host" "$name Host" "$id.host"
# The client starts on older systems than the host, and hides its button there
binary="$host/Contents/MacOS/$(plutil -extract CFBundleExecutable raw -o - "$host/Contents/Info.plist")"
plutil -replace LSMinimumSystemVersion -string "$(otool -l "$binary" | awk '$1 == "minos" { print $2; exit }')" "$host/Contents/Info.plist"

sign() {
  if [ -n "${SIGNING_IDENTITY:-}" ]; then
    codesign --force --options runtime --timestamp --sign "$SIGNING_IDENTITY" "$@"
  else
    codesign --force --sign - "$@"
  fi
}
# Everything inside an app, the deepest first: a signature covers those within
sign_contents() {
  find "$1/Contents" -path "$1/Contents/Library" -prune -o -type f -print0 | while IFS= read -r -d '' file; do
    file -b "$file" | grep '^Mach-O' > /dev/null || continue
    # Where the libraries were on the computer that built it; here, any program could put its own there
    otool -l "$file" | awk '$1 == "cmd" { cmd = $2 } cmd == "LC_RPATH" && $1 == "path" && $2 ~ /^\// { print $2 }' | sort -u |
      while IFS= read -r path; do install_name_tool -delete_rpath "$path" "$file"; done
    sign "$file"
  done
  find "$1/Contents/Frameworks" -depth -name '*.framework' -print0 | while IFS= read -r -d '' framework; do sign "$framework"; done
}
# Qt's database drivers: nothing uses them, and they load libraries from /usr/local, where any program may put its own
rm -rf "$app/Contents/PlugIns/sqldrivers"

xattr -cr "$app"
sign_contents "$host"
# The hardened runtime also without a certificate: without it, any program could load its code into the host and use its
# permissions to record the screen. Its check of libraries has to go then: it wants the same team on all of them, and only
# certificates from Apple name one.
cp "$here/../../sunshine/src_assets/macos/entitlements.plist" "$work/host.plist"
cp "$here/../../moonlight-qt/app/Moonlight.entitlements" "$work/app.plist"
cp /usr/bin/true "$work/team"
sign "$work/team"
if codesign --display --verbose=2 "$work/team" 2>&1 | grep '^TeamIdentifier=not set' > /dev/null; then
  for file in host app; do
    plutil -insert 'com\.apple\.security\.cs\.disable-library-validation' -bool true "$work/$file.plist"
  done
fi
sign --options runtime --entitlements "$work/host.plist" "$host"
sign_contents "$app"
sign --entitlements "$work/app.plist" "$app"

# hdiutil sometimes fails with "Resource busy": try twice
image() { hdiutil create -volname "$name" -srcfolder "$work/dmg" -format UDZO -ov "$3"; }
image "$@" || image "$@"
if [ -n "${SIGNING_IDENTITY:-}" ]; then codesign --timestamp --sign "$SIGNING_IDENTITY" "$3"; fi
