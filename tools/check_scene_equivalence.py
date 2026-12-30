"""Compare native desktop geometry for all variants on a local game disc.

No graphics context or car data is required. Hash the unlinked PSH mesh,
texture uploads and draw calls, including matrices and vertex colors. Test
game-linked textures, vehicle materials and animated UVs in the game.
"""
import argparse
import ctypes as c
from hashlib import sha256
import json
from pathlib import Path
import re
import struct

from audit_track_polygons import TRACK_FILE, children, payload, track_files

U, I, Ptr, Handle = c.c_uint32, c.c_int32, c.c_void_p, c.c_size_t
Float, Text = c.c_float, c.c_char_p
CF = c.CFUNCTYPE
ASSETS = re.compile(r"ZTR\d\d[NSW]?(?:\.GRP|0\.PSH)|ZSFX(?:4W?)?\.PSH", re.I)


class Callbacks(c.Structure):
    _fields_ = [
        ("texture", CF(Handle)),
        ("upload", CF(None, Handle, I, I, I, I, Ptr)),
        ("mesh", CF(Handle, Ptr, U, Ptr, U)),
        ("release", CF(None, Handle)),
        ("draw", CF(None, Handle, Handle, U, U, U, I, I, Ptr, Ptr, U, Float, Float)),
        ("read_file", CF(U, Text, Ptr, U)),
        ("log", CF(None, Text)),
    ]


def measure(library, files):
    dll = c.CDLL(str(library.resolve()))
    dll.nfs4_scene_init_v4.argtypes = [c.POINTER(Callbacks)]
    dll.nfs4_scene_init_v4.restype = dll.nfs4_scene_reset.restype = None
    dll.nfs4_scene_load_v4.argtypes = [Ptr, U, Ptr, Text, U, U]
    dll.nfs4_scene_view_slot_v3.argtypes = [Ptr, U, U, U, Float, Float, Float, Ptr, U, Ptr]
    dll.nfs4_scene_draw_slot.argtypes = [Ptr, U, Ptr, I, U]
    dll.nfs4_scene_draw_slot.restype = None
    dll.nfs4_scene_objects_v1.argtypes = [U, Ptr, U]
    dll.nfs4_scene_objects_v1.restype = U
    ram = c.create_string_buffer(2 << 20)
    vram = c.create_string_buffer(1 << 20)
    # Dummy object definitions exercise the same lookup as live props.
    struct.pack_into("<I", ram, 0x13e7bc, 0x80030000)
    for index in range(4096):
        struct.pack_into("<I", ram, 0x30000 + index * 4, 0x80040000 + index * 4)
    # The first object is fixed. The second has a different rotation and light.
    records = (I * 28)()
    for k, light in enumerate((-1, 1)):
        records[k * 14] = 0x80040000
        records[k * 14 + 1] = light
    records[5:14] = (65536, 0, 0, 0, 65536, 0, 0, 0, 65536)
    records[19:28] = (0, 0, 65536, 0, 65536, 0, -65536, 0, 0)
    errors = []

    # Keep the test deterministic without depending on a saved game. Alternate
    # daylight with fog and a lamp covering the two transformed objects.
    fog = (I * 6)(1536, 2048, 3072, -96, 14000000, 2048)
    struct.pack_into("<I", ram, 0x13db0c, 0x80050000)
    for index in range(65536):
        struct.pack_into("<I", ram, 0x50000 + 4 * index, (index * 0x5723cf) & 0xffffff)
    struct.pack_into("<I", ram, 0x110574, 0x80004000)
    struct.pack_into("<I", ram, 0x110ca0, 0x80004000)
    struct.pack_into("<B", ram, 0x4447, 2)
    struct.pack_into("<9i", ram, 0x110128, 65536, 0, 0, 0, 65536, 0, 0, 0, 65536)
    struct.pack_into("<I", ram, 0x13ed20, 0x80010000)
    struct.pack_into("<I", ram, 0x13ed28, 0x80090000)
    struct.pack_into("<h", ram, 0x13ed10, -32)
    ram[0x10000:0x11000] = bytes(range(16)) * 256
    ram[0x90000:0xd0000] = bytes(range(256)) * 1024
    view, context = 0x1000, 0x2000
    log, results = [], {}

    def texture():
        stats["pages"] += 1
        return stats["pages"]

    def upload(page, x, y, width, height, pixels):
        atlas.update(struct.pack("<5I", page, x, y, width, height))
        atlas.update(c.string_at(pixels, width * height * 4))
        stats["texels"] += width * height

    def mesh(points, nv, elements, ni):
        geometry.update(struct.pack("<II", nv, ni))
        geometry.update(c.string_at(points, nv * 36))
        geometry.update(c.string_at(elements, ni * 2))
        stats["vertices"] += nv
        stats["indices"] += ni
        return 1

    def read(name, target, capacity):
        data = files.get(name.decode().upper())
        if not data:
            return 0
        if target:
            if capacity < len(data):
                return 0
            c.memmove(target, data, len(data))
        return len(data)

    def draw(page, handle, first, start, count, flags, blend, basis, colors, size, near, scale):
        try:
            commands.update(struct.pack("<5I2iI2f", page, handle, first, start, count, flags,
                                        blend, size, near, scale))
            commands.update(c.string_at(basis, 64))
            commands.update(c.string_at(colors, size * 4))
            stats["draws"] += 1
        except Exception as error:
            # ctypes cannot propagate callback exceptions into the caller.
            errors.append(error)

    args = (texture, upload, mesh, lambda _: None, draw, read, log.append)
    callbacks = Callbacks(*(t(fn) for (_, t), fn in zip(Callbacks._fields_, args)))
    dll.nfs4_scene_init_v4(c.byref(callbacks))
    for name, raw in sorted(files.items()):
        if not TRACK_FILE.fullmatch(name):
            continue
        log.clear()
        geometry, atlas, chunks, commands = sha256(), sha256(), sha256(), sha256()
        stats = dict(pages=0, texels=0, vertices=0, indices=0, views=0, visible=0, draws=0)
        props = 0
        try:
            if not dll.nfs4_scene_load_v4(ram, len(ram), vram, name.encode(), 0, 0):
                raise ValueError((name, log[-3:]))
            tables = dict(children(memoryview(raw)))
            centers = list(struct.iter_unpack("<3i20x", payload(dict(children(tables[33]))[15])))
            state = (U * (1 + 2 * 65536))()
            for i, position in enumerate(centers[::8]):
                struct.pack_into("<3i", ram, view + 8, *position)
                struct.pack_into("<4I", ram, context + 0x88, i, 0xffffffff, 16000, 60000)
                for cosine, sine in ((1, 0), (0, 1), (-1, 0), (0, -1)):
                    x, z = cosine * 65536, sine * 65536
                    struct.pack_into("<9i", ram, view + 0x44, x, 0, z, 0, 65536, 0, -z, 0, x)
                    slot = int(sine != 0)
                    struct.pack_into("<I", ram, view, slot)
                    struct.pack_into("<I", ram, 0x13ed08, slot)
                    struct.pack_into("<3i", ram, 0x40a0, *position)
                    ok = dll.nfs4_scene_view_slot_v3(ram, len(ram), view, context, 256, 160, 120, state, slot, fog)
                    if not ok or state[0] >= len(state):
                        raise ValueError((name, i, "invalid view"))
                    chunks.update(c.string_at(state, 4 * (1 + state[0])))
                    stats["views"] += 1
                    stats["visible"] += state[0]
                    records[2:5] = position
                    records[16:19] = tuple(a + b for a, b in zip(position, (4096, 0, -10240)))
                    added = dll.nfs4_scene_objects_v1(slot, records, 2)
                    if added not in (0, 2):
                        raise ValueError((name, "incomplete object pair"))
                    props += added
                    commands.update(struct.pack("<II", stats["views"], added))
                    dll.nfs4_scene_draw_slot(ram, len(ram), vram, slot, slot)
                    if errors:
                        raise errors[0]
            if not all(stats.values()):
                raise ValueError((name, stats))
            results[name] = dict(**stats, geometry=geometry.hexdigest(), atlas=atlas.hexdigest(),
                                 visibility=chunks.hexdigest(), objects=props,
                                 commands=commands.hexdigest())
        finally:
            dll.nfs4_scene_reset()
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--report", type=Path)
    a = parser.parse_args()
    if a.reference.samefile(a.candidate):
        parser.error("Choose distinct renderer libraries")
    files = {name.upper(): bytes(raw) for name, raw in track_files(a.disc, ASSETS)}
    before, after = (measure(lib, files) for lib in (a.reference, a.candidate))
    if a.report:
        a.report.write_text(json.dumps(dict(reference=before, candidate=after), indent=2), encoding="utf-8")
    different = [key for key in before if before[key] != after.get(key)]
    if different or not before:
        raise SystemExit(f"Missing or changed scenes: {different}")
    print("PASS", len(before), "scenes", sum(s["views"] for s in before.values()), "views",
          sum(s["vertices"] for s in before.values()), "vertices,",
          sum(s["draws"] for s in before.values()), "draws, atlas images, indices and visibility")
