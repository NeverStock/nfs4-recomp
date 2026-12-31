"""Check an unmirrored look_test=1 drive on a handheld (Route Adonf, slot 3)."""
import argparse
from collections import namedtuple
from math import hypot, remainder
from pathlib import Path
from statistics import mean
import sys

Sample = namedtuple("Sample", "frame tick rx ry stick arm view heading x z wall")


def step(now, prev):
    """Shortest signed angle, including the crossing between +180 and -180."""
    return remainder(now - prev, 360000) / 1000


def check(path):
    samples = [Sample(*map(int, line.split()[1:]))
               for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
               if line.startswith("Look ")]
    if [s.frame for s in samples] != list(range(1000, 1820)):
        return [f"expected frames 1000..1819 in order, got {len(samples)} records"]
    f = {s.frame: s for s in samples}
    errors = []

    def require(condition, message):
        if not condition:
            errors.append(message)

    distances = [hypot(b.x-a.x, b.z-a.z)/65536 for a, b in zip(samples, samples[1:])]
    print(f"{path.name} 820 frames, {sum(distances):.1f} m XZ travel, "
          f"{sum(s.wall for s in samples)} wall corrections")
    require(min(distances) > 0, "the car did not move throughout the test")
    require(all(1 <= b.tick - a.tick <= 3 for a, b in zip(samples, samples[1:])),
            "missing simulation interval")

    # A chase camera can turn relative to the car in a bend even with zero
    # input. Check both the input latch and the actual view, separately.
    for start, end in ((1000, 1060), (1160, 1220)):
        near = [f[i] for i in range(start, end)]
        require(all((s.rx, s.ry) == (149 + s.frame % 2, 128) for s in near),
                "wrong centre noise sequence")
        require(all(s.stick == 0 for s in near), "stick activated on 21/22")
        peak = max(abs(step(b.view, a.view)) for a, b in zip(near, near[1:]))
        print(f"  centre {start}..{end-1}, max relative view step {peak:.3f} deg")
        require(peak < 3, "view jumped near centre")
    require(all(f[i].rx == 128+min(i-1060, 1159-i) and f[i].ry == 128
                for i in range(1060, 1160)), "wrong side-view ramp")
    require(f[1085].stick == 0 < f[1086].stick and f[1136].stick == 90000 > f[1137].stick,
            "expected entry at 26 and release at 22")
    require(all(f[i].stick <= f[i+1].stick for i in range(1060, 1136)) and
            all(f[i].stick >= f[i+1].stick for i in range(1136, 1160)),
            "stick angle reversed during the side-view ramp")
    require(abs(f[1130].stick-90000) < 100 and f[1659].stick == f[1819].stick == 0,
            "side view or return to centre failed")
    require(all(abs(step(b.stick, a.stick)) <= 12.1 for a, b in zip(samples, samples[1:])),
            "stick response snapped")
    # Keep a complete revolution after the initial acceleration in each
    # direction. Compare ordinary, double and following intervals in place.
    for start, sign in ((1240, 1), (1440, -1)):
        for field in ("arm", "view"):
            groups = [[], [], []]
            steps = []
            for i in range(start, start+180):
                a, b, c = f[i-2], f[i-1], f[i]
                d = sign * step(getattr(c, field), getattr(b, field))
                steps.append(d)
                group = 1 if c.tick-b.tick == 2 else 2 if b.tick-a.tick == 2 else 0
                groups[group].append(d)
            label = f"{start} {field}"
            if not all(groups):
                errors.append(f"{label} missing tick pattern")
                continue
            means = [mean(g) for g in groups]
            print(f"  {label} signed travel {sign*sum(steps):.2f} deg, "
                  f"step {min(steps):.3f}..{max(steps):.3f}, "
                  f"ordinary/double/next {'/'.join(f'{m:.3f}' for m in means)}")
            require(abs(sum(steps)-360) < 2, f"{label} incomplete turn")
            require(max(abs(m-2) for m in means) < .2, f"{label} tick-dependent angular speed")
            require(min(steps) > 1.4 and max(steps) < 2.6, f"{label} uneven angular speed")
    for start, end in ((1701, 1720), (1735, 1780)):
        peak = max(abs(step(f[i].view, f[i-1].view)) for i in range(start, end))
        print(f"  shallow rear {start}..{end-1}, max relative view step {peak:.3f} deg")
        require(peak < 2 and all(abs(f[i].view) > 160000 for i in range(start, end)),
                "shallow rear direction flipped or failed to engage")
    return errors


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    failed = False
    for log in args.logs:
        errors = check(log)
        for error in errors:
            print(f"{log}: {error}", file=sys.stderr)
            failed = True
    sys.exit(int(failed))
