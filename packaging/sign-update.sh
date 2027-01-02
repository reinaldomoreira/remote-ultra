#!/usr/bin/env bash
# Writes the signed feed of the client's updater beside the installer. The client reads it in updatefeed.cpp.
#   UPDATE_KEY=<Ed25519 private key, PEM> packaging/sign-update.sh <.msi or .dmg under its public name> [updates.json]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
installer=$1
updates=${2:-$here/updates.json}
version=$(cat "$here/../moonlight-qt/app/version.txt")
case $installer in
  *.msi) system=windows-x64 ;;
  *.dmg) system=macos ;;
  *) echo "No client installs $installer" >&2; exit 1 ;;
esac
feed=$(basename "$(jq -er .feed "$updates")")
feed=$(dirname "$installer")/${feed/SYSTEM/$system}
private=$(mktemp -d)
trap 'rm -rf "${private:?}"' EXIT

printf '%s\n' "$UPDATE_KEY" > "$private/key"
public=$(openssl pkey -in "$private/key" -pubout -outform DER | tail -c 32 | base64)
# Not as an argument of jq: Git Bash on Windows, where a test runs this, rewrites those that start with a slash
jq -r '.publicKeys[]' "$updates" | grep -xF -e "$public" > /dev/null || {
  echo "UPDATE_KEY does not belong to a key in $updates: no installed client would accept the update." >&2
  exit 1
}
jq --arg version "$version" --arg system "$system" --arg file "$(basename "$installer")" --argjson size "$(stat -c %s "$installer")" \
  --arg sha256 "$(sha256sum < "$installer" | cut -d ' ' -f 1)" \
  '{format: 1, product: .id, system: $system, version: $version, url: "\(.homepage)/releases/download/v\($version)/\($file)",
    size: $size, sha256: $sha256}' "$here/brand.json" > "$feed"
openssl pkeyutl -sign -rawin -inkey "$private/key" -in "$feed" -out "$feed.sig"
