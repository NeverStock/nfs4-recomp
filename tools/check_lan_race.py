"""Check a real LAN 4 race using the Vita startup journal and the PC driver log."""
from pathlib import Path
import argparse
import json
import re
import statistics

TRACKS = {
    0: "Snowy Ridge", 2: "Dolphin Cove", 3: "Route Adonf", 4: "Kindiak Park",
    5: "Celtic Ruins", 6: "Landstrasse", 7: "Durham Road", 8: "Raceway 2",
    9: "Raceway", 10: "Raceway 3",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def values(text, pattern):
    return [tuple(map(int, row)) for row in re.findall(pattern, text)]


def read_driver(text, vita):
    name = "Vita" if vita else "PC"
    pair = re.findall(r"\[LAN\] paired (\w+) with (\w+)", text)
    setup = values(text, r"\[LAN\] setup track (\d+) flags (\d+) grid (\d+) car (\d+) vs (\d+)")
    palettes = values(text, r"\[LAN\] palettes (\d+) vs (\d+)")
    require(len(pair) == len(setup) == len(palettes) == 1, name + " pairing/setup")
    states = list(map(int, re.findall(r"\[LAN\] status (\d+)", text)))
    require(states and states[0] in (1, 2) and 6 in states and not set(states) & {7, 8, 9}, name + " session lost")
    require((setup[0][2], states[0]) in ((2, 1), (1, 2)), name + " starting position")
    if vita:
        require("Native VITA gxm surface 960 x 544" in text, "Vita resolution")
        require(re.search(r"Full race finish scene \d+ laps 2/2 state 2", text), "Vita did not finish")
        require(re.search(r"Full race results scene \d+ frames 60\b", text), "Vita results missing")
        audits = values(text, r"packets=(\d+) OT=(\d+) clears=(\d+) arenaWrites=(\d+) orderWrites=(\d+)")
    else:
        require(re.search(r"\[matrix\] finish after \d+ race frames, laps 2/2", text), "PC did not finish")
        require("[matrix] done after 130 result frames" in text, "PC results missing")
        audits = values(text, r"\[Draw audit\] arena writes (\d+), order writes (\d+), table clears (\d+), submitted packets (\d+)")
    require(audits and not any(any(row) for row in audits), name + " native draw audit")
    ticks = values(text, r"\[LAN\] tick (\d+) rx (\d+) seq (\d+) own (-?\d+) (-?\d+) peer (-?\d+) (-?\d+) speed (-?\d+) (-?\d+) laps (\d+) (\d+)")
    require(ticks and ticks[-1][1] > 500, name + " traffic")
    require(any(row[-2:] == (1, 1) or row[-2:] in ((1, 2), (2, 1)) for row in ticks), name + " laps")
    require(any(abs(row[7]) > 5 and abs(row[8]) > 5 for row in ticks), name + " motion")
    end = values(text, r"\[LAN\] local result (\d+) first (\d+)")
    require(len(end) == 1 and 0 < end[0][1] < end[0][0], name + " timer")
    return dict(pair=pair[0], setup=setup[0], palettes=palettes[0], received=ticks[-1][1],
                timer=end[0], remote=values(text, r"\[LAN\] peer result \d+ -> (\d+) first (\d+)"),
                host=states[0] == 1, audits=len(audits))


def performance(text):
    windows = [(float(t), int(n)) for t, n in re.findall(r"Race ([\d.]+) s: (\d+) distinct native scenes", text)]
    io = values(text, r"\[LAN\] io (\d+) peak (\d+) paced (\d+) lead (\d+) contacts (\d+) confirmed (\d+) applied (\d+)")
    elapsed = values(text, r"Full race display scenes \d+-\d+ intervals (\d+) us (\d+) peak (\d+) skipped (\d+) same (\d+)")
    require(len(elapsed) == 1 and windows and io, "missing presentation or network timing")
    intervals, us, peak, skipped, same = elapsed[0]
    main = list(map(float, re.findall(r"CPU 300 frames main ([\d.]+) ms/frame", text)))
    drive = [tuple(map(float, row)) for row in re.findall(
        r"Driving 300 frame intervals [^\n]+?median/p95/p99/max ([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+) ms, skipped vblanks (\d+), same vblank (\d+)", text)]
    return dict(drive_samples=300*len(drive), drive_skipped=int(sum(r[4] for r in drive)),
                worst_p99_ms=max((r[2] for r in drive), default=None),
                worst_drive_ms=max((r[3] for r in drive), default=None),
                intervals=intervals, elapsed_us=us, fps=round(intervals*1e6/us, 3),
                slowest_window=round(min(n/t for t, n in windows), 2),
                first_10=round(sum(n for t, n in windows[:10])/sum(t for t, n in windows[:10]), 3),
                peak_ms=peak/1000, skipped=skipped, same=same,
                main_ms=round(statistics.mean(main), 3) if main else None,
                mean_io_us=round(statistics.mean(row[0] for row in io)/512, 1),
                peak_io_us=max(row[1] for row in io), max_lead=max(row[3] for row in io),
                pacing_us=sum(row[2] for row in io))


def verify(vita, pc, track):
    a, b = read_driver(vita, True), read_driver(pc, False)
    require(a["pair"] == b["pair"][::-1] and a["host"] != b["host"], "different sessions")
    require(a["setup"][:2] == b["setup"][:2] and a["setup"][0] == track, "track or flags")
    require(a["setup"][3:] == b["setup"][3:][::-1] and a["palettes"] == b["palettes"][::-1], "car or colour")
    for driver, peer in ((a, b), (b, a)):
        require(all(v == peer["timer"] for v in driver["remote"]), "remote timer mismatch")
    host, guest = (vita, pc) if a["host"] else (pc, vita)
    contacts = values(host, r"\[LAN\] contact (\d+) tick (\d+) guest velocity (-?\d+) (-?\d+)")
    resolved = values(guest, r"\[LAN\] resolved (\d+) tick (\d+) velocity (-?\d+) (-?\d+)")
    ack = values(host, r"\[LAN\] ack (\d+) tick (\d+)")
    require(not re.search(r"\[LAN\] (contact|ack) ", guest) and "[LAN] resolved " not in host, "authority")
    issued = {r[0]: r[2:] for r in contacts}
    require([r[0] for r in contacts] == list(range(1, len(contacts) + 1)), "contact sequence")
    require([r[0] for r in ack] == sorted(set(r[0] for r in ack)), "acknowledgement sequence")
    seen = [r[0] for r in resolved]
    require(seen == sorted(set(seen)) and set(seen) <= issued.keys(), "repeated or unknown correction")
    if contacts:
        require(ack and seen and ack[-1][0] == seen[-1] == contacts[-1][0], "last contact unconfirmed")
    require({r[0] for r in ack} <= set(seen), "unmatched ACK")
    # Queued samples can collapse to the newest state. An updated retry
    # includes subsequent host integration, so its velocity can differ.
    return dict(track=track, name=TRACKS[track], host="Vita" if a["host"] else "PC",
                vita=a, pc=b, contacts=len(contacts), applied=len(resolved),
                first_velocity_matches=sum(issued[r[0]] == r[2:] for r in resolved),
                last_ack=ack[-1][0] if ack else 0, display=performance(vita))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("track", type=int, choices=TRACKS)
    p.add_argument("vita", type=Path)
    p.add_argument("pc", type=Path)
    args = p.parse_args()
    print(json.dumps(verify(args.vita.read_text(encoding="utf8", errors="replace"),
                            args.pc.read_text(encoding="utf8", errors="replace"), args.track), indent=2))
