"""Check the packaged arm64 game with an isolated Test Drive or LAN tests."""
import argparse
import ctypes
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile
import time

root = Path(__file__).resolve().parents[1]
bundle = root / "build/osx-arm64/Need for Speed 4꞉ High Stakes.app"
exe = bundle / "Contents/MacOS/nfs4"


def verify():
    subprocess.run(["codesign", "--verify", "--strict", "--deep", bundle], check=True)
    subprocess.run(["lipo", "-verify_arch", "arm64", exe], check=True)
    for library in ("libnfs4-metal.dylib", "libnfs4-renderer.dylib"):
        subprocess.run(["lipo", "-verify_arch", "arm64", exe.parent / library], check=True)


def lan():
    # Test the signed renderer in place. The shared scripts copy it into
    # temporary directories to give each driver an independent LAN session.
    if platform.machine() != "arm64":
        sys.exit("Use arm64 Python to load the Mac renderer.")
    renderer = exe.parent / "libnfs4-renderer.dylib"
    for name in ("check_lan_group", "check_lan_traffic", "check_lan_traffic_motion", "check_lan_pursuit"):
        subprocess.run([sys.executable, "-IB", root / "tools" / (name + ".py"), renderer],
                       check=True, timeout=120)
    print("PASS packaged LAN menu, four drivers, traffic and Hot Pursuit.")


def display_mode():
    # Record the actual display mode independently of GLFW and the game.
    cg = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
    cg.CGDisplayCopyDisplayMode.restype = ctypes.c_void_p
    mode = ctypes.c_void_p(cg.CGDisplayCopyDisplayMode(cg.CGMainDisplayID()))
    if not mode.value:
        raise RuntimeError("Missing main display mode")
    try:
        return (cg.CGDisplayModeGetIODisplayModeID(mode), cg.CGDisplayModeGetWidth(mode),
                cg.CGDisplayModeGetHeight(mode), cg.CGDisplayModeGetPixelWidth(mode),
                cg.CGDisplayModeGetPixelHeight(mode))
    finally:
        cg.CGDisplayModeRelease(mode)


def race(folder, fullscreen=False, metalfx=None):
    trace, log = folder / "scene.log", folder / "host.log"
    (folder / "settings.json").write_text('{"Muted":true}')
    (folder / "disc").symlink_to(root / "disc", target_is_directory=True)
    options = ["[RecompOne]"]
    if fullscreen:
        before = display_mode()
        # Reproduce saved legacy pixel dimensions on a HiDPI desktop.
        options += ["Fullscreen=True", f"FullscreenWidth={before[3]}", f"FullscreenHeight={before[4]}"]
    if metalfx:
        options.append(f"Metal.Spatial={metalfx != 'off'}")
        if metalfx in ("temporal", "fg"):
            options += ["Metal.Temporal=True", f"Metal.FrameGeneration={metalfx == 'fg'}",
                        "VSync=True", "display.fps=120"]
    if len(options) > 1:
        (folder / "interface.ini").write_text("\n".join(options) + "\n")
    steps = [f"{i}:{'cross' if i % 2 else 'start'}" for i in range(2, 11)]
    steps.extend(f"{i}:cross" for i in range(11, 32, 2))
    steps.extend(["33:triangle", "35:cross:9000"])
    env = dict(os.environ, NFS4_DATA_DIR=str(folder), NFS4_RENDER_TRACE=str(trace),
               NFS4_INPUT=",".join(steps), NFS4_NATIVE_SCENE="0", MTL_DEBUG_LAYER="1")
    env.pop("DOTNET_ROOT", None)
    env["NFS4_METALFX_TRACE"] = "1"
    for args in (["--renderer=ps1"], ["--renderer", "ps1"]):
        rejected = subprocess.run([exe, *args], cwd=folder, env=env, capture_output=True, text=True, timeout=10)
        if rejected.returncode != 2 or "Only the native renderer is supported." not in rejected.stderr:
            raise RuntimeError(f"Unexpected result for {args}: {rejected.returncode} {rejected.stderr}")
    with log.open("w") as output:
        proc = subprocess.Popen([exe], cwd=folder, stdout=output, stderr=subprocess.STDOUT, env=env)
        try:
            report = ""
            deadline = time.monotonic() + 85
            while time.monotonic() < deadline and proc.poll() is None:
                time.sleep(0.5)
                report = trace.read_text(errors="replace") if trace.exists() else ""
                if "Native race scene frame 600:" in report and "t=35s" in log.read_text(errors="replace"):
                    break
            output_log = log.read_text(errors="replace")
            scaled = re.search(r"\[MetalFX\] Spatial (\d+)x(\d+) -> (\d+)x(\d+)", output_log)
            if metalfx == "on" and not scaled:
                raise RuntimeError("Expected a MetalFX upscale. Use a supported GPU and a larger window.")
            if metalfx == "off" and "[MetalFX]" in output_log:
                raise RuntimeError("MetalFX was requested while disabled")
            if metalfx in ("temporal", "fg"):
                # A loading frame may use Spatial before the first 3D view.
                scaled = re.search(r"\[MetalFX\] Temporal (\d+)x(\d+) -> (\d+)x(\d+), frame generation (on|off)", output_log)
                activity = re.findall(r"real=(\d+) generated=(\d+) resets=\d+ hud=(\d+)", output_log)
                if not scaled or not any(int(n) >= 120 and hud == "1" for n, _, hud in activity):
                    raise RuntimeError("Missing active temporal race or HUD separation")
                generated = max(int(count) for _, count, _ in activity)
                if (metalfx == "fg" and generated < 100) or (metalfx == "temporal" and generated):
                    raise RuntimeError(f"Unexpected generated frame count {generated}")
            if scaled:
                iw, ih, ow, oh = map(int, scaled.groups()[:4])
                if iw > ow or ih > oh or (iw, ih) == (ow, oh):
                    raise RuntimeError("Invalid MetalFX size " + scaled[0])
                if fullscreen and (ow, oh) != before[3:]:
                    raise RuntimeError("MetalFX did not target the full screen " + scaled[0])
                print("PASS:", scaled[0])
            if fullscreen:
                _, w, h, pw, ph = before
                if (display_mode() != before or f"{w}x{h} pt, {pw}x{ph} px" not in output_log
                        or "full True, linear Display P3" not in output_log):
                    raise RuntimeError("Unexpected display mode or framebuffer: " + output_log[:1500])
                print(f"PASS: full screen {pw}x{ph}, unchanged macOS display mode {before[0]}.")
            if (proc.poll() is not None or "[Metal]" not in output_log or "[Renderer] native" not in output_log
                    or "Native race scene frame 600:" not in report or "Native race scene loaded" not in report
                    or not re.search(r"HUD [1-9]\d*, world [1-9]", output_log)
                    or "legacy order packets 0" not in output_log or "[Race timing]" not in output_log
                    or str(folder / "packs") not in output_log or not (folder / "carda.sav").exists()
                    or re.search(r"command buffer failed|validation error|unhandled exception", output_log, re.I)):
                raise RuntimeError(output_log[-4000:] + "\n" + report[-1000:])
            for line in (output_log + "\n" + report).splitlines():
                if "[Metal]" in line or "Native race scene loaded" in line or "[Race timing]" in line:
                    print(line)
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
    if fullscreen and display_mode() != before:
        raise RuntimeError("Display mode changed on exit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, default=bundle, help="Path to a signed game .app")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--fullscreen", action="store_true", help="Check native full-screen pixels and system scaling")
    mode.add_argument("--lan", action="store_true", help="Test LAN on UDP 7614-7617 without the disc or a display")
    parser.add_argument("--metalfx", choices=("on", "off", "temporal", "fg"), help="Test Spatial, no scaling, Temporal or Temporal with frame generation")
    args = parser.parse_args()
    bundle = args.app.resolve()
    exe = bundle / "Contents/MacOS/nfs4"
    if not exe.is_file():
        sys.exit("Build the Mac app first or specify --app.")
    if not args.lan and not any((root / "disc").glob("*.cue")):
        sys.exit("Supply a CUE in the project disc/ first.")
    verify()
    if args.lan:
        lan()
        sys.exit(0)
    with tempfile.TemporaryDirectory(prefix="NFS4 Metal ") as temporary:
        folder = Path(temporary).resolve()
        quit_test = folder / "check-quit"
        lib = exe.parent
        subprocess.run(["xcrun", "clang++", "-std=c++17", "-mmacosx-version-min=14.0", "-fobjc-arc",
                        "-framework", "AppKit", root / "macos/check_quit.mm", f"-L{lib}", "-lnfs4-metal",
                        f"-Wl,-rpath,{lib}", "-o", quit_test], check=True)
        subprocess.run([quit_test], env=dict(os.environ, MTL_DEBUG_LAYER="1"), check=True)
        test = folder / "check-display"
        subprocess.run(["xcrun", "clang++", "-std=c++17", "-mmacosx-version-min=14.0", "-fobjc-arc",
                        "-framework", "Metal", "-framework", "Foundation", root / "macos/check_display.mm",
                        "-o", test], check=True)
        subprocess.run([test, bundle / "Contents/Resources/Nfs4.metal"], check=True)
        spatial = folder / "check-spatial"
        subprocess.run(["xcrun", "clang++", "-std=c++17", "-mmacosx-version-min=14.0", "-fobjc-arc",
                        "-framework", "Metal", "-framework", "MetalFX", "-framework", "Foundation",
                        root / "macos/check_spatial.mm", "-o", spatial], check=True)
        subprocess.run([spatial], env=dict(os.environ, MTL_DEBUG_LAYER="1"), check=True)
        temporal = folder / "check-temporal"
        subprocess.run(["xcrun", "clang++", "-std=c++17", "-mmacosx-version-min=14.0", "-fobjc-arc",
                        "-framework", "Metal", "-framework", "MetalFX", "-framework", "Foundation",
                        "-framework", "QuartzCore", root / "macos/check_temporal.mm", "-o", temporal], check=True)
        subprocess.run([temporal, bundle / "Contents/Resources/Nfs4.metal"],
                       env=dict(os.environ, MTL_DEBUG_LAYER="1"), check=True)
        race(folder, args.fullscreen, args.metalfx)
    verify()
    print("PASS: native Metal, race scene, HUD, separate saves and bundle signature.")
