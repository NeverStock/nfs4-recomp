"""Measure jitter cancellation in the Windows GL/D3D12 bridge on the current GPU.

Run with x64 Python and a built Windows game directory:
    python tools/check_upscale_jitter.py build/win-x64

For each available provider, a stationary ramp is rasterized at 32 different
Halton offsets. Resetting history each frame prevents accumulation from hiding
a wrong sign. An intentionally inverted control must be substantially worse.
"""

import argparse
import ctypes as C
import math
import os
from pathlib import Path
import shutil
from statistics import pstdev
import subprocess
import sys
import tempfile


PROVIDERS = {3: "FSR 2", 4: "FSR 3", 5: "FSR 4", 6: "DLSS"}
DLLS = ("glfw3.dll", "nfs4-upscale.dll", "amd_fidelityfx_loader_dx12.dll",
        "amd_fidelityfx_upscaler_dx12.dll", "sl.interposer.dll", "sl.common.dll",
        "sl.dlss.dll", "nvngx_dlss.dll")


def launch(build):
    # The production loader looks next to the executable. Run a temporary
    # Python host alongside copies of the exact DLLs under test.
    home = Path(sys.base_prefix)
    with tempfile.TemporaryDirectory(prefix="nfs4-jitter-") as temp:
        work = Path(temp)
        for dll in DLLS:
            if (build / dll).is_file() or dll in DLLS[:2]:
                shutil.copyfile(build / dll, work / dll)
        for pattern in ("python.exe", "python*.dll", "vcruntime*.dll"):
            for binary in home.glob(pattern):
                shutil.copyfile(binary, work / binary.name)
        return subprocess.call([str(work / "python.exe"), "-B", "-s", str(Path(__file__).resolve()),
                                "--worker"], cwd=work, env=dict(os.environ, PYTHONHOME=str(home), PYTHONPATH=""))


def halton(index, base):
    value, step = -.5, 1 / base
    while index:
        index, digit = divmod(index, base)
        value += digit * step
        step /= base
    return value


def ramp(axis, displacement):
    row = []
    for x in range(64):
        t = max(.05, min(.95, .5 + (x + .5 - 32 - displacement) / 4))
        row.append([t, t, t, 1.])
    data = sum(row, []) * 64 if axis == 0 else sum((pixel * 64 for pixel in row), [])
    return (C.c_float * len(data))(*data)


def edge(samples):
    if all(map(math.isfinite, samples)) and samples[0] < .25 and samples[-1] > .75:
        for i in range(1, len(samples)):
            if samples[i] > .5:
                a, b = samples[i-1], samples[i]
                return i - 16.5 + (.5 - a) / (b - a)
    raise RuntimeError(f"Invalid ramp readback: {list(samples)}")


def measure(glfw, bridge):
    ptr, u, i, f = C.c_void_p, C.c_uint, C.c_int, C.c_float
    glfw.glfwGetProcAddress.restype = ptr

    def gl(name, result, *args):
        addr = glfw.glfwGetProcAddress(name.encode())
        if not addr:
            raise RuntimeError(f"Missing {name}")
        return C.WINFUNCTYPE(result, *args)(addr)

    print("GPU:", gl("glGetString", C.c_char_p, u)(0x1F01).decode(), flush=True)
    error = gl("glGetError", u)
    clear = gl("glClearTexImage", None, u, i, u, u, ptr)
    upload = gl("glTextureSubImage2D", None, u, i, i, i, i, i, u, u, ptr)
    read = gl("glGetTextureSubImage", None, u, i, i, i, i, i, i, i, u, u, i, ptr)
    red, rg, rgba, fp = 0x1903, 0x8227, 0x1908, 0x1406
    begin = bridge.nfs4_upscale_begin
    begin.argtypes = [i, u, u, u, u, C.POINTER(u)]
    end = bridge.nfs4_upscale_end
    end.argtypes = [f, f, f, f, i]
    mask = bridge.nfs4_upscale_modes()
    modes = [m for m in PROVIDERS if mask & (1 << m)]
    if not modes:
        raise RuntimeError("No temporal providers available. Check the DLLs, GPU, and drivers.")

    def positions(mode, axis, inverted):
        ids, line = (u * 4)(), (f * 32)()
        dx, dy = 1 - axis, axis
        for phase in range(1, 33):
            if not begin(mode, 640, 360, 1280, 720, ids):
                raise RuntimeError(f"{PROVIDERS[mode]} begin failed at phase {phase}")
            shift = halton(phase, 2 + axis)
            clear(ids[0], 0, rgba, fp, (f * 4)(.2, .2, .2, 1))
            clear(ids[1], 0, red, fp, (f * 1)(.95))
            clear(ids[2], 0, rg, fp, (f * 2)(0, 0))
            upload(ids[0], 0, 320-32, 180-32, 64, 64, rgba, fp, ramp(axis, shift))
            # The bridge takes sample position, opposite to raster displacement.
            sample = shift if inverted else -shift
            if not end(sample * dx, sample * dy, 16.667, 1.05, 1):
                raise RuntimeError(f"{PROVIDERS[mode]} end failed at phase {phase}")
            read(ids[3], 0, 640-16*dx, 360-16*dy, 0, 1+31*dx, 1+31*dy, 1,
                 red, fp, C.sizeof(line), line)
            code = error()
            if code:
                raise RuntimeError(f"OpenGL error {code:#x}")
            yield edge(line)

    failed = False
    for mode, name in PROVIDERS.items():
        if mode not in modes:
            print(f"{name}: unavailable", flush=True)
            continue
        for axis in (0, 1):
            normal = pstdev(positions(mode, axis, False))
            inverted = pstdev(positions(mode, axis, True))
            # Reversing jitter at 2x should move this edge with sigma ~1.15 px.
            # FSR 2.3.4 reconstructs a coarser ramp on the first frame (~0.48
            # px). Require at least a twofold improvement for every provider.
            ok = normal < .60 and inverted > .65 and normal < inverted / 2
            print(f"{name} {'XY'[axis]}: std={normal:.3f} px, inverted={inverted:.3f} px "
                  f"{'PASS' if ok else 'FAIL'}", flush=True)
            failed |= not ok
    return int(failed)


def worker():
    glfw = C.CDLL(str(Path.cwd() / "glfw3.dll"))
    bridge = C.CDLL(str(Path.cwd() / "nfs4-upscale.dll"))
    bridge.nfs4_upscale_shutdown.restype = None
    if not glfw.glfwInit():
        raise RuntimeError("GLFW initialization failed")
    try:
        glfw.glfwWindowHint(0x20004, 0)  # Invisible OpenGL 4.5 core context
        glfw.glfwWindowHint(0x22002, 4)
        glfw.glfwWindowHint(0x22003, 5)
        glfw.glfwWindowHint(0x22008, 0x32001)
        glfw.glfwCreateWindow.restype = C.c_void_p
        window = C.c_void_p(glfw.glfwCreateWindow(64, 64, b"Upscaling regression", None, None))
        if not window:
            raise RuntimeError("OpenGL 4.5 context unavailable")
        glfw.glfwMakeContextCurrent(window)
        try:
            return measure(glfw, bridge)
        finally:
            bridge.nfs4_upscale_shutdown()
            glfw.glfwDestroyWindow(window)
    finally:
        glfw.glfwTerminate()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", nargs="?", type=Path, default=Path(__file__).resolve().parents[1] / "build/win-x64")
    parser.add_argument("--worker", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if sys.platform != "win32" or C.sizeof(C.c_void_p) != 8:
        parser.error("Requires Windows x64 Python")
    sys.exit(worker() if args.worker else launch(args.build))
