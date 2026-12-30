"""Locate track faces stretched by 16-bit camera-relative coordinate wrapping."""

import argparse
import csv
from dataclasses import dataclass
from itertools import combinations
import math
from pathlib import Path
import re
import struct


TRACK_NAMES = {
    0: "Snowy Ridge", 2: "Dolphin Cove", 3: "Route Adonf", 4: "Kindiak Park",
    5: "Celtic Ruins", 6: "Landstrasse", 7: "Durham Road", 8: "Raceway 2",
    9: "Raceway", 10: "Raceway 3",
}
TRACK_FILE = re.compile(r"ZTR(\d{2})[NSW]?\.GRP", re.IGNORECASE)
LIMIT = 40000
HEADER = struct.Struct("<4I")


def track_files(path, pattern=TRACK_FILE):
    if path.suffix.lower() == ".grp":
        yield path.name.upper(), path.read_bytes()
        return

    with path.open("rb") as disc:
        def extent(first_sector, length):
            data = bytearray()
            for sector in range(first_sector, first_sector + (length + 2047) // 2048):
                disc.seek(sector * 2352 + 24)
                data.extend(disc.read(2048))
            if len(data) < length:
                raise ValueError("Truncated disc extent")
            return data[:length]

        pvd = extent(16, 2048)
        if pvd[:7] != b"\x01CD001\x01":
            raise ValueError("Expected a raw Mode 2 game BIN or an extracted ZTR*.GRP")
        root = extent(struct.unpack_from("<I", pvd, 158)[0], struct.unpack_from("<I", pvd, 166)[0])
        pos = 0
        while pos < len(root):
            length = root[pos]
            if length == 0:
                pos = (pos // 2048 + 1) * 2048
                continue
            entry = root[pos:pos + length]
            name = entry[33:33 + entry[32]].decode("latin1").split(";")[0]
            if pattern.fullmatch(name):
                yield name, extent(struct.unpack_from("<I", entry, 2)[0], struct.unpack_from("<I", entry, 10)[0])
            pos += length


def children(group):
    _, size, _, count = HEADER.unpack_from(group)
    pos = HEADER.size
    for _ in range(count):
        kind, length, _, _ = HEADER.unpack_from(group, pos)
        if length < HEADER.size or pos + length > size:
            raise ValueError("Invalid track group length")
        yield kind, group[pos:pos + length]
        pos += length
    if pos != size or size != len(group):
        raise ValueError("Incomplete track group")


def payload(group):
    return group[HEADER.size:]


def bounds(points):
    return tuple((min(axis), max(axis)) for axis in zip(*points))


def diagonal(points):
    return max(math.dist(a, b) for a, b in combinations(points, 2))


def crosses_boundary(intervals, offset):
    return any((lo + delta + 32768) // 65536 != (hi + delta + 32768) // 65536
               for (lo, hi), delta in zip(intervals, offset))


def terrain_faces(model):
    parts = dict(children(model))
    counts = struct.unpack_from("<12H", payload(parts[27]))
    for kind, table, count in ((25, 24, counts[6] + counts[7]), (40, 39, counts[8]),
                               (41, 39, counts[9]), (26, 24, None), (37, 24, None)):
        if kind not in parts:
            continue
        vertices = list(struct.iter_unpack("<hhh2x", payload(parts[table])))
        buf = payload(parts[kind])
        if count is not None:
            for face in range(count):
                indices = struct.unpack_from("<2x4B", buf, face * 6)
                yield kind, face, [vertices[i] for i in indices]
            continue
        pos = face = 0
        for _ in range(HEADER.unpack_from(parts[kind])[3]):
            a, b, length, stride = struct.unpack_from("<4B", buf, pos)
            if stride < 4 + 2 * length or pos + stride > len(buf):
                raise ValueError("Invalid track strip")
            for j in range(length):
                yield kind, face, [vertices[i+j] for i in (a, a+1, b, b+1)]
                face += 1
            pos += stride


@dataclass
class Chunk:
    origin: tuple
    neighbors: list
    faces: list
    bounds: tuple


def audit(name, data, writer):
    match = TRACK_FILE.fullmatch(name)
    if not match:
        raise ValueError(f"Expected a ZTR track filename, got {name}")
    track_id = int(match[1])
    roots = list(children(memoryview(data)))
    tables = dict(roots)
    origins = list(struct.iter_unpack("<3i", payload(tables[32])))
    centers = list(struct.iter_unpack("<3i20x", payload(dict(children(tables[33]))[15])))
    models = [group for kind, group in roots if kind == 29]
    if len(models) != len(origins) or len(models) != (len(centers) + 7) // 8:
        raise ValueError(f"Inconsistent chunk table in {name}")
    chunks = []
    for origin, model in zip(origins, models):
        sections = dict(children(model))
        faces = [(kind, face, points, bounds(points))
                 for kind, face, points in terrain_faces(sections[23])]
        n = min(36, HEADER.unpack_from(sections[4])[3])
        entries = struct.unpack_from(f"<{n}H", payload(sections[4]))
        neighbors = sorted({e & 1023 for e in entries if not (e & 0x2800) and (e & 1023) < len(models)})
        box = bounds([p for _, _, points, _ in faces for p in points]) if faces else ()
        chunks.append(Chunk(origin, neighbors, faces, box))

    locations = 0
    for index, camera in enumerate(centers):
        camera_chunk = index // 8
        found = False
        for chunk_id in chunks[camera_chunk].neighbors:
            mesh = chunks[chunk_id]
            relative = tuple(a - b for a, b in zip(mesh.origin, camera))
            # xzsquaredist32 takes camera minus chunk before the signed shift.
            x, _, z = (-v >> 12 for v in relative)
            far = 4 * 0xCEA40
            if track_id in (8, 9, 10) and (camera_chunk < 5 or camera_chunk > len(chunks) - 5):
                far = 0x1FA40
            if ((x*x) >> 6) + ((z*z) >> 6) > far:
                continue
            offset = tuple(v >> 10 for v in relative)
            if not crosses_boundary(mesh.bounds, offset):
                continue
            for kind, face, points, box in mesh.faces:
                if not crosses_boundary(box, offset):
                    continue
                wrapped = [tuple((p + delta + 32768) % 65536 - 32768 for p, delta in zip(v, offset))
                           for v in points]
                old, fixed = diagonal(wrapped), diagonal(points)
                if old > LIMIT and fixed < LIMIT:
                    found = True
                    writer.writerow((name, TRACK_NAMES.get(track_id, str(track_id)), index, len(centers),
                                     round(100 * index / len(centers), 2), chunk_id, kind, face,
                                     round(old, 1), round(fixed, 1)))
        locations += int(found)
    return sum(len(c.faces) for c in chunks), locations


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=
        "Samples every route center before visibility and LOD selection. CSV IDs are zero based.")
    parser.add_argument("input", type=Path, help="USA game BIN or one extracted ZTR*.GRP")
    parser.add_argument("--csv", required=True, type=Path, help="output CSV, one row per matching face and camera")
    options = parser.parse_args()
    if options.input.resolve() == options.csv.resolve():
        parser.error("Input and output must be different files")
    with options.csv.open("w", encoding="utf-8", newline="") as dest:
        writer = csv.writer(dest)
        writer.writerow(("asset", "track", "camera_slice", "total_slices", "slice_percent",
                         "mesh_chunk", "group_id", "face_id", "old_diagonal", "fixed_diagonal"))
        found = False
        for name, data in track_files(options.input):
            faces, locations = audit(name, data, writer)
            print(f"{name}: {faces} faces, {locations} candidate camera positions")
            found = True
        if not found:
            parser.error("No ZTR track geometry found")


if __name__ == "__main__":
    main()
