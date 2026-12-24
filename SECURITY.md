# Security

## Reporting a problem

If you think you've found a security problem in Overlook, please report it privately, not in a public issue: **[Report a vulnerability](https://github.com/wallbangz/Overlook/security/advisories/new)** (you need a GitHub account). Only you and I can read it.

Please say which version you use (Settings › About), what someone could do with the problem, and how to make it happen.

## Which versions get fixes

The latest release. If a problem can wait for the next version it is fixed there; if it can't, I publish a fix for the current one.

## Getting the real Overlook

- The only official downloads are on the [Releases page](https://github.com/wallbangz/Overlook/releases) of this repository.
- Overlook tells you about a new version, but it never downloads or installs one by itself, and it never asks for a password or an account.
- Each release shows the SHA-256 of `Overlook.zip`. To check your download, compare it with `(Get-FileHash Overlook.zip).Hash` in PowerShell (the case doesn't matter).
