#!/usr/bin/env bash
# Collects the installers of a CI run under their public names, signs what it has a key for and writes the checksums.
#   packaging/release.sh <folder with the installer-* artifacts> <new output folder>
# Keys, all optional: APT_GPG_KEY (armored, no passphrase); ANDROID_KEYSTORE (base64, one key) and ANDROID_KEYSTORE_PASSWORD;
#   UPDATE_KEY (Ed25519, PEM).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
in=$1
mkdir "$2"
out=$(realpath "$2")
slug=$(jq -er .slug "$here/brand.json")
version=$(cat "$here/../moonlight-qt/app/version.txt")
private=$(mktemp -d)
trap 'rm -rf "${private:?}"' EXIT

one() {
  local files
  mapfile -t files < <(compgen -G "$in/$1")
  if [ ${#files[@]} != 1 ]; then
    echo "Expected one file at $1, found: ${files[*]}" >&2
    return 1
  fi
  echo "${files[0]}"
}
take() {
  local file
  file=$(one "$1")
  cp "$file" "$out/$2"
}
take 'installer-windows/*.msi' "$slug-$version-windows-x64.msi"
take 'installer-moonlight-windows/*.exe' "$slug-$version-client-windows.exe" # for ARM64, until it has an .msi of its own
take 'installer-macos/*.dmg' "$slug-$version-macos.dmg" # on Macs too old for the host, or with Intel, it is only the client
take 'installer-linux/*.deb' "${slug}_${version}_amd64.deb"
for file in 'installer-fedora/*.rpm' 'installer-arch/*.pkg.tar.zst' 'installer-arch/*-PKGBUILD.tar.gz'; do
  cp "$(one "$file")" "$out" # their names say the distribution's version, or are the ones it expects
done
take 'installer-moonlight-linux/*.AppImage' "$slug-$version-client-linux-x86_64.AppImage"

echo 'Windows and macOS: NOT signed, no certificate was chosen yet.'
if [ -n "${UPDATE_KEY:-}" ]; then
  "$here/sign-update.sh" "$out/$slug-$version-windows-x64.msi"
  "$here/sign-update.sh" "$out/$slug-$version-macos.dmg"
  echo 'Update feeds for Windows and macOS: signed.'
else
  echo 'Update feeds for Windows and macOS: NOT made, the secret UPDATE_KEY is missing. Installed clients will not learn of this version.'
fi
apk='installer-android-unsigned/*.apk'
aab='installer-android-bundle/*.aab'
if [ -n "${ANDROID_KEYSTORE:-}" ]; then
  apk=$(one "$apk")
  base64 -d <<< "$ANDROID_KEYSTORE" > "$private/keystore"
  apksigner=$(printf '%s\n' "$ANDROID_HOME"/build-tools/*/apksigner | sort -V | tail -n 1)
  "$apksigner" sign --ks "$private/keystore" --ks-pass env:ANDROID_KEYSTORE_PASSWORD --v4-signing-enabled false \
    --out "$out/$slug-$version-android.apk" "$apk"
  "$apksigner" verify "$out/$slug-$version-android.apk"
  # apksigner can't sign a bundle, and jarsigner wants the name of the key
  aab=$(one "$aab")
  keys=$(keytool -list -keystore "$private/keystore" -storepass:env ANDROID_KEYSTORE_PASSWORD)
  key=$(sed -n 's/, .*PrivateKeyEntry.*//p' <<< "$keys")
  signed=$out/$slug-$version-google-play.aab
  jarsigner -keystore "$private/keystore" -storepass:env ANDROID_KEYSTORE_PASSWORD -signedjar "$signed" "$aab" "$key" > /dev/null
  grep -q '^jar verified' <<< "$(jarsigner -verify "$signed")" # it ends with success for an unsigned one too
  echo 'Android: signed.'
else
  take "$apk" "$slug-$version-android-unsigned.apk"
  take "$aab" "$slug-$version-google-play-unsigned.aab"
  echo 'Android: NOT signed, the secret ANDROID_KEYSTORE is missing. Phones refuse to install an unsigned app.'
fi
if [ -n "${APT_GPG_KEY:-}" ]; then
  export GNUPGHOME=$private
  gpg --batch --quiet --import <<< "$APT_GPG_KEY"
  "$here/linux/apt-repo.sh" "$out"
  echo 'apt repository: signed.'
else
  echo 'apt repository: NOT made, the secret APT_GPG_KEY is missing.'
fi
cd "$out"
sha256sum -- * > "$private/SHA256SUMS"
mv "$private/SHA256SUMS" .
