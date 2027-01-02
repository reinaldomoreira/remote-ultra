# Making a release

For the owner. `.github/workflows/release.yaml` builds and tests everything, collects the installers and prepares a
**draft** release with `SHA256SUMS`. It never publishes.

1. **Raise the version** in `moonlight-qt/app/version.txt` with a PR. It is the only place: host, client and Android app
   read it. Three numbers, always higher than the last release, or phones and apt won't update.
2. **Try it:** *Actions > Release > Run workflow*, with *dry run* on. The files are in the run's `release-without-keys` artifact.
   It also updates an installed Windows client to this version, with a test key.
3. **Prepare it:** the same on `main`, with *dry run* off. It waits for your approval, signs and creates the draft.
4. **Publish it:** check the draft, then *Publish release*. Leave *Set as the latest release* on: apt reads the latest one.

## Once, before the first release

- **The `release` environment** (*Settings > Environments*): add yourself as required reviewer and allow deployments from
  `main` only. The workflow refuses to prepare a draft without the reviewer. Done in January 2027, with the secrets below except `APT_GPG_KEY`.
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
While `onlyTells` in `packaging/updates.json` names `macos`, Macs only tell the user of the version: take it out once the app has
a certificate.

**A new Fedora** comes out twice a year, and the `.rpm` is for one version: change the image in `packaging/linux/image.sh` and
the stock package beside `fedora` in `ci.yaml`, and the number in the README and the roadmap. `sunshine/scripts/linux_build.sh` must know that version; an upstream sync brings it.

Windows and macOS installers are not signed yet. Windows: after the first release, apply to SignPath ([policy](signing.md)).
macOS: no certificate for now, the owner's decision of January 2027. Without one, each update takes Screen
Recording and Accessibility from the macOS host, and the app says so before. Signed with the same certificate every time, it
keeps them. For that, not for opening without a warning, one that we make ourselves is enough (tried on macOS 26). The update from the last
unsigned version to the first signed one, and any change of certificate, still takes them; at a change the app does not warn.

## The invitation page

`docs/invite/index.html` is what an invitation link opens. It is not published, and without its address the feature stays hidden.
Installed hosts keep the address, so choose it for good: *Settings > Pages > Deploy from a branch*, `main`, folder
`/docs`. Open `https://<owner>.github.io/<repository>/invite/`, and put that address in `packaging/brand.json` with a PR.

## Google Play

Optional, and nothing here is automatic: the workflow never uploads. Google's rules and names below are as of
December 2026.

1. **Open a [developer account](https://support.google.com/googleplay/android-developer/answer/6112435):** US$ 25 once, a
   check of your identity, and of an Android phone for a personal account. Google Play
   [shows](https://support.google.com/googleplay/android-developer/answer/13628312) your legal name, country and the
   developer e-mail address you enter, so consider one made for this. That address is entered only in the Console, never
   in this repository.
2. **Create the app** (*Create app*): an app, not a game; free. The package name is `id` in `packaging/brand.json` and can
   never change. Upstream's manifest ([`AndroidManifest.xml`](../moonlight-android/app/src/main/AndroidManifest.xml)) sets
   `android:appCategory="game"` (and the deprecated `android:isGame="true"`), which does not conflict with registering as an
   app in Play Console: the manifest attribute is for the Android OS to cluster apps, for example in battery, network and
   disk usage summaries ([`<application>` reference](https://developer.android.com/guide/topics/manifest/application-element)),
   while Play Console's store category controls store placement and which Google Play deadlines apply (apps, not games, here).
   Note that `android:appCategory="game"` also exempts games from Android 16+'s removal of orientation and resizability locks
   on large screens (`sw >= 600 dp`).
3. **Choose the signing key before the first release to open testing or production.** By default Google makes its own key:
   then a phone can't update between the app from GitHub and the one from Google Play. To let it, choose *Change key* on
   the *Play app signing* page and give Google a copy of the key in `ANDROID_KEYSTORE` (RSA, 2048 bits or more, valid
   beyond October 2033). It can't be taken back, and Google recommends a separate key for uploads
   ([details](https://support.google.com/googleplay/android-developer/answer/9842756)).
4. **Fill in the store page** with the files of [`packaging/google-play`](../packaging/google-play): name, descriptions and
   screenshots in English and Portuguese, icon and feature graphic. The screenshots come from `tooling/e2e-android.mjs --shots`,
   on an emulator, with `desktop.svg` on the host's screen. Google asks for these
   ([Play Console requirements](https://support.google.com/googleplay/android-developer/answer/9866151#screenshots),
   [capture guide](https://developer.android.com/google/play/requirements/screenshots-android-cli)). The store page may not
   use Moonlight's name or icon as ours; crediting it is right.
   - **Phone:** at least two screenshots (9:16 portrait; 16:9 landscape optional; up to eight).
   - **Foldables (required from April 2027 for both apps and games, uploadable since November 2026):** at least three
     screenshots besides the phone ones when publishing a new app or updating the store listing
     ([apps announcement](https://developer.android.com/blog/posts/google-play-adaptive-quality-standards),
     [games announcement](https://developer.android.com/blog/posts/elevating-game-quality-foldables-large-screens-google-play)):
     one unfolded inner display in **1:1**, one unfolded inner display in **4:3** landscape, and one folded outer screen
     in **10:16** portrait (16:10 landscape optional). Captures from the `Foldable (1:1 inner display)` and
     `Foldable (4:3 inner display)` Android Emulators are accepted.
5. **Meet the 2027 Google Play requirements** (this app is registered as an **app**, so the app dates apply):
   - **April 2027 — Tier 3 adaptive quality:** apps must meet at least **Tier 3 — Adaptive ready** of the
     [adaptive app quality guidelines](https://developer.android.com/docs/quality-guidelines/adaptive-app-quality)
     ([Tier 3 checklist](https://developer.android.com/docs/quality-guidelines/adaptive-app-quality/tier-3)) and include the
     foldable screenshots from step 4. Apps below Tier 3 cannot publish or update on Google Play
     ([apps announcement](https://developer.android.com/blog/posts/google-play-adaptive-quality-standards)). For games, Tier 3
     takes effect in **August 2027**
     ([games announcement](https://developer.android.com/blog/posts/elevating-game-quality-foldables-large-screens-google-play)).
   - **August 2027 — target API 37 (Android 17):** new and updated apps must target API 37
     ([apps announcement](https://developer.android.com/blog/posts/google-play-adaptive-quality-standards)), which removes the
     opt-outs for orientation and resizability on large screens for apps (see step 2 on `android:appCategory="game"`) and
     triggers the local network permission in [*App content*](#answers-for-app-content)
     ([#62](https://github.com/reinaldomoreira/remote-ultra/issues/62)).
6. **Fill in *App content*** with the answers below.
7. **Upload `<name>-<version>-google-play.aab`** from the draft release to a *closed testing* track. It is signed with
   `ANDROID_KEYSTORE`, and it is not for users: phones can't install it. Each upload needs a higher version.
   Google's reviewers need the host: publish the release on GitHub before you send anything for review.
8. **Test it, if the account is personal and newer than 13 November 2023:** at least [12
   testers](https://support.google.com/googleplay/android-developer/answer/14151465), in the test without a break for 14
   days. Then *Apply for production*, with questions about the test and the app; the answer usually takes up to 7 days.

### Answers for *App content*

| Declaration | Answer |
|---|---|
| Privacy policy | `https://github.com/reinaldomoreira/remote-ultra/blob/main/PRIVACY.md`. The app links it in *Settings > About*. The contact it gives is the issue page; if Google wants an e-mail address, it is the one from step 1 |
| Ads | None |
| Sign-in details (app access) | No account needed, but the app does nothing without a computer: give the reviewers the text of [`app-access.txt`](../packaging/google-play/app-access.txt) |
| Local network permission | None while the app targets Android 16. Once it targets Android 17 ([when](../moonlight-android/app/remote_ultra.gradle)), [required](https://support.google.com/googleplay/android-developer/answer/16909972) from 25 August 2027. Core function: it finds the user's own computers and streams from them. Android's device picker is not enough, as the app also connects again by itself, takes an address typed by hand and wakes computers |
| Target audience | 18 and over is the simplest: groups with children bring the rules for families |
| Content rating | The questionnaire asks for an e-mail address and the kind of app. A tool; no content of its own, no purchases, no contact between strangers. What it shows comes from the user's own computer. Answer again when a feature changes this |
| Account deletion | The app [lets people create an account](https://support.google.com/googleplay/android-developer/answer/13327111), so Google wants a way out in the app, *Account > Leave the account*, and a link: `https://github.com/reinaldomoreira/remote-ultra/blob/main/PRIVACY.md#how-long-and-how-to-delete-it` |
| Data safety | See below |

**[Data safety](https://support.google.com/googleplay/android-developer/answer/10787469).** The form is due from the
closed test on. "Collected" there means sent off the phone, also by a library, whoever gets it. It follows from
[PRIVACY.md](../PRIVACY.md); check it against that page at each release:

- **To the user's own computer:** what they type, and text and images they copy. Both travel encrypted from the phone to
  that computer, and Google leaves out what only sender and receiver can read.
- **To `stun.` and `android.conntest.moonlight-stream.org`:** the phone's internet address, as with any server, to find
  the address for connections from outside and to test ports. The form has no entry for an address in itself: it asks to
  declare the use. Ours derives neither a place nor an identity from it, and the user can turn it off.
- **To the [account's server](../mailbox/README.md),** only with an account: sealed messages, which only the user's own devices can
  read, and in the open the public key of this device. The server keeps it in memory for the request only. Google calls that
  ephemeral: the form wants it, the store page doesn't show it.
- **To `stun.cloudflare.com`,** only with an account: the phone's internet address and port,
  to connect to a computer whose router opens no ports. The same reasoning applies.
- **So the proposed answer** is one kind of data collected, *Device or other IDs*: processed ephemerally, optional, for app
  functionality, encrypted in transit, not shared. You sign it, and Google holds you to it: read
  Google's page first, and if in doubt about these servers, declare more rather than less.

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

Fedora and Arch get a package too, `remote-ultra-<version>-1.fc<number>.x86_64.rpm` and `remote-ultra-<version>-1-x86_64.pkg.tar.zst`
([how to install them](../README.md#installers)), but no updates: a user installs each new version by hand.

### Publishing to AUR and COPR

Not set up. Both need an account and a key of yours, so only you can do it; neither was tried.

- **AUR** (Arch): the `PKGBUILD` takes the client from the `.deb` of the same release, so keep that file there.
  1. Create an account on `aur.archlinux.org` and add your SSH key to it.
  2. After you publish a release, unpack its `remote-ultra-<version>-PKGBUILD.tar.gz` into a clone of
     `ssh://aur@aur.archlinux.org/remote-ultra.git`, commit and push. The first push creates the package.
  3. Repeat for each release. When Arch updates a library the host uses, raise `pkgrel`, run `makepkg --printsrcinfo > .SRCINFO`
     and push, so that users build it again.
- **COPR** (Fedora):
  1. Create a Fedora account and a project on `copr.fedorainfracloud.org`, with the Fedora version of the package.
  2. COPR builds from a source package, and ours is packed from programs that CI built. It needs a `.spec` that builds the
     host there first (upstream's is `sunshine/packaging/linux/copr/Sunshine.spec`), and internet access for the build turned on
     in the project. Ask for that work once the account exists.
  3. COPR signs the packages, and users get updates after `sudo dnf copr enable <you>/remote-ultra`.
