#!/usr/bin/env bash
# Writes the signed feed of the Windows client's updater beside the installer. The client reads it in updatefeed.cpp.
#   UPDATE_KEY=<Ed25519 private key, PEM> packaging/sign-update.sh <installer under its public name> [updates.json]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
installer=$1
updates=${2:-$here/updates.json}
version=$(cat "$here/../moonlight-qt/app/version.txt")
feed=$(dirname "$installer")/$(basename "$(jq -er .feed "$updates")")
private=$(mktemp -d)
trap 'rm -rf "${private:?}"' EXIT

printf '%s\n' "$UPDATE_KEY" > "$private/key"
public=$(openssl pkey -in "$private/key" -pubout -outform DER | tail -c 32 | base64)
jq -e --arg key "$public" '.publicKeys | index($key)' "$updates" > /dev/null || {
  echo "UPDATE_KEY does not belong to a key in $updates: no installed client would accept the update." >&2
  exit 1
}
jq --arg version "$version" --arg file "$(basename "$installer")" --argjson size "$(stat -c %s "$installer")" \
  --arg sha256 "$(sha256sum < "$installer" | cut -d ' ' -f 1)" \
  '{format: 1, product: .id, system: "windows-x64", version: $version, url: "\(.homepage)/releases/download/v\($version)/\($file)",
    size: $size, sha256: $sha256}' "$here/brand.json" > "$feed"
openssl pkeyutl -sign -rawin -inkey "$private/key" -in "$feed" -out "$feed.sig"
