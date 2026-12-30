# Desktop release packages

Use the same checkout and `VERSION` for all platforms. Start with a clean
single-file, self-contained publish directory for each runtime. Build the
matching native renderer and include it in that directory. Windows builds
also require the optional upscaler DLLs and their license files.

## Windows and Linux

Run from the project root. Use the Python 3 executable installed on your
build machine.

```sh
python3 -I tools/package_desktop.py win-x64 --source build/release-work/win-x64
python3 -I tools/package_desktop.py linux-x64 --source build/release-work/linux-x64
```

The default input is `build/<runtime>`. Output goes to `build/release/`.
Each command checks the architecture of native files, verifies stock mod
and pack contents and writes a ZIP with an explicit file list. Files such
as saves, settings, disc images, logs and local shortcuts stay outside it.
After compression the packager checks all file hashes and permissions.

* Windows users can run `NFS4-win-x64-Setup.exe`. It extracts the portable
  ZIP to `%LOCALAPPDATA%\Programs\NFS4 High Stakes` and adds a Start menu
  shortcut. It will leave any existing installation alone. Building the
  installer requires 64-bit Windows and the .NET Framework compiler. It
  also runs a temporary extraction check. Use `--zip-only` for portable
  builds on other hosts.
* Linux users can extract `NFS4-linux-x64.zip` into a writable folder they
  want to keep. Running `sh Install.sh` adds the launcher to the applications
  menu for the current account. This step uses Python 3.
* For GitHub Releases, keep the ZIP filenames exactly as generated. The
  updater consumes the ZIP on Windows, including for users who initially
  ran Setup. Include the Windows ZIP alongside Setup.

## Apple Silicon

On a Mac, run `bash macos/build.sh` followed by
`python3 -I tools/package_desktop.py osx-arm64`.
The ZIP contains one app. Extract it and drag it to a writable Applications
folder. Keep its original name so the updater can identify it. The normal
build uses local ad hoc signing. It does not perform Developer ID signing
or notarization.

To build the managed part elsewhere, prepare the Metal runtime with
`python3 -I macos/prepare_runtime.py`. Publish the already translated
project for `osx-arm64` using the same flags as `macos/build.sh`, including
`-p:Nfs4Metal=true`. Then run the following command, pointing at the folder
that contains the arm64 executable and libraries.

```sh
python3 -I macos/pack_cross.py build/release-work/osx-arm64
```

Keep the SHA-256 printed by this command. On Apple Silicon, extract
`build/macos/NFS4-Mac-arm64.zip`, enter the extracted folder and run
`bash Build.command`. This builds the native parts, verifies the app
signature and creates `build/release/NFS4-osx-arm64.zip` inside the kit.
The packager extracts the final ZIP with `ditto` and rechecks the signature.

Alternatively, attach the kit to a draft GitHub release and run the
**Package Apple Silicon release** workflow with its tag and the SHA-256
from your build machine. The workflow downloads only this kit, which
already contains the translated executable and the modified runtime.
Retrieve the packaged application from the workflow artifacts. The
workflow never publishes a release. Use the final app ZIP in the update
manifest. Keep the cross-build kit separate from user downloads.

## Test installation and rollback

Run the GAME SETUP → UPDATES check against the final native renderer
before packaging. It simulates the platform callback offline and checks
that only an explicit choice of UPDATE NOW starts installation.

```sh
python3 -I tools/check_update_menu.py build/release-work/win-x64/nfs4-renderer.dll
```

Publish the isolated Windows or Linux test harness and run it with
`--test`. For Linux, use `linux-x64` and run `./build/installer-tests/nfs4`.

```sh
dotnet publish tools/update-installer-checks/UpdateInstallerChecks.csproj -c Release -r win-x64 -o build/installer-tests
./build/installer-tests/nfs4.exe --test
```

Each case runs a separate copy of the installer harness in a temporary
directory with a disposable profile. It exercises the process handoff,
checks the working directory, verifies the rollback path and tests invalid
ZIPs. The harness uses its own fixture digest to isolate the installer
from the release feed. Test manifest signatures separately.
