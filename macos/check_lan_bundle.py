"""Check the managed LAN hooks before publishing and the Mac exports before signing."""
import argparse
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[1]


def read(name):
    return (root / name).read_text(encoding="utf-8-sig")


def hooks(source):
    match = re.search(r"enum (?:class )?Hook\s*:[^{]+\{([^}]+)\}", source)
    if not match:
        raise SystemExit("Missing LAN hook enumeration")
    return [name.strip() for name in match[1].split(",")]


def sources():
    sys.path.insert(0, str(root / "tools"))
    import lan_hooks
    flags = subprocess.check_output(
        ["dotnet", "msbuild", "nfs4.csproj", "-nologo", "-getProperty:DefineConstants",
         "-p:Nfs4Metal=true", "-p:Configuration=Release", "-p:RuntimeIdentifier=osx-arm64"],
        cwd=root, text=True)
    if "NFS4_DESKTOP_RENDERER" not in re.split(r"[;,\s]+", flags):
        raise SystemExit("Metal build disables the desktop LAN hooks")
    if hooks(read("patches/Lan.cs")) != hooks(read("vita/lan.hpp")):
        raise SystemExit("Managed and native LAN hook numbers differ")
    # Reuse the patcher's idempotent checks in memory. An old generated/
    # may still compile while skipping traffic, patrols or front-end hooks.
    game, front = read("generated/nfs4.cs"), read("generated/front.cs")
    if (lan_hooks.apply(game) != game or lan_hooks.race_tables(game) != game
            or lan_hooks.apply_front(front) != front):
        raise SystemExit("Stale LAN hooks in generated/. Rebuild without --use-generated.")
    print("PASS macOS desktop LAN hooks, race tables and native menu")


def exports(library):
    # nm reads Mach-O even when Python itself runs under Rosetta.
    names = subprocess.check_output(["xcrun", "nm", "-gUj", library], text=True).split()
    required = set(re.findall(r"\b(nfs4_lan_\w+)\(", read("patches/Lan.cs")))
    required.update(("nfs4_lan_cancel", "nfs4_set_graphics_provider", "nfs4_set_update_provider"))
    missing = sorted(name for name in required if "_" + name not in names)
    if missing:
        raise SystemExit("Missing Mac renderer exports: " + ", ".join(missing))
    print(f"PASS {len(required)} Mac LAN and menu exports")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exports", type=Path, help="Inspect a built renderer dylib instead of generated sources")
    args = parser.parse_args()
    if args.exports:
        exports(args.exports)
    else:
        sources()
