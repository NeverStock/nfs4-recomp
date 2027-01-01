"""Embed the UI in each executable, also for the single-file updater.

Use pixel runs at runtime so development builds do not need a new linker
dependency. The repository stores the same artwork as a compact zlib stream.
"""
import zlib
from pathlib import Path


def packetize(pixels):
    # Each control byte covers 1..128 pixels. High bit denotes a solid run.
    out = bytearray()
    n = len(pixels)
    i = 0
    while i < n:
        start = i
        i += 1
        if i < n and pixels[i] == pixels[start]:
            while i < min(start + 128, n) and pixels[i] == pixels[start]:
                i += 1
            out.append(127 + i - start)
            out.extend(pixels[start:start+1])
        else:
            while i < min(start + 128, n) and (i + 1 == n or pixels[i] != pixels[i+1]):
                i += 1
            out.append(i - start - 1)
            out.extend(pixels[start:i])
    return out


def generate_ui(output):
    raw = zlib.decompress(Path(__file__).with_name('portable.rgba.z').read_bytes())
    if len(raw) != 1024 * 1024 * 4:
        raise ValueError('Invalid handheld texture size')
    embed(output / 'portable_pixels.hpp', packetize(memoryview(raw).cast('I')))


def embed(dest, data):
    text = ''.join('"' + ''.join(f'\\x{x:02x}' for x in data[i:i+64]) + '"\n'
                   for i in range(0, len(data), 64))
    if not dest.exists() or dest.read_bytes() != text.encode('ascii'):
        dest.write_bytes(text.encode('ascii'))
