# Code signing policy

**Nothing is signed with a certificate yet.** Windows and macOS warn about the installers, and
[First use](../README.md#first-use) says how to open them. This is the policy for the day the Windows installers are signed.
We plan to apply to [SignPath Foundation](https://signpath.org/), which signs open-source programs for free, and have not
applied. If it accepts, its name appears as the publisher, and this page and the download page will credit it.

## What gets signed

- Only our own programs and installers, built by GitHub Actions from a commit on this repository's `main` branch. Never a
  file built on someone's computer.
- Programs of others inside an installer keep their own signature, or have none.
- Every signed file carries this product's name, and all files of a release the same version.

This project is built on forks of [Sunshine](https://github.com/SunshineStream/Sunshine) and
[Moonlight](https://github.com/moonlight-stream/moonlight-qt), and isn't affiliated with them.

## Who does what

| Role | Who | Duty |
|---|---|---|
| Author | The owner of this repository | May change the code |
| Reviewer | The owner | Reviews every change proposed by others before it is merged |
| Approver | The owner | Approves each release by hand before it is signed |

Everyone with a role must use multi-factor authentication on GitHub and on SignPath.

## Privacy and system changes

- [PRIVACY.md](../PRIVACY.md) lists every server the programs contact and how to avoid it.
- An installer says what it changes in the system, and everything it installs can be uninstalled.

To report a signed file that looks wrong, open an [issue](https://github.com/reinaldomoreira/remote-ultra/issues).
