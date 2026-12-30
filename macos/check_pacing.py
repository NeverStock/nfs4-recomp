"""Measure a 120 Hz tournament on a visible Mac display with a fresh profile.

After building, run python3 -I macos/check_pacing.py and leave the game visible
for about 90 seconds. The game uses the project's disc/ and temporary saves.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GAME = ROOT / "build/osx-arm64/Need for Speed 4꞉ High Stakes.app/Contents/MacOS/nfs4"
# Tournament, Landstrasse, buy the SLK, leave the dealer, race five opponents.
INPUT = (
    "2:start,3:cross,4:start,5:cross,6:start,7:cross,8:start,9:cross,"
    "11:down,11.5:down,12:down,13:cross,15:cross,17:cross,19:down,19.6:down,"
    "20.3:cross,22:cross,24:down,24.6:down,25.2:cross,26.5:left,27.2:cross,"
    "29:triangle,30.5:triangle,32:up,32.6:up,34:cross,36:cross,38:cross,"
    "40:cross,42:cross,44:cross,46:cross,48:cross:45000"
)


def report(samples, start, end):
    origin = samples[0][0]
    shown = sorted(p for t, p in samples if start <= t - origin < end)
    if len(shown) < 2 or shown[0] <= 0 or shown[-1] - shown[0] < end - start - .25:
        raise RuntimeError("Incomplete presentation data. Keep the game visible on a 120 Hz display.")
    intervals = sorted((b - a) * 1000 for a, b in zip(shown, shown[1:]))
    fps = len(intervals) / (shown[-1] - shown[0])
    print(f"{start}-{end}s   {fps:.2f} FPS   {len(shown)} frames   "
          f"p99 {intervals[int(.99 * (len(intervals) - 1))]:.2f} ms   "
          f"max {intervals[-1]:.2f} ms   over 12 ms {sum(x > 12 for x in intervals)}")


def run(profile, metalfx=None):
    (profile / "disc").symlink_to(ROOT / "disc", target_is_directory=True)
    (profile / "settings.json").write_text('{"Muted":true}')
    options = ""
    if metalfx:
        options = (f"Metal.Spatial={metalfx != 'off'}\nMetal.Temporal={metalfx in ('temporal', 'fg')}\n"
                   f"Metal.FrameGeneration={metalfx == 'fg'}\n")
    (profile / "interface.ini").write_text(
        "[RecompOne]\nFullscreen=True\nVSync=True\ndisplay.fps=120\nHighStakes.UnlockAll=True\n" + options)
    scene = profile / "scene.log"
    env = dict(os.environ, NFS4_DATA_DIR=str(profile), NFS4_INPUT=INPUT,
               NFS4_RENDER_TRACE=str(scene), NFS4_METAL_TIMING="1")
    env.pop("MTL_DEBUG_LAYER", None)
    if metalfx in ("temporal", "fg"):
        env["NFS4_METALFX_TRACE"] = "1"
    log = profile / "game.log"
    with log.open("w") as output:
        with subprocess.Popen([GAME], cwd=profile, env=env, stdout=output, stderr=output) as process:
            try:
                process.wait(timeout=86)
            except subprocess.TimeoutExpired:
                pass  # The game keeps running after the scripted input ends.
            else:
                raise RuntimeError("Game exited early. " + log.read_text(errors="replace")[-800:])
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
    text = log.read_text(errors="replace")
    target = 60 if metalfx == "fg" else 120
    if ("[Race timing]" not in text or f"target {target}," not in text or not scene.exists()
            or "Native race scene loaded zTr06.grp" not in scene.read_text(errors="replace")
            or "command buffer failed" in text):
        raise RuntimeError("Expected a 120 FPS Metal race on Landstrasse.")
    samples = sorted((float(t), float(p)) for t, p in
                     re.findall(r"\[Metal timing\] ([0-9.]+) ([0-9.]+)", text))
    if not samples:
        raise RuntimeError("Missing Metal presentation timestamps. Rebuild the Mac app.")
    for line in text.splitlines():
        if "[Metal]" in line or "monitor refresh" in line:
            print(line)
    if metalfx in ("temporal", "fg"):
        start = samples[0][0]
        frames = sorted((float(t), kind) for kind, t in
                        re.findall(r"\[MetalFX present\] (real|generated) ([0-9.]+)", text)
                        if 45 <= float(t) - start < 82)
        generated = sum(kind == "generated" for _, kind in frames)
        real = len(frames) - generated
        if real < 100 or (metalfx == "fg" and (generated < .95 * real or generated > real + 1)) or (
                metalfx == "temporal" and generated):
            raise RuntimeError(f"Unexpected MetalFX presentation counts: {real} real, {generated} generated")
        print(f"45-82s   {real} rendered, {generated} generated frames presented")
    # Fixed windows relative to first submission, excluding menu and loading.
    for start, end in [(40, 45), (45, 82), (40, 82)]:
        report(samples, start, end)


if __name__ == "__main__":
    if not GAME.is_file() or not any((ROOT / "disc").glob("*.cue")):
        raise SystemExit("Build the Mac app and supply the project disc/ first.")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--metalfx", choices=("off", "spatial", "temporal", "fg"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="NFS4 pacing ") as folder:
        run(Path(folder).resolve(), args.metalfx)
