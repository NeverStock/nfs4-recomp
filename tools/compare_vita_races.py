"""Compare two full two-lap runs, including display cadence and pre-finish CPU costs."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
from statistics import mean
import sys
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'vita/media'))
from bench_full_races import CASES, FINISH, LAP, WINDOW, recheck, require


def read_run(root, slots):
    package = root/'NFS4-High-Stakes.vpk'
    digest = sha256(package.read_bytes()).hexdigest()
    with ZipFile(package) as archive:
        binary = sha256(archive.read('eboot.bin')).hexdigest()
    races = {}
    for slot in slots:
        folder = root/'hardware/endurance'/f'track-{slot:02d}'
        r = recheck(folder, slot, digest, binary)
        require(r['scene_gaps'] == 0 and r['first_scene'] == 1, 'Non-contiguous scene sequence')
        require(r['last_scene'] >= r['last_result_scene'], 'Results not covered by timing')
        require(r['lighting_worker'], 'Missing terrain lighting worker')
        windows = r['windows']
        # Stop before the first timing report containing the finish. Late
        # results and opening waits still count in the full duration.
        n = 0
        sample = None
        for index, line in enumerate((folder/'startup.log').read_text(errors='replace').splitlines(), 1):
            if FINISH.fullmatch(line):
                break
            position = LAP.fullmatch(line)
            if position:
                scene, lap, section, size, state = map(int,position.groups())
                if scene >= 470 and lap < 2 and section < size:
                    sample = dict(scene=scene, lap=lap+1, slice=section, slices=size)
            if WINDOW.fullmatch(line):
                require(sample is not None, 'No position sample for a driving window')
                windows[n].update(sample, journal_line=index)
                n += 1
                sample = None
        require(n == (r['finish_scene']-471)//300 and n > 0, 'Unexpected pre-finish window count')
        require(len(windows) == (r['last_scene']-471)//300, 'Unexpected full window count')
        races[slot] = (r, windows[:n])
    return races


def metrics(races):
    full = [r for r, _ in races]
    samples = [w for _, pre in races for w in pre]
    under = [w for w in samples if w['main_ms'] <= 1000/60]
    windows = [w for r in full for w in r['windows']]
    total = sum(r['intervals'] for r in full)
    elapsed = sum(r['elapsed_us'] for r in full)
    first = [w for r in full for w in r['windows'][:2]]
    passed = sum(59.5 <= w['fps'] <= 60.5 and w['skipped'] == w['same'] == 0 for w in windows)
    worst_race, worst_group = min(races, key=lambda pair: min(w['fps'] for w in pair[1]))
    worst = min(worst_group, key=lambda w: w['fps'])
    return dict(intervals=total, elapsed_us=elapsed, fps=round(total*1e6/elapsed, 3),
                skipped=sum(r['skipped_vblanks'] for r in full),
                same=sum(r['same_vblank'] for r in full),
                maximum_ms=max(r['maximum_ms'] for r in full),
                first600_fps=round(len(first)*300/sum(w['seconds'] for w in first), 3),
                first600_cpu_ms=round(mean(w['main_ms'] for w in first), 3),
                total_windows=len(windows), good_windows=passed,
                worst_window=min(w['fps'] for w in windows),
                pre_finish_intervals=len(samples)*300,
                pre_finish_fps=round(len(samples)*300/sum(w['seconds'] for w in samples), 3),
                pre_finish_peak_ms=max(w['maximum_ms'] for w in samples),
                pre_finish_cpu_ms=round(mean(w['main_ms'] for w in samples), 3),
                pre_finish_stage_ms={k:round(mean(w['stage_ms'][k] for w in samples),3)
                                     for k in samples[0]['stage_ms']},
                pre_finish_over_budget=len(samples)-len(under),
                within_budget_with_skips=sum(w['skipped'] > 0 for w in under),
                pre_finish_skipped=sum(w['skipped'] for w in samples),
                skipped_within_budget=sum(w['skipped'] for w in under),
                pre_finish_windows=len(samples), slowest_pre_finish=dict(track=worst_race['track'], **worst),
                peak_main_ms=max(w['main_ms'] for w in windows),
                recoveries=sum(r['recoveries'] for r in full),
                stable_races=sum(r['paced_60'] for r in full))


def compare(before, after, slots):
    old, new = read_run(before,slots), read_run(after,slots)
    tracks = []
    for slot in slots:
        r0, r1 = old[slot][0], new[slot][0]
        if 'clock_profiles' in r0 or 'clock_profiles' in r1:
            require(len(r0.get('clock_profiles', [])) == 1 and
                    r0['clock_profiles'] == r1.get('clock_profiles'),
                    f'{slot}: changed or unverified in-race clocks')
        for key in ('asset', 'weather', 'night', 'cpu_mhz', 'gpu_mhz', 'laps', 'slices'):
            require(r0[key] == r1[key], f'{slot}: mismatched {key}')
        tracks.append(dict(slot=slot, track=r1['track'], before=metrics([old[slot]]),
                           after=metrics([new[slot]])))
    return dict(before_vpk=old[slots[0]][0]['vpk_sha256'], after_vpk=new[slots[0]][0]['vpk_sha256'],
                before=metrics(list(old.values())), after=metrics(list(new.values())), tracks=tracks)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    parser.add_argument('--tracks', type=int, choices=CASES, nargs='+', default=list(CASES))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    require(len(args.tracks) == len(set(args.tracks)), 'Duplicate track slots')
    result = compare(args.before, args.after, args.tracks)
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    print('Full races', result['before']['fps'], '->', result['after']['fps'])
    print('Strict 60 FPS', result['after']['stable_races'], 'of', len(args.tracks))
