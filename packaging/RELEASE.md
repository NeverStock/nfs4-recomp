# One release for all platforms

Each public version has one tag, `v` followed by the contents of `VERSION`. Targets have different executable formats. They share the same version, signing key and stable GitHub release feed. Give fixes a new patch version because clients do not reinstall the same version.

## Prepare

Run PowerShell 7 from the checkout. Commit changes to the bundled recompiler and runtime in `external/RecompOne/` alongside the game code in this repository. Keep the [RecompOne license](../external/RecompOne/LICENSE) with the sources. A regular checkout includes the matching menu, renderer and shutdown changes.

```powershell
./tools/release.ps1 -Action Prepare -ReleaseVersion 0.2.7
```

Use the actual next version. For a rebuild of the current `VERSION`, omit `-ReleaseVersion`. Prepare writes the public C++ header from the same number. The .NET assembly, Switch NACP, Apple bundle and native game menus all use this version. Vita's APP_VER field is four digits, so 0.2.0 is stored as 00.20. The embedded release identifier remains 0.2.0. The current mapping supports two digits for major and one each for minor and patch. Extend the mapping and its test together before exceeding these limits.

## Build

1. Recompile the game from your own US disc using the root build script. Work from the same translated sources for all targets. The development output can contain a copy of the disc. Never archive the development folder.
2. Follow [desktop packaging](README.md) for self-contained Windows and Linux builds. Place the clean game files, renderer and redistributable dependencies in `build/release-work/win-x64` and `build/release-work/linux-x64`. If you have the normal `build/win-x64` or `build/linux-x64` outputs instead, use the desktop packager directly with `--source` and copy the four console artifacts listed below.
3. Build the [Switch](../switch/README.md) and [Vita](../vita/README.md#build-the-release) targets. The release VPK and raw SELF must be named `build/vita/NFS4-Vita.vpk` and `build/vita/nfs4.self`. Switch outputs are `build/switch/NFS4-Switch.zip` and `build/switch/nfs4.nro`.
4. Follow [Apple Silicon packaging](README.md#apple-silicon). For the finished Mac app, put `NFS4-osx-arm64.zip` in `build/release/`. The intermediate kit `build/macos/NFS4-Mac-arm64.zip` contains source for the native libraries and requires a Mac. Keep it separate. It must never be used as the application update file.

## Collect, sign and verify

```powershell
./tools/release.ps1 -Action Collect
./tools/release.ps1 -Action Sign
./tools/release.ps1 -Action Verify
```

If the Mac is unavailable, prepare its cross-build kit and add `-PendingMac` to the three commands. The checks then include the kit, but only the four finished targets go into the signed feed. Once the app ZIP is available, repeat Sign and Verify without that switch before publishing. Do not swap the ZIP or installer after signing.

The checker reads version and public-key data from the binaries and compares each console installer with the raw update. It checks that the Windows installer contains the exact portable ZIP. Test feed parsing with `tools/update-feed-checks/run.ps1`. See [installer tests](README.md#test-installation-and-rollback) and the console READMEs for recovery checks.

## Publish a single GitHub Release

Write the release title, notes, GitHub descriptions, asset names and all project documentation in English. Keep screenshots, test reports and other local working files out of the release. Check the source diff as well as the downloads. Prepare release notes in `packaging/releases/` and paste the Markdown body into the draft without the title line. See the [v0.2.0 notes](releases/v0.2.0.md) for an example.

Use a draft under `NeverStock/nfs4-recomp` with the exact tag `v<version>`. Attach the following files from `build/release/` with their existing names.

| Files | Purpose |
| --- | --- |
| `NFS4-win-x64-Setup.exe`, `NFS4-win-x64.zip` | Windows Setup, portable game and update |
| `NFS4-linux-x64.zip`, `NFS4-osx-arm64.zip` | Linux and finished Mac app |
| `NFS4-Vita.vpk`, `nfs4.self` | Vita installation and update |
| `NFS4-Switch.zip`, `nfs4.nro` | Switch installation and update |
| `nfs4-updates.txt`, `SHA256SUMS` | Signed feed and checksums |

Verify all assets before making the draft the latest stable release. The game uses [GitHub's latest release asset URL](https://docs.github.com/en/repositories/releasing-projects-on-github/linking-to-releases) to read `nfs4-updates.txt`. It constructs the platform download URL from the signed numeric version and a fixed filename. The feed contains the expected size and SHA-256 for each available target and a P-256 ECDSA signature over the exact bytes preceding the signature line. Leave line endings unchanged. A missing or invalid manifest cannot authorize an installation.

## Signing key

The public verification key is in `shared/update/release.hpp`. The private key on the Windows release workstation is protected for the current account at `%LOCALAPPDATA%\NFS4-Release\signing.dpapi`. It is outside the project. Back it up before moving or reinstalling Windows. Use an absolute path on protected storage.

```powershell
./tools/release.ps1 -Action Backup -BackupPath E:\Private\nfs4-signing.p8
```

Keep the encrypted backup and its passphrase separate. On a replacement workstation set `NFS4_RELEASE_KEY` to that file's absolute path and run Sign. PowerShell prompts for its passphrase. Never attach a key to GitHub Releases or include it in a bundle. Do not run Init for a new version. Replacing or losing the original signing key breaks the update path for existing installations.
