"""Check scripted handheld orbits on Route Adonf or quick rear looks on any unmirrored track."""
import argparse
from collections import namedtuple
from math import atan2, degrees, hypot, remainder
from pathlib import Path
from statistics import mean
import sys

Sample = namedtuple("Sample", "frame tick rx ry stick arm view heading x z wall")
Contact = namedtuple("Contact", "frame part x y points sx sy precise", defaults=[None])
PARKED = range(500, 924)


def step(now, prev):
    """Shortest signed angle, including the crossing between +180 and -180."""
    return remainder(now - prev, 360000) / 1000


def check_parked(lines):
    """Check a stationary car while the camera turns in both directions."""
    try:
        still = [Sample(*map(int, line.split()[1:])) for line in lines if line.startswith("Still ")]
        contacts = []
        for line in lines:
            if not line.startswith("Contact "):
                continue
            fields = line.split()[1:]
            if fields and fields[0].isdigit() and int(fields[0]) in PARKED:
                contacts.append(Contact(*map(int, fields)))
    except (TypeError, ValueError) as exc:
        return [f"malformed parked trace: {exc}"]
    for label, rows in (("Still", still), ("Contact", contacts)):
        if [s.frame for s in rows] != list(PARKED):
            return [f"expected {label} frames 500..923 in order, got {len(rows)} records"]

    errors = []
    travel = sum(hypot(b.x-a.x, b.z-a.z) for a, b in zip(still, still[1:])) / 65536
    angles = [step(b.view, a.view) for a, b in zip(still, still[1:])]
    print(f"  parked {len(still)} frames, {travel:.4f} m XZ travel, "
          f"turns {sum(angles[:212]):.2f}/{sum(angles[212:]):.2f} deg")
    if travel > .1 or any(s.wall for s in still):
        errors.append("expected a stationary car with an unobstructed orbit")
    if any(not 1 <= b.tick-a.tick <= 3 for a, b in zip(still, still[1:])):
        errors.append("missing parked simulation interval")
    if any(abs(hypot(s.rx-128, s.ry-128)-124) > 1 for s in still):
        errors.append("wrong parked stick radius")
    if sum(angles[:212]) < 360 or sum(angles[212:]) > -360 or max(map(abs, angles)) > 3:
        errors.append("expected a smooth, complete parked orbit in each direction")
    if any(p.part != contacts[0].part or p.part == 99 or p.points != 4 for p in contacts):
        return errors + ["missing or inconsistent parked car pivot or four-corner shadow"]
    if any(p.precise is not None for p in contacts):
        count = sum(p.precise == p.points for p in contacts)
        print(f"  full precision parked shadows {count}/{len(contacts)}")
        if count != len(contacts):
            errors.append("incomplete full precision parked shadows")

    # Contact stores thousandths of a logical pixel. The body pivot stays
    # fixed, while the shadow centroid traces a curve. Interpolate its two
    # neighbours by actual view angle to avoid treating the orbit as jitter.
    # At the reversal both neighbours are on the same side of the turn,
    # so extend the approaching arc to the turning angle instead.
    for label, points in (("body", [(p.x, p.y) for p in contacts]),
                          ("shadow", [(p.sx, p.sy) for p in contacts])):
        spans = [(max(axis)-min(axis))/1000 for axis in zip(*points)]
        residuals = []
        for i, (a, b) in enumerate(zip(angles, angles[1:]), 1):
            end = i+1
            if a*b < 0 and i >= 2 and angles[i-2]:
                end = i-2
                weight = -a/angles[i-2]
            else:
                weight = a/(a+b) if a+b else .5
            delta = [now-left-weight*(right-left)
                     for left, now, right in zip(points[i-1], points[i], points[end])]
            residuals.append((hypot(*delta)/1000, still[i].frame))
        peak, frame = max(residuals)
        p95 = sorted(residuals)[int(.95*len(residuals))][0]
        print(f"  parked {label} X/Y span {spans[0]:.3f}/{spans[1]:.3f}, "
              f"orbit residual p95 {p95:.3f}, max {peak:.3f} logical px at {frame}")
        if label == "body" and max(spans) > .05:
            errors.append("parked body pivot moved by more than 0.05 logical px")
        if label == "shadow" and max(spans) < 1:
            errors.append("shadow did not follow the parked orbit")
        if label == "shadow" and (p95 > .10 or peak > .30):
            errors.append("parked shadow residual exceeded 0.10 logical px p95 or 0.30 max")
    return errors


def check_driving_shadow(lines):
    """Measure high-frequency vertical motion relative to the car on track 3."""
    try:
        contacts = {}
        for line in lines:
            if line.startswith("Contact "):
                p = Contact(*map(int, line.split()[1:]))
                if p.frame in contacts:
                    return [f"duplicate contact at {p.frame}"]
                contacts[p.frame] = p
        live = [Sample(*map(int, line.split()[1:])) for line in lines if line.startswith("PadView ")]
    except (TypeError, ValueError) as exc:
        return [f"malformed driving trace: {exc}"]
    # Use the same two complete turns as the angle check. On Switch an
    # optional minute of physical input follows the programmed sweep.
    windows = [(1240, 1420), (1440, 1620)]
    # The uneven poll segment crosses a change of grade. It used to
    # pass the angular tests even with visible one-frame shadow jumps.
    if any(line.startswith("Sweep ") for line in lines):
        windows.append((1820, 2340))
    if live and all((s.rx, s.ry) == (128, 128) for s in live):
        if [s.frame for s in live] != list(range(2340, 5940)):
            return ["incomplete hands-off drive"]
        windows.append((2340, 5940))
    errors = []
    for start, end in windows:
        window = [contacts.get(i) for i in range(start, end)]
        if any(not p or p.part == 99 or not p.points or p.precise != p.points for p in window):
            errors.append(f"incomplete driving pose or shadow corners in {start}..{end-1}")
            continue
        distance = [p.sy-p.y for p in window]
        residual = [abs(2*b-a-c)/2000 for a, b, c in
                    zip(distance, distance[1:], distance[2:])]
        p95 = sorted(residual)[int(.95*len(residual))]
        peak = max(residual)
        frame = start+1+residual.index(peak)
        print(f"  shadow relative to car {start}..{end-1}, "
              f"vertical residual p95 {p95:.3f}, max {peak:.4f} logical px at {frame}, "
              f"over 1 px {sum(x>1 for x in residual)}/{len(residual)}")
        if p95 > .35 or peak > 1:
            errors.append(f"abrupt shadow motion during {start}..{end-1}, peak at {frame}")
        # The shadow and body can move together. Check the body separately
        # so subtracting the pivot cannot mask a hitch in the chase camera.
        body = [abs(2*b.y-a.y-c.y)/2000 for a, b, c in
                zip(window, window[1:], window[2:])]
        worst = max(body)
        peak_frame = start+1+body.index(worst)
        print(f"  car vertical residual max {worst:.4f} logical px at {peak_frame}")
        if worst > 1:
            errors.append(f"abrupt car motion during {start}..{end-1}, peak at {peak_frame}")
    return errors


def direct_angles(samples):
    """Check the same-frame desktop response, including repeated samples."""
    for s in samples:
        x, y = s.rx-128, 128-s.ry
        target = degrees(atan2(x,y))*1000 if x*x+y*y > 21*21 else 0
        if abs(step(s.stick, target)) > .002:
            return [f"stick angle delayed or altered at frame {s.frame}"]
    return []


def check_quick(lines):
    samples = [Sample(*map(int, row.split()[1:])) for row in lines if row.startswith("QuickRear ")]
    # Older logs began the parked pulse at 400, before the longest fly-by
    # had ended. Report any missing frames for either test format.
    parked = 400 if samples and samples[0].frame < 419 else 420
    expected = [i for start in (parked, 880) for i in range(start-1, start+12)]
    if [s.frame for s in samples] != expected:
        return ["missing immediate look-back samples"]
    errors = direct_angles(samples)
    for start in (parked, 880):
        pulse = [s for s in samples if start-1 <= s.frame <= start+10]
        distance = hypot(pulse[-1].x-pulse[0].x, pulse[-1].z-pulse[0].z)
        if start == parked and distance > 3277:
            errors.append("vehicle moved during parked look-back")
        if start == 880 and distance <= 3277:
            errors.append("no vehicle movement during driving look-back")
    for s in samples:
        down = parked <= s.frame < parked+10 or 880 <= s.frame < 890
        if (s.rx,s.ry) != (128,255 if down else 128):
            errors.append(f"incorrect quick input at {s.frame}")
        if down and (abs(s.view) < 150000 or abs(s.arm) < 150000):
            errors.append(f"camera did not look back at {s.frame}")
        if s.frame in (parked+10,890) and abs(s.view) > 90000:
            errors.append(f"camera did not return at {s.frame}")
        if s.frame in (parked,parked+10,880,890):
            print(f"  frame {s.frame} input {s.stick/1000:.1f} view {s.view/1000:.2f} deg")
    return errors


def check_sweep(lines):
    """A duplicate stick poll every eight frames and a noisy shallow rear view."""
    try:
        rows = [Sample(*map(int, line.split()[1:])) for line in lines if line.startswith("Sweep ")]
    except (TypeError, ValueError) as exc:
        return [f"malformed sweep trace: {exc}"]
    if [s.frame for s in rows] != list(range(1820, 2340)):
        return ["expected ordered sweep frames 1820..2339"]
    f = {s.frame: s for s in rows}
    errors = direct_angles(rows)
    for start, sign in ((1840, 1), (2040, -1)):
        window = range(start, start+180)
        if any((f[i].rx, f[i].ry) != (f[i-1].rx, f[i-1].ry)
               for i in window if (i-1820) % 8 == 7):
            errors.append(f"missing simulated repeat during sweep {start}")
        steps = [sign*step(f[i].view, f[i-1].view) for i in window]
        rms = mean((x-2)**2 for x in steps)**.5
        print(f"  uneven poll {start}, turn {sign*sum(steps):.2f} deg, "
              f"step {min(steps):.3f}..{max(steps):.3f}, RMS error {rms:.3f}")
        if abs(sum(steps)-360) > 3 or any(abs(step(f[i].view,f[i].stick)) > 2 for i in window):
            errors.append(f"displayed rotation differs from raw input during sweep {start}")
    if any(abs(f[i].view) < 160000 or abs(step(f[i].view, f[i].stick)) > 2
           for i in range(2290, 2320)):
        errors.append("noisy rear view changed direction")
    return errors


def check(path, parked=False):
    lines = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    if not parked and any(s.startswith("QuickRear ") for s in lines):
        return check_quick(lines)
    errors = []
    if parked or any(line.startswith("Still ") for line in lines):
        print(f"{path.name} parked orbit")
        errors.extend(check_parked(lines))
        errors.extend(check_driving_shadow(lines))
    if parked or any(line.startswith("Sweep ") for line in lines):
        errors.extend(check_sweep(lines))
    samples = [Sample(*map(int, line.split()[1:]))
               for line in lines if line.startswith("Look ")]
    if [s.frame for s in samples] != list(range(1000, 1820)):
        return errors + [f"expected frames 1000..1819 in order, got {len(samples)} records"]
    f = {s.frame: s for s in samples}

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
        require(all(s.stick == (90000 if s.rx == 150 else 0) for s in near),
                "expected direct activation outside radius 21")
    errors.extend(direct_angles(samples))
    require(all(f[i].rx == 128+min(i-1060, 1159-i) and f[i].ry == 128
                for i in range(1060, 1160)), "wrong side-view ramp")
    require(f[1081].stick == 0 < f[1082].stick and f[1137].stick == 90000 > f[1138].stick,
            "expected entry at 22 and release at 21")
    require(all(f[i].stick <= f[i+1].stick for i in range(1060, 1136)) and
            all(f[i].stick >= f[i+1].stick for i in range(1136, 1160)),
            "stick angle reversed during the side-view ramp")
    require(abs(f[1130].stick-90000) < 100 and f[1659].stick == f[1819].stick == 0,
            "side view or return to centre failed")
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
        require(all(abs(f[i].view) > 160000 and abs(step(f[i].view,f[i].stick)) < 2
                    for i in range(start, end)), "shallow rear direction differs from input")
    return errors


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--parked", action="store_true",
                        help="require the parked Still and Contact frames from look_test=3")
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    failed = False
    for log in args.logs:
        errors = check(log, args.parked)
        for error in errors:
            print(f"{log}: {error}", file=sys.stderr)
            failed = True
    sys.exit(int(failed))
