# Making a release

For the owner. `.github/workflows/release.yaml` builds and tests everything, collects the installers and prepares a
**draft** release with `SHA256SUMS`. It never publishes.

1. **Raise the version** in `moonlight-qt/app/version.txt` with a PR. It is the only place: host, client and Android app
   read it. Three numbers, always higher than the last release, or phones and apt won't update.
2. **Try it:** *Actions > Release > Run workflow*, with *dry run* on. The files are in the run's `release-without-keys` artifact.
3. **Prepare it:** the same on `main`, with *dry run* off. It waits for your approval, signs and creates the draft.
4. **Publish it:** check the draft, then *Publish release*. Leave *Set as the latest release* on: apt reads the latest one.

## Once, before the first release

- **The `release` environment** (*Settings > Environments*): add yourself as required reviewer and allow deployments from
  `main` only. The workflow refuses to prepare a draft without the reviewer.
- **Its secrets.** A step without its secret is skipped and says so. Keep an offline copy of each key: without it, users
  must reinstall by hand.

| Secret | What it is | Without it |
|---|---|---|
| `APT_GPG_KEY` | `gpg --armor --export-secret-keys` of a key made only for this, without a passphrase | no apt repository |
| `ANDROID_KEYSTORE`, `ANDROID_KEYSTORE_PASSWORD` | a keystore with one key, in base64, and its password | the app is unsigned, and phones refuse it |
| `UPDATE_KEY` | an Ed25519 key, `openssl genpkey -algorithm ed25519` | installed Windows and macOS clients don't learn of the version |

**`UPDATE_KEY`** also needs its public half in `packaging/updates.json`, in the release before the first signed one: a client
accepts only the keys it was built with, and without any it never looks for updates. Print it with
`openssl pkey -in key.pem -pubout -outform DER | tail -c 32 | base64`. To replace a key, add the new public half beside the old
one, release that signed with the old key, and change the secret afterwards; who skipped that release must install by hand. Whoever has this key can install programs on every
user's computer. Windows and macOS each have a feed of their own in the release, `update-<system>.json` with its `.sig`, signed with this same key.

Windows and macOS installers are not signed yet: the certificates are still to be chosen. Without one, each update takes Screen
Recording and Accessibility from the macOS host, and the app says so before. Signed with the same certificate every time, it
keeps them. For that, not for opening without a warning, one that we make ourselves is enough. The update from the last
unsigned version to the first signed one, and any change of certificate, still takes them; at a change the app does not warn.

## Linux users

`remote-ultra_<version>_amd64.deb` holds host and client for Ubuntu 24.04. It replaces an installed Sunshine and keeps its
settings and paired devices. A host that is running stays the old one until the user logs in again, and after a removal it
keeps running until they log out. With `APT_GPG_KEY`, the release is also an apt repository, so updates arrive with the system's
(not tried yet against a real release, only against a local copy):

```bash
base=https://github.com/reinaldomoreira/remote-ultra/releases/latest/download
sudo curl -fLo /etc/apt/keyrings/remote-ultra.asc $base/remote-ultra.asc
echo "deb [signed-by=/etc/apt/keyrings/remote-ultra.asc] $base/ ./" | sudo tee /etc/apt/sources.list.d/remote-ultra.list
sudo apt update && sudo apt install remote-ultra
```
