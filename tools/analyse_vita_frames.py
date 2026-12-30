"""Summarize CPU, completion notifications and display cadence from full Vita races."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import sys
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'vita/media'))
from bench_full_races import CASES, recheck, require
from frame_trace import unpack, interval, summary, delta, latency_windows


def races(package, root, tracks):
    digest = sha256(package.read_bytes()).hexdigest()
    with ZipFile(package) as archive:
        binary = sha256(archive.read('eboot.bin')).hexdigest()
    for slot in tracks:
        folder = root/f'track-{slot:02d}'
        report = recheck(folder, slot, digest, binary)
        require('Frame trace rows' in (folder/'startup.log').read_text(errors='replace'),
                f'No trace for slot {slot}')
        raw = (folder/'frame-times.bin').read_bytes()
        frames = unpack(raw,report['last_scene'])
        rows = []
        for a,b in zip(frames,frames[1:]):
            row = interval(a,b)
            # Positive if the main thread had not yet entered the display
            # queue one nominal refresh period after the previous VBlank.
            # Use signed deltas because the producer can run ahead of scanout.
            signed = lambda x: delta(x+0x80000000, a.flipped)-0x80000000
            row['enqueue_rel'] = signed(b.enqueue)
            row['callback_rel'] = signed(b.callback)
            rows.append(row)
        yield report, rows


def simulation(rows):
    """Group intervals without adding overlapping wall times to CPU runtime."""
    stages = ('cpu', 'scheduler', 'physics', 'camera', 'skidmarks', 'world', 'cars',
              'commands', 'mesh_fragment', 'screen_fragment', 'queue')
    if 'scheduler_cpu' in rows[0]:
        stages += ('scheduler_cpu', 'pose')
    by_steps = {}
    by_budget = {'within': [], 'over': []}
    by_flip = {'regular': [], 'missed': [], 'same': []}
    for r in rows:
        by_steps.setdefault(r['steps'], []).append(r)
        by_budget['over' if r['cpu']*60 > 1000000 else 'within'].append(r)
        ticks = r['flip_ticks']
        by_flip['missed' if ticks > 1 else 'regular' if ticks else 'same'].append(r)

    def aggregate(group):
        def average(k):
            values = [r[k] for r in group if r[k] is not None]
            return round(sum(values)/len(values), 2) if values else None
        return dict(intervals=len(group), steps=sum(r['steps'] for r in group),
                    cpu_over=sum(r['cpu']*60 > 1000000 for r in group),
                    missed=sum(max(0,r['flip_ticks']-1) for r in group),
                    mean_us={k:average(k) for k in stages})

    def describe(groups):
        return {k:aggregate(g) for k,g in sorted(groups.items()) if g}

    return dict(by_steps=describe(by_steps), by_cpu=describe(by_budget), by_flip=describe(by_flip))


def group(rows):
    # Aggregate only within-race intervals. Never manufacture a transition
    # between the results of one track and the start of another track.
    result = summary(rows)
    result.pop('slowest')
    result['missed_by_observation'] = counts = dict(enqueue_late=0, callback_late=0, after_callback=0)
    for row in rows:
        missed = max(0,row['flip_ticks']-1)
        if missed:
            # Approximate classification by first late observation only.
            # A blocked producer can have GPU, OS or other upstream causes.
            if row['enqueue_rel'] > 16683:
                counts['enqueue_late'] += missed
            elif row['callback_rel'] > 16683:
                counts['callback_late'] += missed
            else:
                counts['after_callback'] += missed
    return result


def slow_window(rows, length=300):
    """Slowest contiguous window, measured at the display callback."""
    require(len(rows) >= length, 'Driving period is too short')
    elapsed = best = sum(r['flip'] for r in rows[:length])
    start = 0
    for i in range(length, len(rows)):
        elapsed += rows[i]['flip'] - rows[i-length]['flip']
        if elapsed > best:
            start, best = i+1-length, elapsed
    window = rows[start:start+length]
    sample = group(window)
    return dict(first=window[0]['scene'], last=window[-1]['scene'], fps=sample['flip_fps'],
                missed=sample['missed'], steps=sample['ticks'],
                mean_us={k:stats['mean'] for k,stats in sample['us'].items() if stats})


def region_summary(windows):
    """Combine only complete intervals, without adding overlapping timers."""
    if not windows:
        return None
    intervals = sum(w['last']-w['first']+1 for w in windows)
    require(intervals==len(windows)*300, 'Unexpected timer window length')
    labels = sorted(windows[0]['regions'])
    require(all(sorted(w['regions'])==labels for w in windows), 'Inconsistent timer labels')
    result = dict(intervals=intervals, regions={})
    for label in labels:
        samples = [w['regions'][label] for w in windows]
        total = sum(item['elapsed_us'] for item in samples)
        result['regions'][label] = dict(
            calls=sum(item['calls'] for item in samples),
            mean_per_interval_us=round(total/intervals,2),
            peak_us=max(item['peak_us'] for item in samples),
            over_8ms=sum(item['over_8ms'] for item in samples))
    if 'disc' in windows[0]:
        require(all('disc' in w for w in windows), 'Incomplete disc statistics')
        result['disc'] = {k:sum(w['disc'][k] for w in windows) for k in windows[0]['disc']}
    return result


def report(package, root, tracks):
    measured = []
    full, driving, tracks_out = [], [], []
    detailed = None
    layout = None
    for meta, rows in races(package, root, tracks):
        drive = [r for r in rows if 470 < r['scene'] <= meta['finish_scene']]
        if layout is None:
            layout = set(rows[0])
            detailed = 'steps' in layout
        require(layout == set(rows[0]), 'Mixed trace formats for one VPK')
        out = dict(slot=meta['slot'], track=meta['track'], finish=meta['finish_scene'],
                   results=meta['results_scene'], full=group(rows), drive=group(drive))
        log = (root/("track-%02d" % meta['slot'])/'startup.log').read_text(errors='replace')
        windows = latency_windows(log,meta['finish_scene'])
        if windows:
            out['timers'] = region_summary(windows)
            measured.extend(windows)
        out['worst'] = max(rows,key=lambda r:r['flip'])
        out['slowest_300_drive'] = slow_window(drive)
        out['worst_drive'] = max(drive,key=lambda r:r['flip'])
        out['stable'] = (meta['paced_60'] and 59.5 <= out['full']['flip_fps'] <= 60.5
                         and out['full']['missed']==out['full']['same']==0)
        if detailed:
            out['simulation_drive'] = simulation(drive)
        tracks_out.append(out)
        full.extend(rows)
        driving.extend(drive)
    return dict(vpk_sha256=sha256(package.read_bytes()).hexdigest(), tracks=tracks_out,
                simulation_drive=simulation(driving) if detailed else None,
                timers=region_summary(measured), full=group(full), drive=group(driving), stable=sum(t['stable'] for t in tracks_out))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package', type=Path)
    parser.add_argument('root', type=Path)
    parser.add_argument('--tracks', type=int, nargs='+', choices=CASES, default=list(CASES))
    args = parser.parse_args()
    require(len(args.tracks)==len(set(args.tracks)), 'Duplicate slots')
    result = report(args.package,args.root,args.tracks)
    (args.root/'display-profile.json').write_text(json.dumps(result,indent=2)+'\n')
    print('Display',result['full']['flip_fps'],'fps, missed',result['full']['missed'],
          'same',result['full']['same'],'stable',result['stable'],'of',len(args.tracks))
