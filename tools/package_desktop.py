"""Build release-only desktop packages without archiving a working game folder."""
import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import re
import runpy
import stat
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
KIT = runpy.run_path(str(ROOT / "macos/pack_cross.py"))
CONTENT = KIT["CONTENT"]
APP = "Need for Speed 4꞉ High Stakes.app"
ART = ("icon.png", "SOURCES.md", "square.jpg", "cover.jpg", "wide.jpg")
WIN = (
    "nfs4.exe", "nfs4-renderer.dll", "cimgui.dll", "glfw3.dll", "nfd.dll", "SDL2.dll", "soft_oal.dll",
    "nfs4-upscale.dll", "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll",
    "sl.common.dll", "sl.dlss.dll", "sl.interposer.dll", "nvngx_dlss.dll",
    "amd-fsr-license.md", "amd-fsr-3rdpartynotice.md", "streamline.license.txt", "nvngx_dlss.license.txt",
)
LINUX = (
    "nfs4", "libnfs4-renderer.so", "libcimgui.so", "libglfw.so.3", "libopenal.so",
    "libSDL2-2.0.so", "nfd.so",
)
MAC = (*KIT["RUNTIME"], "libnfs4-renderer.dylib", "libnfs4-metal.dylib")


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def checked(directory, name):
    path = directory / name
    if path.resolve(strict=True) != path or not path.is_file():
        raise ValueError(f"Expected a regular file with no links: {path}")
    if not path.stat().st_size and path.name != ".gitkeep":
        raise ValueError(f"Empty input: {path}")
    return path


def binary(path, rid):
    with path.open("rb") as stream:
        header = stream.read(64)
        if rid == "win-x64":
            if header[:2] == b"MZ":
                stream.seek(struct.unpack_from("<I", header, 60)[0])
                if stream.read(6) == b"PE\x00\x00\x64\x86":
                    return
        elif header[:6] == b"\x7fELF\x02\x01" and header[18:20] == b"\x3e\x00":
            return
    raise ValueError(f"Wrong binary format for {rid}: {path}")


def portable(source, rid):
    windows = rid == "win-x64"
    files = {}
    for name in WIN if windows else LINUX:
        path = checked(source, name)
        if path.suffix not in (".md", ".txt"):
            binary(path, rid)
        files[name] = path
    for name in CONTENT:
        if checked(source, name).read_bytes() != checked(ROOT, name).read_bytes():
            raise ValueError(f"Modified stock file: {name}")
        files[name] = ROOT / name
    for name in ART:
        files["Artwork/" + name] = checked(ROOT, "assets/branding/" + name)
    files["VERSION"] = checked(ROOT, "VERSION")
    files["LICENSE"] = checked(ROOT, "LICENSE")
    files["RecompOne-LICENSE"] = checked(ROOT, "external/RecompOne/LICENSE")
    if not windows:
        files["Install.sh"] = checked(ROOT, "packaging/Install.sh")
        files["install-launcher.py"] = checked(ROOT, "pc/install-launcher.py")
    install = ("Run nfs4.exe from this folder for portable play, or use the separate Windows installer."
               if windows else "Keep this folder in a writable location and run sh Install.sh to add the game "
               "to your applications menu. This step requires Python 3.")
    files["Start Here.txt"] = (
        "Need for Speed 4 - High Stakes\n\n"
        "Extract the entire ZIP into a new folder. " + install + "\n\n"
        "Select your US disc image (SLUS-00826) on first launch. Keep the CUE and BIN together, "
        "or select a lossless CHD. The game checks the disc before starting. "
        "Expected BIN size: 733,165,440 bytes. SHA-1: 72E5FC9254903797A08D56BABBEF689E30514FB8. "
        "The disc is not included.\n\n"
        "Keep this folder writable for saves, settings and updates. "
        "Use the in-game updater for future versions.\n"
    ).encode("utf-8")
    return files, {"nfs4.exe"} if windows else {"nfs4", "Install.sh"}


def mac_bundle(source, version):
    app = source / APP
    contents = app / "Contents"
    res = contents / "Resources"
    expected = {"Info.plist", "_CodeSignature/CodeResources"}
    expected.update("MacOS/" + name for name in MAC)
    expected.update("Resources/" + name for name in (
        "Nfs4.metal", "Nfs4.icns", "VERSION", "LICENSE", "RecompOne-LICENSE", *CONTENT))
    expected.update("Resources/Artwork/" + name for name in ART)
    actual = {p.relative_to(contents).as_posix() for p in contents.rglob("*") if not p.is_dir()}
    if actual != expected or any(p.is_symlink() for p in app.rglob("*")):
        raise ValueError(f"Unexpected bundle payload or link: {sorted(actual ^ expected)}")
    files = {APP + "/Contents/" + name: checked(contents, name) for name in expected}
    with (contents / "Info.plist").open("rb") as stream:
        info = plistlib.load(stream)
    if any(info[key] != version for key in ("CFBundleVersion", "CFBundleShortVersionString")):
        raise ValueError("The signed app has stale version metadata")
    if (res / "VERSION").read_text().strip() != version:
        raise ValueError("The signed app has a stale VERSION file")
    for name in MAC:
        KIT["arm64"](contents / "MacOS" / name)
    for name in CONTENT:
        # The cross-build kit keeps the allowlisted content under published/.
        stock = ROOT if (ROOT / name).is_file() else ROOT / "published"
        if checked(stock, name).read_bytes() != (res / name).read_bytes():
            raise ValueError(f"Modified stock file: {name}")
    if sys.platform != "darwin":
        raise ValueError("Package the signed app on macOS")
    subprocess.run(["codesign", "--verify", "--strict", "--deep", app], check=True)
    return files, {APP + "/Contents/MacOS/" + name for name in MAC}


def archive(path, files, executables):
    # ZIP entry names are all from the fixed lists above. Neither executable
    # permissions nor extra files are inherited from the build machine.
    hashes = {}
    with zipfile.ZipFile(path, "w") as package:
        for name, item in sorted(files.items()):
            data = item if isinstance(item, bytes) else item.read_bytes()
            if name.endswith(".sh"):
                data = data.replace(b"\r\n", b"\n")
            info = zipfile.ZipInfo(name)
            info.create_system = 3
            info.external_attr = (stat.S_IFREG | (0o755 if name in executables else 0o644)) << 16
            package.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=5)
            hashes[name] = hashlib.sha256(data).digest()
            del data
    with zipfile.ZipFile(path) as check:
        if check.namelist() != sorted(files):
            raise ValueError("Archive payload mismatch")
        for name, expected in hashes.items():
            mode = check.getinfo(name).external_attr >> 16
            if not stat.S_ISREG(mode) or bool(mode & 0o111) != (name in executables):
                raise ValueError(f"Invalid archive permissions: {name}")
            if hashlib.sha256(check.read(name)).digest() != expected:
                raise ValueError(f"Checksum mismatch: {name}")


def setup(path, version):
    compiler = Path(os.environ["SystemRoot"]) / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    code = checked(ROOT, "packaging/Setup.cs.in").read_text(encoding="utf-8")
    source = path.with_name("Setup.cs")
    source.write_text(code.replace("@SHA256@", digest(path)).replace("@VERSION@", version), encoding="utf-8")
    installer = path.with_name("NFS4-win-x64-Setup.exe")
    subprocess.run([compiler, "/nologo", "/target:winexe", "/platform:x64", "/optimize+",
                    "/r:System.IO.Compression.dll", "/r:System.Windows.Forms.dll", "/r:Microsoft.CSharp.dll",
                    "/win32icon:" + str(ROOT / "icon.ico"), "/resource:" + path.name + ",portable.zip",
                    "/out:" + installer.name, source.name], cwd=path.parent, check=True)
    # Offline smoke test. Extract to a new temporary directory without
    # touching Start or running the game.
    subprocess.run([installer, "--check-package"], cwd=path.parent, check=True,
                   timeout=180, creationflags=subprocess.CREATE_NO_WINDOW)
    return installer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rid", choices=("win-x64", "linux-x64", "osx-arm64"))
    parser.add_argument("--source", type=Path, help="Directory containing game or .app")
    parser.add_argument("--output", type=Path, default=ROOT / "build/release")
    parser.add_argument("--zip-only", action="store_true", help="Skip Windows Setup.exe")
    args = parser.parse_args()
    version = checked(ROOT, "VERSION").read_text(encoding="ascii").strip()
    if not re.fullmatch(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)", version):
        parser.error("Expected VERSION to contain major.minor.patch")
    source = (args.source or ROOT / "build" / args.rid).resolve(strict=True)
    files, executable = (mac_bundle(source, version) if args.rid == "osx-arm64"
                         else portable(source, args.rid))
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as stage:
        path = Path(stage) / f"NFS4-{args.rid}.zip"
        archive(path, files, executable)
        products = [path]
        if args.rid == "win-x64" and not args.zip_only:
            products.append(setup(path, version))
        if args.rid == "osx-arm64":
            # Exercise the updater's extraction method and check the result.
            subprocess.run(["ditto", "-x", "-k", path, stage], check=True)
            subprocess.run(["codesign", "--verify", "--strict", "--deep", Path(stage) / APP], check=True)
        for product in products:
            target = output / product.name
            product.replace(target)
            print(version, target, digest(target))


if __name__ == "__main__":
    main()
