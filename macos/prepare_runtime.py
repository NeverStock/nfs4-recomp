"""Apply the Mac hooks to a disposable copy, never to the bundled RecompOne sources."""
from pathlib import Path
import shutil
import subprocess

base = Path(__file__).resolve().parent
root = base.parent
source = root / "external/RecompOne/RecompOne.Runtime"
stage = root / "build/macos/RecompOne.Runtime"

if not (source / "RecompOne.Runtime.csproj").is_file():
    raise SystemExit("Missing bundled RecompOne.Runtime sources in external/RecompOne")
if stage.is_symlink():
    raise SystemExit(f"Refusing to replace a symlink: {stage}")
if stage.exists():
    shutil.rmtree(stage)
shutil.copytree(source, stage, ignore=shutil.ignore_patterns("bin", "obj", ".git"))
# The checkout may come from Windows. Normalize only this copy.
for path in stage.rglob("*.cs"):
    path.write_bytes(path.read_bytes().replace(b"\r\n", b"\n"))
patch = (base / "RecompOne.patch").read_bytes().replace(b"\r\n", b"\n")
if shutil.which("patch"):
    subprocess.run(["patch", "-s", "-f", "-F", "0", "-p1"], cwd=stage, input=patch, check=True)
else:
    # Windows build checks often have Git but no standalone patch utility.
    subprocess.run(["git", "apply", "--directory=" + stage.relative_to(root).as_posix(), "-"],
                   cwd=root, input=patch, check=True)
shutil.copytree(base / "managed", stage / "MacMetal")
