"""Compare raw and displayed displacements in portable race-test journals."""
import argparse
from pathlib import Path
import re
import sys

SAMPLE = re.compile(
    r'\bMotion (eye|car) scene (\d+) pairs (\d+) raw1000 (\d+) '
    r'shown1000 (\d+) jumps (\d+) (\d+)\b'
)


def check(path, minimum_pairs):
    # Counters are cumulative until a pause or race reset. Validate the
    # longest continuous sequence for each actor, without summing snapshots.
    stats = {}
    for m in SAMPLE.finditer(path.read_text(encoding='utf-8-sig', errors='replace')):
        actor = m[1]
        scene, pairs, raw, shown, before, after = map(int, m.groups()[1:])
        if actor not in stats or pairs >= stats[actor][0]:
            stats[actor] = pairs, scene, raw, shown, before, after
    errors = []
    for actor in ('eye', 'car'):
        if actor not in stats:
            errors.append(f'{actor} motion samples missing')
            continue
        pairs, scene, raw, shown, before, after = stats[actor]
        print(f'{path.name} {actor} through scene {scene}, {pairs} isolated double steps, '
              f'displacement {raw/1000:.3f}x -> {shown/1000:.3f}x, '
              f'jumps above 1.7x {before} -> {after}')
        if pairs < minimum_pairs:
            errors.append(f'{actor} needs at least {minimum_pairs} moving samples')
        if max(before, after) > pairs or not 1700 <= raw <= 2300:
            errors.append(f'{actor} inconsistent raw motion')
        # Allow an occasional isolated collision or sharp camera motion.
        if not 950 <= shown <= 1050 or after * 100 > pairs:
            errors.append(f'{actor} uneven presentation')
    return errors


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+')
    parser.add_argument('--minimum-pairs', default=100, type=int)
    args = parser.parse_args()
    failures = 0
    for log in args.logs:
        for error in check(log, args.minimum_pairs):
            failures += 1
            print(f'{log}: {error}', file=sys.stderr)
    sys.exit(int(bool(failures)))
