# Code signing policy

**Nothing is signed with a certificate yet.** This is the policy for the day the Windows installers are. We plan to apply to
[SignPath Foundation](https://signpath.org/), which signs open-source programs for free. If it accepts, its name appears as
the publisher, and this page and the download page will credit it.

## What gets signed

- Only our own programs and installers, built by GitHub Actions from a commit on this repository's `main` branch. Never a
  file built on someone's computer.
- Programs of others inside an installer keep their own signature, or have none.
- Every signed file carries this product's name, and all files of a release the same version.

## Who does what

The owner of this repository is the only **author**, the **reviewer** of every change from someone who can't write to it,
before the merge, and the **approver** who allows each release by hand before it is signed. Whoever holds a role must use
multi-factor authentication on GitHub and on SignPath.

## Privacy and system changes

[PRIVACY.md](../PRIVACY.md) lists every server the programs contact and how to avoid it. Before the first signed release,
the installer must:

- link that page and let the user turn those contacts off;
- say what it changes in the system, including the Microsoft components (Visual C++ runtime, GameInput) that stay after
  an uninstall.

To report a signed file that looks wrong, open an [issue](https://github.com/reinaldomoreira/remote-ultra/issues).
