"""Verify saved Vita race measurements, including the resident car path."""
import argparse
import hashlib
import json
from pathlib import Path
import re
from bench_race import WINDOW, race_result, verify_direct

GEOMETRY = re.compile(
    r'^Native race scene frame (\d+): (\d+) ground, (\d+) objects, (\d+) car triangles, '
    r'(\d+) part poses, (\d+) effects, (\d+) reflection layers$', re.M)
WORK = re.compile(
    r'^Mean wall ms/scene: world list ([\d.]+), car list ([\d.]+), command list ([\d.]+), other ([\d.]+)$', re.M)
MAIN_CPU = re.compile(r'^CPU 300 frames main ([\d.]+) ms/frame ', re.M)
MAX_GAP = re.compile(r'median/p95/p99/max [\d.]+/[\d.]+/[\d.]+/([\d.]+) ms')


def measure(path, count):
    text = path.read_text(encoding='utf-8', errors='replace')
    counters = verify_direct(text)
    if ('Native race scene fallback' in text or 'Native perspective and depth probe passed' not in text
            or 'Native VITA gxm surface 960 x 544' not in text):
        raise ValueError(f'{path}: expected native 960x544 with working depth')
    scene = re.search(r'Native race scene loaded (zTr\d\d[NSW]?\.grp)', text, re.I)
    if not scene or f'Race track slot {int(scene[1][3:5])}' not in text.splitlines():
        raise ValueError(f'{path}: cannot verify track')
    timing = [s for s in text.splitlines() if WINDOW.fullmatch(s)][:count]
    work = [list(map(float, row)) for row in WORK.findall(text)][:count]
    main_cpu = list(map(float, MAIN_CPU.findall(text)))[:count]
    if len(timing) != count or len(work) != count:
        raise ValueError(f'{path}: incomplete timing record')
    draws = re.findall(r'(\d+) GXM / (\d+) guest primitives', text)
    if not draws or any(int(gxm) == 0 or int(legacy) != 0 for gxm, legacy in draws):
        raise ValueError(f'{path}: unverified GXM commands')
    geometry = [list(map(int, row)) for row in GEOMETRY.findall(text)]
    positions = re.findall(r'Race scene (\d+), camera \d+, car XZ (-?\d+ -?\d+)', text)
    windows = []
    for index, line in enumerate(timing):
        start = 470 + 300 * index
        moving = {xz for n, xz in positions if start <= int(n) < start + 300}
        samples = [row for row in geometry if start <= row[0] < start + 300]
        if len(moving) < 2 or not samples or not all(row[1] > 0 for row in samples):
            raise ValueError(f'{path}: unverified motion or road in window {index+1}')
        if not any(row[3] and row[4] and row[6] for row in samples):
            raise ValueError(f'{path}: expected visible resident car and reflections in window {index+1}')
        elapsed, fps, p95, missed, same = WINDOW.fullmatch(line).groups()
        if same is None:
            raise ValueError(f'{path}: missing display refresh counter')
        maximum = MAX_GAP.search(line)
        if maximum is None:
            raise ValueError(f'{path}: missing maximum frame interval')
        windows.append(dict(first_scene=start, seconds=float(elapsed), fps=float(fps), p95_ms=float(p95),
                            maximum_ms=float(maximum[1]),
                            skipped=int(missed), same=int(same), positions=len(moving),
                            main_cpu_ms=main_cpu[index] if len(main_cpu)==count else None,
                            car_poses=[row[4] for row in samples],
                            effects=[row[5] for row in samples],
                            reflection_layers=[row[6] for row in samples],
                            stage_ms=dict(zip(('world','cars','commands','other'),work[index]))))
    fps, paced = race_result(timing)
    return dict(asset=scene[1], average_fps=round(fps, 2), paced_60=paced, intervals=count*300,
                lowest_window_fps=min(w['fps'] for w in windows),
                skipped_vblanks=sum(w['skipped'] for w in windows),
                same_vblank=sum(w['same'] for w in windows),
                worst_window_p95_ms=max(w['p95_ms'] for w in windows),
                maximum_ms=max(w['maximum_ms'] for w in windows),
                windows=windows, counters=counters, log=str(path),
                log_sha256=hashlib.sha256(path.read_bytes()).hexdigest())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+')
    parser.add_argument('--windows', type=int, default=2)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--require-60', action='store_true')
    args = parser.parse_args()
    if args.windows < 1:
        parser.error('At least one measurement window is required')
    results = [measure(path, args.windows) for path in args.logs]
    for result in results:
        print(result['asset'], result['average_fps'], 'fps, lowest window', result['lowest_window_fps'],
              'fps, skipped', result['skipped_vblanks'], 'same', result['same_vblank'],
              'stable 60', result['paced_60'])
    if args.output:
        args.output.write_text(json.dumps(results, indent=2)+'\n', encoding='utf-8')
    if args.require_60 and not all(r['paced_60'] for r in results):
        raise SystemExit('At least one window missed the display cadence')
