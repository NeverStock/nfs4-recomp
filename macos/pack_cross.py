"""Package an existing self-contained osx-arm64 publish for local completion on a Mac."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import struct
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/macos"
NAME = "NFS4-Mac-arm64"
ARM64 = 0x0100000C

# Only ship known runtime files and the project's stock optional content.
# A publish directory may also contain a user's disc, saves, mods or logs.
RUNTIME = (
    "nfs4", "libcimgui.dylib", "libglfw.3.dylib", "libopenal.dylib",
    "libSDL2-2.0.dylib", "nfd.dylib",
)
CONTENT = (
    "mods/infinite_money/InfiniteMoney.cs", "mods/infinite_money/mod.json",
    "mods/netplay/Frontend.cs", "mods/netplay/Netplay.cs", "mods/netplay/Session.cs",
    "mods/netplay/mod.json", "mods/netplay/README.md",
    "mods/unlock_cars/UnlockCars.cs", "mods/unlock_cars/mod.json",
    "mods/unlock_tracks/UnlockTracks.cs", "mods/unlock_tracks/mod.json",
    "packs/README.md", "packs/.example-pack/pack.json", "packs/.example-pack/textures/.gitkeep",
)
FILES = (
    "VERSION", "tools/package_desktop.py", "macos/pack_cross.py",
    "LICENSE", "external/RecompOne/LICENSE", "macos/Info.plist", "macos/Nfs4.icns",
    "macos/build.sh", "macos/check_lan_bundle.py", "patches/Lan.cs", "macos/smoke.py",
    "tools/check_lan.py", "tools/check_lan_group.py", "tools/check_lan_traffic.py",
    "tools/check_lan_pursuit.py", "tools/check_lan_traffic_motion.py",
    "assets/branding/SOURCES.md", "assets/branding/cover.jpg",
    "assets/branding/icon.png", "assets/branding/square.jpg", "assets/branding/wide.jpg",
)
NATIVE = (
    "pc/race_renderer.cpp", "vita/lan.cpp", "vita/scene_geometry.cpp", "vita/scene_meshes.cpp",
    "macos/MetalRenderer.mm", "macos/check_display.mm", "macos/Nfs4.metal",
    "macos/check_quit.mm", "macos/check_spatial.mm", "macos/check_temporal.mm",
)
INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*"([^"]+)"', re.M)
EXECUTABLE = {"Build.command", "macos/build.sh", "published/nfs4"}
COMMAND = b"""#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
echo "Verifying the build kit..."
shasum -a 256 -c SHA256SUMS >/dev/null
/bin/bash macos/build.sh --use-published
python3 -I tools/package_desktop.py osx-arm64
"""


def native_files():
    """Follow project headers from the renderer and LAN translation units."""
    todo = [ROOT / name for name in NATIVE]
    seen = set()
    while todo:
        path = todo.pop().resolve()
        if path in seen:
            continue
        seen.add(path)
        yield path.relative_to(ROOT).as_posix()
        for name in INCLUDE.findall(path.read_text(encoding="utf-8-sig")):
            # These conditional includes only exist on the handheld targets.
            if name in ("game.hpp", "simulation_loop.hpp", "resident_lighting.hpp",
                        "../switch/car_glass.hpp", "../shared/graphics/display_options.hpp"):
                continue
            local = path.parent / name
            todo.append(local if local.is_file() else ROOT / "vita" / name)


def arm64(path):
    """Require a 64-bit arm64 Mach-O executable or an arm64 slice in each dylib."""
    with path.open("rb") as stream:
        head = stream.read(8)
        if head[:4] == b"\xca\xfe\xba\xbe":
            count = struct.unpack(">I", head[4:])[0]
            entries = list(struct.iter_unpack(">5I", stream.read(20 * min(32, count))))
            offsets = [entry[2] for entry in entries if entry[0] == ARM64]
            if not offsets:
                raise ValueError(f"No arm64 slice in {path.name}")
            stream.seek(offsets[0])
        else:
            stream.seek(0)
        magic, cpu, _, kind = struct.unpack("<4I", stream.read(16))
        if (magic, cpu, kind) != (0xfeedfacf, ARM64, 2 if path.name == "nfs4" else 6):
            raise ValueError(f"Expected an arm64 Mach-O in {path.name}")


def collect(published):
    files = {"Build.command": COMMAND, "README.txt": (ROOT / "macos/CROSS.txt").read_bytes()}
    for name in (*FILES, *native_files()):
        files[name] = ROOT / name
    for name in (*RUNTIME, *CONTENT):
        path = published / name
        if path.is_symlink() or path.resolve().parent != (published / Path(name).parent):
            raise ValueError(f"Unexpected link in publication: {name}")
        if name in RUNTIME:
            arm64(path)
        elif path.read_bytes() != (ROOT / name).read_bytes():
            raise ValueError(f"Published stock content differs from the project: {name}")
        files["published/" + name] = path
    return files


def write(archive, files):
    hashes = {}
    with zipfile.ZipFile(archive, "w") as output:
        def add(name, data):
            info = zipfile.ZipInfo(NAME + "/" + name)
            info.create_system = 3
            info.external_attr = (0o100755 if name in EXECUTABLE else 0o100644) << 16
            output.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=4)
            hashes[name] = sha256(data).hexdigest()

        for name, source in sorted(files.items()):
            data = source.read_bytes() if isinstance(source, Path) else source
            if name.endswith((".sh", ".command")):
                data = data.replace(b"\r\n", b"\n")
            add(name, data)
        add("SHA256SUMS", "".join(f"{h}  {n}\n" for n, h in hashes.items()).encode())

    # Read every entry back, checking CRC, contents, permissions and completeness.
    with zipfile.ZipFile(archive) as check:
        if check.namelist() != [NAME + "/" + name for name in hashes]:
            raise ValueError("Archive file list mismatch")
        for name, expected in hashes.items():
            item = check.getinfo(NAME + "/" + name)
            if bool((item.external_attr >> 16) & 0o111) != (name in EXECUTABLE):
                raise ValueError(f"Incorrect file mode for {name}")
            if sha256(check.read(item)).hexdigest() != expected:
                raise ValueError(f"Checksum mismatch for {name}")
    return len(hashes)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("published", type=Path, help="Existing osx-arm64 publish directory")
    files = collect(parser.parse_args().published.resolve())
    OUT.mkdir(parents=True, exist_ok=True)
    target = OUT / (NAME + ".zip")
    with tempfile.TemporaryDirectory(dir=OUT) as folder:
        archive = Path(folder) / target.name
        entries = write(archive, files)
        archive.replace(target)
    print(f"{target} ({entries} files, {target.stat().st_size} bytes)")
    print("SHA-256", sha256(target.read_bytes()).hexdigest())
