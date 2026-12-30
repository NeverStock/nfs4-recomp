"""Summarize native desktop swap CSV or the Vita one-shot front-end log."""
import argparse
import csv
from dataclasses import dataclass
from itertools import groupby
import json
import math
from pathlib import Path


@dataclass(frozen=True)
class Sample:
    kind: str
    time: float
    tick: int
    decode_ms: float = 0.0
    blit_ms: float = 0.0
    model: bool = False


def read_samples(path):
    with path.open(encoding="utf-8-sig", errors="replace") as f:
        if f.readline().startswith("swap,publish,"):
            f.seek(0)
            for row in csv.DictReader(f):
                if None in row.values():
                    continue  # an interrupted write
                if int(row["width"]):
                    kind = "movie" if int(row["mode"]) == 0 else "transition"
                else:
                    kind = "menu" if int(row["mode"]) == 0 else "transition"
                yield Sample(kind, float(row["swap"]), int(row["tick"]), model=row.get("model") == "1")
        else:
            f.seek(0)
            last_wall = 0
            for line in f:
                if not line.startswith("Front "):
                    continue
                fields = line.split()[1:]
                if len(fields) != 12:
                    continue
                seq, frame, surface, begin, end, tick, flip, groups, decoded, cpu, blit, wall = map(int, fields)
                kind = "movie" if surface == 24 and cpu else "menu" if surface == 1 else "transition"
                yield Sample(kind, flip/1000, tick, cpu/1000, blit/1000, wall > last_wall)
                last_wall = wall


def percentile(values, q):
    if not values:
        return None
    values = sorted(values)
    rank = (len(values)-1)*q
    left = math.floor(rank)
    return round(values[left]+(rank-left)*(values[math.ceil(rank)]-values[left]), 3)


def summarize(samples):
    """Preserve every long gap, including loads. Never join different movies."""
    samples = list(samples)
    if len(samples) < 2:
        raise ValueError("At least two presentations are required")
    intervals = {"movie": [], "menu": [], "model": [], "transition": []}
    for a, b in zip(samples, samples[1:]):
        kind = b.kind if a.kind == b.kind else "transition"
        delta = b.time-a.time
        if delta < 0:
            raise ValueError("Out of order presentations or multiple launches")
        intervals[kind].append((delta, b.tick-a.tick))
        # Keep all menu intervals above, including the turntable entrance.
        # Never bridge two visits, a repeated wall count or a loading screen.
        if kind == "menu" and a.model and b.model:
            intervals["model"].append((delta, b.tick-a.tick))
    result = {}
    for kind, pairs in intervals.items():
        if not pairs:
            continue
        ms = [p[0] for p in pairs]
        times = [s for s in samples if (s.kind == kind or kind == "model" and s.model)]
        row = dict(intervals=len(ms), p05_ms=percentile(ms, .05), median_ms=percentile(ms, .5),
                   p95_ms=percentile(ms, .95), p99_ms=percentile(ms, .99), max_ms=round(max(ms), 3),
                   over_100ms=sum(v>100 for v in ms))
        if kind != "transition":
            if sum(ms):
                row["fps"] = round(len(ms)*1000/sum(ms), 3)
            target = 4 if kind == "movie" else 1
            row["other_tick_counts"] = sum(t != target for _, t in pairs)
            row["missed_ticks"] = sum(max(0, t - target) for _, t in pairs)
        if any(s.decode_ms for s in times):
            row["decode_median_ms"] = percentile([s.decode_ms for s in times if s.decode_ms], .5)
            row["decode_p95_ms"] = percentile([s.decode_ms for s in times if s.decode_ms], .95)
        if any(s.blit_ms for s in times):
            row["blit_median_ms"] = percentile([s.blit_ms for s in times if s.blit_ms], .5)
        result[kind] = row
    return result


def model_visits(samples, entry_intervals):
    """Split each visit at the same offset, sharing the boundary sample."""
    if entry_intervals < 1:
        raise ValueError("Entry needs at least one interval")
    visits = []
    for active, group in groupby(samples, key=lambda s: s.kind == "menu" and s.model):
        if not active:
            continue
        rows = list(group)
        visit = {"start_ms": round(rows[0].time, 3), "frames": len(rows)}
        if len(rows) > 1:
            visit["entry"] = summarize(rows[:entry_intervals+1])["model"]
        if len(rows) > entry_intervals+1:
            visit["rotation"] = summarize(rows[entry_intervals:])["model"]
        visits.append(visit)
    return visits


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("logs", type=Path, nargs="+")
    cli.add_argument("--start", type=float, default=0, help="first timestamp in seconds")
    cli.add_argument("--end", type=float, default=math.inf, help="exclusive end in seconds")
    cli.add_argument("--visits", type=int, metavar="ENTRY_INTERVALS",
                     help="split each model visit into entry and rotation at this interval")
    args = cli.parse_args()
    if args.visits is not None and args.visits < 1:
        cli.error("--visits requires a positive number of intervals")
    results = {}
    for path in args.logs:
        data = [s for s in read_samples(path) if args.start*1000 <= s.time < args.end*1000]
        result = summarize(data)
        if args.visits:
            result["visits"] = model_visits(data, args.visits)
        results[str(path)] = result
    print(json.dumps(results, indent=2, ensure_ascii=False))
