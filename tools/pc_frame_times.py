"""Summarize application frame intervals logged by NFS4_RENDER_TRACE."""
import argparse
import json
import re
import statistics
from pathlib import Path

TIMING = re.compile(
    r'^\[Race timing\] sources (\d+), shown (\d+), intermediate (\d+), skipped (\d+), '
    r'matched (\d+)/(\d+), elapsed ([\d.]+) ms, target (\d+), p95 ([\d.]+), p99 ([\d.]+), max ([\d.]+)$',
    re.MULTILINE)
LONG = re.compile(
    r'^\[Long frame\] at ([\d.]+) gap ([\d.]+) source ([-\d.]+) queued ([-\d.]+) before ([-\d.]+) '
    r'draw ([-\d.]+) wait ([-\d.]+) swap ([-\d.]+) mix (\w+) skip (\d+) gc (\d+)', re.MULTILINE)
OUTPUT = re.compile(
    r'^\[Output phases\] at ([\d.]+) visibility ([\d.]+) jobs ([\d.]+) events ([\d.]+) '
    r'acquire ([\d.]+) idle ([\d.]+) replay ([\d.]+) recycle ([\d.]+)', re.MULTILINE)


def summarize(log):
    rows = [tuple(map(float, row)) for row in TIMING.findall(log)]
    if not rows:
        raise ValueError('No complete 120-source-frame windows')
    rates = {int(row[7]) for row in rows}
    if len(rates) != 1:
        raise ValueError(f'Display target changed during measurement: {rates}')
    elapsed = sum(row[6] for row in rows)
    if any(row[6] <= 0 for row in rows):
        raise ValueError('Invalid sample duration')
    shown = int(sum(row[1] for row in rows))
    spikes = sorted(LONG.findall(log), key=lambda row:float(row[1]), reverse=True)
    phases = ['at_ms','gap_ms','source_ms','queue_ms','before_ms','draw_ms','wait_ms','swap_ms']
    full_max = max(r[10] for r in rows)
    # After a scene change even a long stall can end up outside a full window.
    worst = None
    if spikes:
        peak = spikes[0]
        worst = dict(zip(phases, map(float, peak[:8])))
        worst.update(interpolated=peak[8].lower() == "true",
                     skipped_sources=int(peak[9]), gc_count=int(peak[10]))
        # Logs from other threads can intervene between these two records.
        # Retain the original result for older logs without the breakdown.
        work = next((row for row in OUTPUT.findall(log) if row[0] == peak[0]), None)
        if work:
            fields = ('visibility', 'jobs', 'events', 'acquire', 'idle', 'replay', 'recycle')
            worst['output_phases_ms'] = dict(zip(fields, map(float, work[1:])))
    return dict(target=rates.pop(), windows=len(rows), elapsed_ms=round(elapsed,2), shown=shown,
                fps=round(shown*1000/elapsed,3), skipped_sources=int(sum(row[3] for row in rows)),
                median_window_p95_ms=round(statistics.median(r[8] for r in rows),3),
                median_window_p99_ms=round(statistics.median(r[9] for r in rows),3),
                max_window_ms=full_max,
                max_logged_ms=max(full_max, worst['gap_ms']) if worst else full_max,
                windows_above_25ms=sum(r[10]>25 for r in rows),
                kernels=sorted(set(re.findall(r'^\[Simulation\] (\w+) active',log,re.MULTILINE))),
                # Long-frame entries also include the last, incomplete window.
                logged_slow_frames=len(spikes),
                worst_logged_frame=worst)


if __name__ == '__main__':
    args=argparse.ArgumentParser(description=__doc__)
    args.add_argument('logs',type=Path,nargs='+')
    print(json.dumps({str(p):summarize(p.read_text(encoding='utf-8-sig',errors='replace'))
                      for p in args.parse_args().logs},ensure_ascii=False,indent=2))
