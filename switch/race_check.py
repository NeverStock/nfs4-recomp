"""Validate a complete one-shot race journal and its presentation intervals."""
import argparse
from pathlib import Path
import re
import sys

SAMPLE = re.compile(
    r'\bRace (\d+) intervals ([\d.]+) FPS, max gap ([\d.]+) ms, '
    r'pre-swap ([\d.]+) ms, swap ([\d.]+) ms, late (\d+), '
    r'UI \d+ draws \d+ batches, (\d+) copies(?:, jitter (\d+))?')
COUNTERS = ('packets', 'OT', 'clears', 'arenaWrites', 'orderWrites')


def check_audio(text):
    """Check complete mixer periods against the 128 Hz game timer."""
    if 'Switch audout 48000 Hz stereo, 4 periods of 480 frames' not in text:
        return ['Missing Switch audio output']
    windows = re.findall(
        r'Audio (\d+) periods max gap (\d+) us, music uploads \d+ reads (\d+) '
        r'stalls (\d+) starved (\d+) repeated (\d+) overruns (\d+)\s+'
        r'Music ticks (\d+) cursor reads (\d+) starts (\d+) queued \d+', text)
    if len(windows) < 2:
        return ['Missing race music measurements']
    errors = []
    periods = ticks = peak = 0
    for i, window in enumerate(windows, 1):
        count, gap, reads, stalls, starved, repeated, overruns, elapsed, cursors, starts = map(int, window)
        periods += count
        ticks += elapsed
        peak = max(peak, gap)
        if stalls or starved or repeated or overruns:
            errors.append(f'Music window {i} had {stalls} stalls, {starved} starved frames, '
                          f'{repeated} repeats and {overruns} overruns')
        # The mixer can finish a 10 ms block between reading the number of
        # submitted periods and taking the SPU counters. Allow one period
        # plus one ADPCM block per channel. A start may cover a song change.
        if abs(elapsed - count * 1.28) > 3 or gap >= 30000:
            errors.append(f'Audio deadline missed in window {i}')
        # Both the music callback and the mixer normally run at 100 Hz.
        # A wrapped pending count can spin on one cursor for tens of
        # thousands of callbacks while output on the audio thread is fine.
        if cursors > 2 * count + 10:
            errors.append(f'Music cursor serviced {cursors} times in {count} periods in window {i}')
        if not starts and (not cursors or abs(reads - count * 441 / 28) > 441 / 28 + 2):
            errors.append(f'Unexpected stereo ADPCM consumption in window {i}')
    if not periods:
        return ['Empty audio measurement']
    print(f'{len(windows)} race audio windows, {periods/100:.2f} s, '
          f'{100*ticks/periods:.2f} Hz timer, max output gap {peak/1000:.2f} ms')
    return errors


def check(text, *, host=False, preview=False):
    errors = []
    def require(condition, reason):
        if not condition:
            errors.append(reason)

    run = re.findall(r'Switch automatic race track (\d+) rivals (\d+) night ([01]) '
                     r'weather ([01]) laps 1, isolated cards', text)
    require(len(run) == 1, 'Expected a single isolated automatic race')
    if len(run) == 1:
        track, rivals, night, weather = map(int, run[0])
        require(f'Switch test grid {rivals+1} cars,' in text, 'Grid mismatch')
        if 'Grid check scene ' in text:
            # Count live cars, not just entries in the pre-race configuration.
            grid = [tuple(map(int, row)) for row in re.findall(
                r'^Grid check scene (\d+) racers (\d+) opponents (\d+) moving (\d+)', text, re.M)]
            require([row[0] for row in grid] == [120, 600, 1800] and
                    all(n == rivals+1 and others == rivals and moving <= rivals
                        for _, n, others, moving in grid), 'Missing or duplicate AI cars')
            require(any(moving == rivals for _, _, _, moving in grid),
                    'Not all AI cars left the starting grid')
        require(f'Full race begin slot {track} laps 1 ' in text, 'Race setup mismatch')
        require(f'Race weather {weather} night {night}' in text, 'Weather or time mismatch')
        require(re.search(fr'Native race scene loaded zTr{track:02d}[NSW]?\.grp:', text, re.I),
                'Missing expected scene asset')
    require(not re.search(r'GPU submission failed|Stopped at |cancelled by physical input|'
                          r'GL status (?!0000)[\da-fA-F]{4}', text), 'Runtime or GPU failure')
    finish = re.search(r'Full race finish scene (\d+) laps 1/1 state 2', text)
    result = re.search(r'Full race results scene (\d+) frames 60\b', text)
    first_views = re.findall(r'^Switch first race view (\d+) begin through swap ([\d.]+) ms', text, re.M)
    sequences = re.findall(r'^Switch race swaps (\d+) last view (\d+) sequence errors (\d+)', text, re.M)
    native_start = bool(first_views or sequences)
    require(finish and result and finish.end() < result.start() and
            int(finish[1]) < int(result[1]), 'Missing finish or 60 result frames')
    direct = re.findall(r'Direct frames=\d+[^\n]*', text)
    require(direct and all(all(re.search(fr'\b{key}=0\b', row) for key in COUNTERS)
                           for row in direct), 'Missing or nonzero legacy draw counters')
    if result:
        require(re.search(r'Direct frames=\d+ .*\bmap=[1-9]\d* .*\btach=[1-9]\d*',
                          text[:result.start()]), 'Missing native HUD counters')
    require(re.search(r'Native race scene frame \d+: [1-9]\d* ground, \d+ objects, '
                      r'[1-9]\d* car triangles', text), 'No road and cars in the same scene')
    if not host:
        if preview:
            samples = re.findall(r'\bPreview (\d+) intervals ([\d.]+) FPS, max gap ([\d.]+) ms, '
                                 r'[^\n]*?jitter (\d+), [^\n]*?call gaps (\d+) max ([\d.]+) ms', text)
            require('First detailed menu model presented, GL status 0000' in text and
                    sum(int(s[0]) for s in samples) >= 60, 'Missing 60 rotating preview intervals')
            if samples:
                print(f'Preview minimum window {min(float(s[1]) for s in samples):.2f} FPS, '
                      f'max gap {max(float(s[2]) for s in samples):.2f} ms')
                require(all(float(fps) >= 59.9 and max(float(gap), float(call)) <= 17.67 and
                            int(jitter) == int(delays) == 0
                            for _, fps, gap, jitter, delays, call in samples),
                        'Unstable car selection preview')
        require('GLES surface 1280 x 720 on NV120' in text, 'Missing native Switch surface')
        require(re.search(r'^Applet type \d+, process memory \d+ MiB', text, re.M),
                'Missing Switch launch record')
        require([int(s) for s in re.findall(r'Loading stage (\d+) tick', text)] == list(range(11)),
                'Missing or reordered loading stages')
        warm = re.findall(r'Switch grid (\d+) cars, (\d+) parts, (\d+) resident models, (\d+) atlas pages', text)
        if 'Switch grid ' in text:
            require(any(all(int(field) > 0 for field in sample) for sample in warm),
                    'No grid materials prepared before the first car appeared')
            coverage = re.findall(r'Switch grid (\d+) cars,[^\n]*?atlas pages, warmed (\d+)', text)
            if coverage:
                require(any(int(n) == int(done) > 0 for n, done in coverage),
                        'Only part of the starting grid was preloaded')
        if 'Heap launch ' in text:
            # The applet can inherit inaccessible pages. Only compare the
            # selected writable range with the one returned by this run.
            launch = re.search(r'^Heap launch usable (\d+) KiB, .* incomplete 0\s*$', text, re.M)
            released = re.search(r'^Heap exit usable (\d+) KiB, excluded 0 KiB in 0 ranges, '
                                 r'.* incomplete 0\s*$', text, re.M)
            require(launch and released and result and released.start() > result.end()
                    and int(launch[1]) > 0 and launch[1] == released[1],
                    'Incomplete applet shutdown or borrowed pages left in the game heap')
        scenes = re.findall(r'Race [\d.]+s: (\d+) presents, (\d+) scene starts, '
                            r'(\d+) distinct native scenes, \d+ GPU / (\d+) guest primitives', text)
        if native_start:
            # A race with no loading-page swap starts on native view 1.
            # Count every scene independently from the interval samples.
            require(len(first_views) == 1 and first_views[0][0] == '1' and
                    0 < float(first_views[0][1]) <= 17.67, 'Missing or late first native race view')
            require(result and sequences == [(result[1], result[1], '0')],
                    'Missing, repeated or out-of-order race views through results')
            require(scenes, 'Missing native scene reports')
            if first_views and sequences:
                print(f'First native view {first_views[0][1]} ms, {sequences[0][0]} swaps, '
                      f'{sequences[0][2]} sequence errors')
        if scenes:
            repeated = sum(int(p)-int(d) for p, _, d, _ in scenes)
            print(f'{repeated} repeated pages in {len(scenes)} scene reports')
            # PutDispEnv presents the previous view after starting the next.
            # Older journals include an extra swap of the loading page.
            require(all(int(s) == int(p) + int(native_start and i == 0) and
                        0 <= int(p)-int(d) <= int(not native_start and i == 0) and int(g) == 0
                        for i, (p, s, d, g) in enumerate(scenes)),
                    'Repeated race frames, skipped scenes or legacy primitives')
    rows = SAMPLE.findall(text)
    calls = re.findall(r'\bRace \d+ intervals [^\n]*?call gaps (\d+) max ([\d.]+) ms', text)
    measurements = [tuple(map(float, row[:7])) for row in rows]
    print(f'{len(direct)} counter reports, {len(rows)} presentation samples')
    if measurements:
        frames = sum(r[0] for r in measurements)
        seconds = sum(r[0]/r[1] for r in measurements if r[1] > 0)
        worst = max(r[2] for r in measurements)
        late = sum(int(r[5]) for r in measurements)
        jitter = sum(int(r[7]) for r in rows if r[7])
        copies = sum(r[6] for r in measurements)
        print(f'{frames:.0f} intervals, {frames/seconds if seconds else 0:.2f} FPS, '
              f'max gap {worst:.2f} ms, {late} late, {copies/max(frames,1):.2f} copies/frame')
        if all(row[7] for row in rows):
            print(f'{jitter} intervals over 17.67 ms')
        if not host:
            if native_start:
                require(calls, 'Missing swap call gap measurements')
            if calls:
                # Builds with entry-to-entry timings flush their last partial
                # sample at shutdown, including the transition to results.
                delayed = sum(int(n) for n, _ in calls)
                call_max = max(float(gap) for _, gap in calls)
                print(f'{delayed} swap call gaps over 17.67 ms, max {call_max:.2f} ms')
                require(result and len(calls) == len(rows) and
                        frames + int(native_start) == int(result[1]),
                        'Incomplete race timing coverage through results')
                require(not delayed and call_max <= 17.67, 'Unstable swap submissions')
                require(re.search(r'Reset sound banks completed scene \d+ slices [1-9]\d* peak us \d+',
                                  text), 'Missing sound bank completion')
            else:
                require(finish and result and int(finish[1])-240 <= frames <= int(result[1])+10,
                        'Incomplete race timing coverage')
            require(all(r[1] >= 59.9 and r[2] <= 17.67 and not r[5] for r in measurements)
                    and not jitter, 'Unstable race presentation')
    elif not host:
        errors.append('No Switch presentation samples')
    if host:
        print('Host mode checks game progress only. Hardware timing is unverified.')
    return errors


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('journal', type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--host', action='store_true',
                       help='Check the game sequence without making a hardware performance claim')
    modes.add_argument('--preview', action='store_true',
                       help='Also check at least 60 rotating car preview intervals on Switch')
    parser.add_argument('--audio', action='store_true',
                        help='Require race music timing and uninterrupted stereo playback counters')
    args = parser.parse_args()
    journal = args.journal.read_text(encoding='utf-8-sig')
    problems = check(journal, host=args.host, preview=args.preview)
    if args.audio:
        problems.extend(check_audio(journal))
    for issue in problems:
        print(issue, file=sys.stderr)
    sys.exit(bool(problems))
