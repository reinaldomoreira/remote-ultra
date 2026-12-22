#!/bin/bash
# Checks that the app inside a .dmg has a valid signature and starts: Apple Silicon kills unsigned code.
# Usage: check-dmg.sh <file.dmg> <app name>
set -euo pipefail
mount=$(mktemp -d)
hdiutil attach "$1" -readonly -nobrowse -mountpoint "$mount"
trap 'hdiutil detach "$mount" -force' EXIT
app=$mount/$2.app
codesign --display --verbose=2 --entitlements - "$app"
codesign --verify --deep --strict --verbose=2 "$app"
"$app/Contents/MacOS/$2" --version
