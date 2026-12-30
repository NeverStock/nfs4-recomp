"""Check that full hardware runs actually used concurrent simulation and rendering."""
import argparse
import csv
from hashlib import sha256
import json
from pathlib import Path
import re
from zipfile import ZipFile

from analyse_vita_frames import CASES, require

PIPE = re.compile(r'^Simulation pipe frames (\d+) ticks (\d+) concurrent (\d+) updates (\d+) '
                  r'integrated (\d+) poses (\d+) cars (\d+)$', re.M)
RENDER = re.compile(r'^Renderer retired (\d+) late (\d+) waited us (\d+)$', re.M)
RENDER_CPU = re.compile(r'^Renderer CPU us (\d+) HUD overlap (\d+)$', re.M)
PENDING = re.compile(r'^Race disc pending polls (\d+)$', re.M)
BANK = re.compile(r'^Shared sound bank cached (\d+) sectors$', re.M)
COUNTERS = ('packets', 'OT', 'clears', 'arenaWrites', 'orderWrites', 'offscreen')


def load(path):
    return json.loads(path.read_bytes())


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def scan_flips(folder, result, full, drive, events):
    # A return from SDL_RenderPresent can precede the physical display swap.
    # Classify actual display ticks using the same scene limits as the profiler.
    counts = dict(start=0, drive=0, finish=0, results=0)
    rows = same = moving = elapsed = 0
    with (folder/'frames.csv').open(newline='') as stream:
        for item in csv.DictReader(stream):
            scene, ticks = int(item['scene']), int(item['flip_ticks'])
            require(scene == rows+2 and ticks >= 0, f'{folder} unexpected scene or flip')
            rows += 1
            elapsed += int(item['flip'])
            phase = ('start' if scene <= 470 else 'drive' if scene <= result['finish_scene']
                     else 'finish' if scene < result['results_scene'] else 'results')
            moving += phase == 'drive'
            same += ticks == 0
            if ticks == 1:
                continue
            missed = max(0, ticks-1)
            counts[phase] += missed
            events.append(dict(track=result['track'], slot=result['slot'], phase=phase,
                               missed=missed, **item))
    require((rows, elapsed, moving, same, sum(counts.values()), counts['drive']) ==
            (full['intervals'], full['flip_elapsed_us'], drive['intervals'], full['same'],
             full['missed'], drive['missed']), f'{folder} inconsistent display intervals')
    return {k+'_missed': v for k, v in counts.items() if k != 'drive'}


def measure(root, slot, package, executable, events):
    folder = root/f'track-{slot:02}'
    result = load(folder/'result.json')
    profile = load(folder/'frames.json')
    log = (folder/'startup.log').read_text(errors='replace')
    name, weather, night, _ = CASES[slot]
    require(result['vpk_sha256'] == profile['vpk_sha256'] == package and
            result['eboot_sha256'] == executable, f'{name} wrong package')
    require(digest(folder/'startup.log') == result['log_sha256'] and
            digest(folder/'results.ppm') == result['screen_sha256'] and
            digest(folder/'frame-times.bin') == profile['trace_sha256'], f'{name} trace hash')
    require((result['slot'], result['track'], result['weather'], result['night']) ==
            (slot, name, weather, night), f'{name} wrong setup')
    require(result['laps'] == 2 and result['result_frames'] == 60 and
            result['last_result_scene'] == result['results_scene']+59 and
            result['finish_scene'] < result['results_scene'] and not result['scene_gaps'],
            f'{name} incomplete race')
    require(result['cpu_mhz'] == 444 and result['gpu_mhz'] == 222 and
            'Native VITA gxm surface 960 x 544' in log, f'{name} display or clocks')
    require(all(result['counters'][k] == 0 for k in COUNTERS), f'{name} legacy rendering')
    published = [tuple(map(int, v)) for v in PIPE.findall(log)]
    retired = [tuple(map(int, v)) for v in RENDER.findall(log)]
    require('Independent GXM renderer started' in log and len(published) >= 2 and
            len(published) == len(retired), f'{name} missing frame ownership transfer')
    for i, (pub, ret) in enumerate(zip(published, retired)):
        require(pub[0] == ret[0] == (600*i if i else 1) and
                0 <= pub[2] <= pub[1] and ret[1] <= ret[0], f'{name} inconsistent samples')
        if i:
            require(all(a >= b for a, b in zip(pub[:6], published[i-1][:6])) and
                    all(a >= b for a, b in zip(ret, retired[i-1])), f'{name} decreasing counters')
    frames, ticks, concurrent, updates, moving, poses, _ = published[-1]
    _, late, wait = retired[-1]
    require(min(ticks, concurrent, updates, moving, poses) > 0, f'{name} simulation was not exercised')
    full, drive = profile['full'], profile['drive']
    require(result['intervals'] == full['intervals'] and profile['callbacks'] == result['last_scene'],
            f'{name} display sample count')
    row = dict(slot=slot, track=name, fps=full['flip_fps'], intervals=full['intervals'],
               elapsed_us=full['flip_elapsed_us'], missed=full['missed'], same=full['same'],
               drive_missed=drive['missed'], drive_same=drive['same'],
               missed_per_10k=round(full['missed']*10000/full['intervals'], 3),
               sampled_views=frames, ticks=ticks, concurrent_ticks=concurrent,
               concurrent_pct=round(concurrent*100/ticks, 2), updates=updates,
               motion_steps=moving, local_poses=poses, joined_late=late, wait_us=wait,
               mean_wait_us=round(wait/frames, 2), recoveries=result['recoveries'])
    row.update(scan_flips(folder, result, full, drive, events))
    render_cpu = [tuple(map(int, v)) for v in RENDER_CPU.findall(log)]
    if render_cpu:
        require(len(render_cpu) == len(retired) and
                all(a[0] <= b[0] and a[1] <= b[1] for a, b in zip(render_cpu, render_cpu[1:])) and
                all(v[1] <= sample[0] for v, sample in zip(render_cpu, retired)),
                f'{name} invalid renderer run clocks or overlap')
    cpu_us, hud = render_cpu[-1] if render_cpu else (None, None)
    cache = BANK.search(log)
    pending = list(map(int, PENDING.findall(log)))
    require(pending == sorted(pending), f'{name} decreasing pending disc counter')
    row['pending_disc_polls'] = pending[-1] if pending else None
    row.update(renderer_cpu_us=cpu_us,
               renderer_mean_us=round(cpu_us/frames, 2) if cpu_us is not None else None,
               hud_early=hud, shared_sectors=int(cache[1]) if cache else 0)
    for stage in ('cpu', 'cars', 'commands', 'scheduler_cpu', 'mesh_fragment', 'screen_fragment'):
        for k in ('mean', 'p99', 'max'):
            row[f'{stage}_{k}_us'] = drive['us'][stage][k]
    row['stable'] = (result['paced_60'] and 59.5 <= full['flip_fps'] <= 60.5 and
                     full['missed'] == full['same'] == 0)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package', type=Path)
    parser.add_argument('root', type=Path)
    parser.add_argument('--tracks', nargs='+', type=int, choices=CASES, default=list(CASES))
    parser.add_argument('--require-60', action='store_true')
    a = parser.parse_args()
    require(len(set(a.tracks)) == len(a.tracks), 'Duplicate track')
    with ZipFile(a.package) as vpk:
        executable = sha256(vpk.read('eboot.bin')).hexdigest()
    package = digest(a.package)
    events = []
    rows = [measure(a.root, slot, package, executable, events) for slot in a.tracks]
    total = {k: sum(r[k] for r in rows) for k in ('intervals', 'elapsed_us', 'missed', 'same',
             'start_missed', 'finish_missed', 'results_missed', 'drive_missed', 'drive_same',
             'sampled_views', 'ticks', 'concurrent_ticks',
             'motion_steps', 'local_poses', 'joined_late', 'wait_us', 'stable')}
    total.update(fps=round(total['intervals']*1e6/total['elapsed_us'], 3),
                 concurrent_pct=round(total['concurrent_ticks']*100/total['ticks'], 2),
                 mean_wait_us=round(total['wait_us']/total['sampled_views'], 2))
    if all(r['renderer_cpu_us'] is not None for r in rows):
        total['renderer_mean_us'] = round(sum(r['renderer_cpu_us'] for r in rows)/total['sampled_views'], 2)
        total['hud_early'] = sum(r['hud_early'] for r in rows)
    report = dict(vpk_sha256=package, eboot_sha256=executable, total=total, tracks=rows)
    (a.root/'pipeline.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    with (a.root/'pipeline.csv').open('w', newline='', encoding='utf-8') as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    with (a.root/'display-events.csv').open('w', newline='', encoding='utf-8') as stream:
        fields = list(events[0]) if events else ['track', 'slot', 'phase', 'missed', 'scene', 'flip_ticks']
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(events)
    print(total)
    if a.require_60 and total['stable'] != len(rows):
        raise SystemExit('Missed or repeated refreshes, or cadence outside the target window')


if __name__ == '__main__':
    main()
