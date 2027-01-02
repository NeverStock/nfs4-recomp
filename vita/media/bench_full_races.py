"""Run two-lap races on a paired Vita and retain the display and result evidence."""
import argparse
from contextlib import closing
import csv
from hashlib import sha256
import json
from pathlib import Path
import re
import sys
import time
from zipfile import ZipFile

from bench_race import WINDOW, race_result, reserve_device, verify_direct
from check_race_pacing import GEOMETRY, MAIN_CPU, MAX_GAP, WORK
from deploy import ROOT, TITLE, deploy, query


# Same slots and conditions as tools/check_vita_direct.py.
CASES = {
    0: ('Snowy Ridge', 1, 1, 'S'), 2: ('Dolphin Cove', 1, 0, 'W'),
    3: ('Route Adonf', 0, 1, 'N'), 4: ('Kindiak Park', 1, 0, 'W'),
    5: ('Celtic Ruins', 1, 0, 'W'), 6: ('Landstrasse', 0, 0, ''),
    7: ('Durham Road', 0, 1, 'N'), 8: ('Raceway 2', 0, 0, ''),
    9: ('Raceway', 0, 0, ''), 10: ('Raceway 3', 0, 0, ''),
}
DATA = 'ux0:data/nfs4hs/'
APP = 'ux0:app/' + TITLE + '/'
END = re.compile(r'^Full race display scenes (\d+)-(\d+) intervals (\d+) us (\d+) peak (\d+) skipped (\d+) same (\d+)$', re.M)
LAP = re.compile(r'^Full race progress scene (\d+) lap (\d+) slice (\d+)/(\d+) state (\d+)$', re.M)
FINISH = re.compile(r'^Full race finish scene (\d+) laps 2/2 state 2$', re.M)
RESULTS = re.compile(r'^Full race results scene (\d+) frames (\d+)$', re.M)
SCREEN = 'Race capture 1, native GPU surface'
PPM_HEADER = b'P6\n320 181\n255\n'
PPM_SIZE = len(PPM_HEADER) + 320*181*3


def require(ok, message):
    if not ok:
        raise ValueError(message)


RETURNED = 'Full race returned to menu frames 120'


def check_transition(text, *, device=True):
    """Verify loading, results and actual menu draws after the race teardown."""
    require('Stopped at ' not in text and 'Full race cancelled' not in text, 'Stopped or cancelled')
    steps = list(re.finditer(r'^Loading stage (\d+) tick \d+$', text, re.M))
    require([int(step[1]) for step in steps] == list(range(1, 11)), 'Incomplete loading progress')
    finish = re.search(r'^Full race finish scene \d+ laps ([12])/\1 state 2$', text, re.M)
    results = list(RESULTS.finditer(text))
    require(finish and [int(row[2]) for row in results] == [1, 60] and
            steps[-1].end() < finish.start() < results[0].start() and
            int(results[1][1]) >= int(results[0][1]) + 59 and
            results[-1].end() < text.find(RETURNED), 'Missing or unordered race transitions')
    before = verify_direct(text[:results[-1].start()])
    after = verify_direct(text[:text.index(RETURNED)])
    require(after['frames'] >= before['frames'] + 120 and after['menu'] > before['menu'],
            'No menu draws after results')
    if device:
        for label in ('loading-start', 'loading-end', 'menu'):
            require(f'Transition {label} readback {PPM_SIZE}/{PPM_SIZE}' in text,
                    f'Missing display readback for {label}')


def check_route(text, slot):
    name, weather, night, suffix = CASES[slot]
    asset = f'zTr{slot:02d}{suffix}.grp'
    for msg in (f'Full race begin slot {slot} laps 2 mode 0 reverse 0',
                f'Race weather {weather} night {night}', f'Native race scene loaded {asset}'):
        require(msg in text, f'{name}: missing {msg}')
    require(not any(msg in text for msg in ('Stopped at ', 'Full race cancelled', 'Native race scene fallback')),
            f'{name}: stopped, interrupted or used fallback')
    finish = FINISH.search(text)
    results = [tuple(map(int, sample)) for sample in RESULTS.findall(text)]
    require(finish and len(results) == 2 and results[0][1] == 1 and results[1][1] == 60,
            f'{name}: missing finish or result frames')
    finish = int(finish[1])
    require(finish < results[0][0] and results[1][0] >= results[0][0] + 59,
            f'{name}: unordered finish and results')
    positions = [tuple(map(int, row)) for row in LAP.findall(text) if int(row[0]) < finish]
    sizes = {row[3] for row in positions}
    require(len(sizes) == 1 and min(sizes) >= 10, f'{name}: invalid route length')
    # Reject a finish marker with no corresponding traversal of the track.
    for lap in (0, 1):
        sectors = {4*s//count for _, lap_id, s, count, _ in positions if lap == lap_id and s < count}
        require(sectors == {0, 1, 2, 3}, f'{name}: incomplete traversal of lap {lap+1}')
    require(all(a[1] <= b[1] for a, b in zip(positions, positions[1:])), f'{name}: lap counter reset')
    require(any(int(row[3]) and int(row[4]) and int(row[6]) for row in GEOMETRY.findall(text)
                if 470 <= int(row[0]) < finish), f'{name}: missing resident car or reflections')
    return dict(slot=slot, track=name, asset=asset, weather=weather, night=night, laps=2,
                slices=next(iter(sizes)), finish_scene=finish, results_scene=results[0][0],
                result_frames=results[1][1], last_result_scene=results[1][0],
                recoveries=text.count('Full race recovery scene'), counters=verify_direct(text))


def analyse(text, slot):
    report = check_route(text, slot)
    for msg in ('Native VITA gxm surface 960 x 544', 'Native perspective and depth probe passed',
                'CPU fixed point, transform and lighting checks passed', 'One-shot device driving test enabled'):
        require(msg in text, f'Unverified device startup: {msg}')
    draws = re.findall(r'(\d+) GXM / (\d+) guest primitives', text)
    require(draws and all(int(new) and not int(old) for new, old in draws), 'Unverified native draws')
    display = END.search(text)
    require(display, 'No end-to-end display timing')
    start, end, n, duration, peak, skipped, same = map(int, display.groups())
    require(0 < start < 470 and end >= report['last_result_scene'] - 1 and 0 < n <= end-start
            and duration > 0, 'Incomplete end-to-end sample')
    clocks = re.search(r'Game clocks MHz: CPU (\d+) GPU (\d+)', text)
    require(clocks, 'Missing clock readings')
    rows = [line for line in text.splitlines() if WINDOW.fullmatch(line)]
    main = list(map(float, MAIN_CPU.findall(text)))
    work = WORK.findall(text)
    require(len(rows) >= 2 and len(rows) == len(work) == len(main), 'Missing CPU samples')
    windows = []
    for i, line in enumerate(rows):
        elapsed, rate, p95, misses, repeats = WINDOW.fullmatch(line).groups()
        windows.append(dict(seconds=float(elapsed), fps=float(rate), p95_ms=float(p95),
                            maximum_ms=float(MAX_GAP.search(line)[1]), skipped=int(misses),
                            same=int(repeats), main_ms=main[i],
                            stage_ms=dict(zip(('world','cars','commands','other'), map(float,work[i])))))
    driving_fps, regular = race_result(rows)
    fps = n * 1_000_000 / duration
    report.update(first_scene=start, last_scene=end, intervals=n, elapsed_us=duration,
                  cpu_mhz=int(clocks[1]), gpu_mhz=int(clocks[2]),
                  lighting_worker='CPU terrain lighting worker 1' in text,
                  scene_gaps=end-start-n, average_fps=round(fps, 2), maximum_ms=peak/1000,
                  skipped_vblanks=skipped, same_vblank=same, first600=round(race_result(rows[:2])[0], 2),
                  measured_windows=len(windows), window_fps=round(driving_fps,2),
                  worst_window=min(w['fps'] for w in windows),
                  peak_main_ms=max(main), windows=windows,
                  paced_60=regular and 59.5 <= fps <= 60.5 and skipped == same == 0 and end-start == n)
    from frame_trace import race_clocks
    report.update(race_clocks(text))
    return report


def check_screen(image, expected):
    require(len(image) == PPM_SIZE and image.startswith(PPM_HEADER), 'Invalid result capture format')
    require(sha256(image).hexdigest() == expected, 'Invalid result capture hash')
    require(len(set(image[len(PPM_HEADER)::37])) >= 16, 'Empty result capture')


def download_trace(api, client, folder, text):
    from frame_trace import trace_size
    size = trace_size(text)
    remote = api.remote_path(DATA+'frame-times.bin')
    def digest():
        return api.checked(query(client,'FILE_HASH '+remote))['sha256']
    expected = digest()
    blob = bytearray()
    for attempt in range(48):
        try:
            api.checked(client.request('KEEP_AWAKE 600'))
            requests = (f'FILE_READ {remote} {off} {min(4096,size-off)}'
                        for off in range(len(blob), size, 4096))
            if len(blob) < size:
                with closing(client.request_series(requests)) as replies:
                    for reply in replies:
                        row = api.checked(reply)
                        block = bytes.fromhex(row['data_hex'])
                        require(row['offset'] == len(blob) and
                                row['bytes'] == len(block) == min(4096,size-len(blob)), 'Invalid trace block')
                        blob.extend(block)
            if len(blob) == size:
                require(sha256(blob).hexdigest() == expected == digest(), 'Trace changed')
                (folder/'frame-times.bin').write_bytes(blob)
                (folder/'frame-times.sha256').write_text(expected+'\n')
                return
        except (api.BridgeError, OSError):
            print('Resuming trace at byte', len(blob), flush=True)
            time.sleep(1)
    raise TimeoutError('Cannot retrieve complete frame trace')


def recheck(folder, slot, package_hash, binary_hash):
    saved = json.loads((folder/'result.json').read_text())
    data = (folder/'startup.log').read_bytes()
    result = analyse(data.decode(errors='replace').rpartition('\n')[0].replace('\r',''), slot)
    check_screen((folder/'results.ppm').read_bytes(), saved['screen_sha256'])
    result.update(vpk_sha256=package_hash, eboot_sha256=binary_hash,
                  log_sha256=sha256(data).hexdigest(), screen_sha256=saved['screen_sha256'])
    require(result == saved, f'{folder}: benchmark evidence differs from recorded result')
    if b'Frame trace rows' in data:
        from frame_trace import verify
        verify(folder)
    print(result['track'], nfmt(result), flush=True)
    return result


def write_windows(root, records):
    """Link each timing window to a real lap sample and line in its journal."""
    fields = ('track', 'window', 'journal_line', 'scene', 'lap', 'slice', 'slices', 'fps',
              'p95_ms', 'maximum_ms', 'skipped', 'same', 'main_ms', 'world_ms', 'cars_ms',
              'commands_ms', 'other_ms', 'main_over_budget')
    with (root/'windows.csv').open('w', newline='', encoding='utf-8') as handle:
        writer = csv.DictWriter(handle, fieldnames=fields)
        writer.writeheader()
        for r in records:
            journal = root/f"track-{r['slot']:02d}"/'startup.log'
            timing = iter(r['windows'])
            sample = None
            index = 0
            for number, line in enumerate(journal.read_text(errors='replace').splitlines(), 1):
                progress = LAP.fullmatch(line)
                if progress:
                    scene, lap, section, count, state = map(int, progress.groups())
                    if 470 <= scene < r['finish_scene'] and lap < 2 and section < count:
                        sample = dict(scene=scene, lap=lap+1, slice=section, slices=count)
                if not WINDOW.fullmatch(line):
                    continue
                index += 1
                w = next(timing)
                values = {key: w[key] for key in fields if key in w}
                values.update({key+'_ms': value for key, value in w['stage_ms'].items()})
                writer.writerow(dict(track=r['track'], window=index, journal_line=number,
                                     main_over_budget=int(w['main_ms'] > 1000/60),
                                     **(sample or {}), **values))
                sample = None
            require(index == len(r['windows']), 'Journal changed during verification')


def check_trial(text, requested):
    if requested is None:
        return
    records = re.findall(r'^Vita trial (\d+) hits (\d+) waits (\d+) errors (\d+)$',text,re.M)
    require(len(records)==2 and all(int(r[0])==requested for r in records),
            f'Wrong trial or incomplete log for mode {requested}')


def check_geometry_workers(text, requested):
    if requested is not None:
        workers = re.findall(r'^Geometry preparation workers (\d+)\s*$', text, re.M)
        require(workers == [str(requested)], f'Requested {requested} geometry workers, got {workers}')


def run(args, slot, api, client, folder, package_hash, binary_hash):
    folder.mkdir(parents=True, exist_ok=False)
    journal = folder / 'startup.log'
    request = client.request
    def remote_hash(path):
        return api.checked(query(client,'FILE_HASH '+api.remote_path(path)))['sha256']
    def checkpoint():
        status = api.checked(query(client,'STATUS'))
        print(slot, 'battery', status.get('battery_percent_api'), 'charging', status.get('charging_api'), flush=True)
        api.checked(query(client,'KEEP_AWAKE 600'))
    checkpoint()
    require(sha256(args.package.read_bytes()).hexdigest() == package_hash, 'Package changed')
    name, args.weather, args.night, _ = CASES[slot]
    args.track = slot
    print('Starting', name, flush=True)
    last_renewal = time.monotonic()
    def upload_heartbeat():
        nonlocal last_renewal
        if time.monotonic() - last_renewal >= 120:
            checkpoint()
            last_renewal = time.monotonic()
    deploy(args, heartbeat=upload_heartbeat)
    require(remote_hash(APP+'eboot.bin') == binary_hash, 'Installed eboot differs from the package')
    marker = api.remote_path(DATA+'test-drive.once')
    path = api.remote_path(DATA+'startup.log')
    time.sleep(4)
    data = bytearray()
    start = last_data = lease = time.monotonic()
    consumed = False
    report_seen = None
    while time.monotonic()-start < args.timeout:
        now = time.monotonic()
        if now-last_data > 160:
            raise TimeoutError(f'{name}: no more journal data')
        try:
            if now-lease >= 210:
                checkpoint()
                lease = now
            if not consumed:
                state = request('FILE_HASH '+marker)
                if state.get('ok'):
                    time.sleep(2)
                    continue
                if state.get('code') != -2147418110:
                    api.checked(state)
                consumed = True
            reply = api.checked(request(f'FILE_READ {path} {len(data)} 4096'))
        except (api.BridgeError, OSError):
            time.sleep(3)
            continue
        chunk = bytes.fromhex(reply['data_hex'])
        require(reply['offset'] == len(data) and reply['bytes'] == len(chunk), 'Journal offsets changed')
        if not chunk:
            time.sleep(3)
            continue
        last_data = time.monotonic()
        data.extend(chunk)
        with journal.open('ab') as handle:
            handle.write(chunk)
        text = data.decode(errors='replace').rpartition('\n')[0].replace('\r','')
        if 'Full race cancelled' in text:
            raise KeyboardInterrupt('Physical input cancelled the test')
        if 'Stopped at ' in text:
            raise RuntimeError(text.split('Stopped at ')[-1][:120])
        progress = LAP.findall(text)
        if progress and (progress[-1][1] != report_seen or int(progress[-1][0]) % 3000 == 0):
            print(name, 'scene, lap, slice, length, state', *progress[-1], flush=True)
            report_seen = progress[-1][1]
        if getattr(args, 'return_menu', False) and RETURNED not in text:
            continue
        if END.search(text) and (SCREEN in text or 'file write error' in text) and (
                not args.profile_frames or 'Frame trace rows' in text or 'Frame trace aborted' in text):
            break
    else:
        raise TimeoutError(f'{name}: no complete race within {args.timeout} seconds')
    check_geometry_workers(text, getattr(args,'geometry_workers',None))
    check_trial(text, getattr(args,'trial',None))
    report = analyse(text, slot)
    if getattr(args, 'return_menu', False):
        check_transition(text)
    report.update(vpk_sha256=package_hash, eboot_sha256=binary_hash, log_sha256=sha256(data).hexdigest())
    (folder/'result.json').write_text(json.dumps(report,indent=2)+'\n')
    require(SCREEN in text, 'Result capture failed')
    filename = DATA+'race-results.ppm'
    expected = remote_hash(filename)
    size = PPM_SIZE
    image = bytearray()
    for attempt in range(8):
        commands = (f'FILE_READ {api.remote_path(filename)} {off} {min(4096,size-off)}'
                    for off in range(len(image),size,4096))
        try:
            with closing(client.request_series(commands)) as replies:
                for reply in replies:
                    reply = api.checked(reply)
                    require(reply['offset'] == len(image),'Unexpected screenshot offset')
                    image.extend(bytes.fromhex(reply['data_hex']))
            if len(image) == size:
                break
        except (api.BridgeError,OSError):
            time.sleep(1)
    check_screen(image, expected)
    (folder/'results.ppm').write_bytes(image)
    report.update(screen_sha256=expected)
    (folder/'result.json').write_text(json.dumps(report,indent=2)+'\n')
    print(name, nfmt(report), flush=True)
    if args.profile_frames or 'Frame trace rows' in text:
        from frame_trace import verify
        checkpoint()
        download_trace(api, client, folder, text)
        verify(folder)
    return report


def nfmt(r):
    return (f"{r['laps']} laps, {r['result_frames']} result frames, {r['intervals']} intervals, "
            f"{r['average_fps']:.2f} fps, worst window {r['worst_window']:.2f}, "
            f"skipped {r['skipped_vblanks']}, repeated {r['same_vblank']}, stable 60 {r['paced_60']}")


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('host', nargs='?')
    parser.add_argument('--return-menu', action='store_true', help='verify loading and 120 menu frames after results')
    parser.add_argument('--recheck', action='store_true', help='verify saved races offline against the VPK')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--tracks', type=int, choices=CASES, nargs='+', default=list(CASES))
    parser.add_argument('--package', type=Path, default=ROOT/'build/vita/NFS4-High-Stakes.vpk')
    parser.add_argument('--bridge', type=Path, default=ROOT.parent/'vita-agent-bridge')
    parser.add_argument('--timeout', type=int, default=1500, help='seconds per race, excluding installation')
    parser.add_argument('--require-60', action='store_true')
    parser.add_argument('--geometry-workers', type=int, choices=(1,2),
                        help='request and verify the number of geometry workers for each full race')
    parser.add_argument('--trial',type=int,choices=(0,1,2,3,4,5,7,8),
                        help='request a single experiment from a trials VPK')
    parser.add_argument('--profile-frames', action='store_true', help='require a verified GPU/display trace for each track')
    args = parser.parse_args()
    if args.recheck == bool(args.host):
        parser.error('Specify a paired host or --recheck')
    if len(args.tracks) != len(set(args.tracks)):
        parser.error('Duplicate track slots')
    digest = sha256(args.package.read_bytes()).hexdigest()
    with ZipFile(args.package) as archive:
        binary = sha256(archive.read('eboot.bin')).hexdigest()
    print('Benchmark VPK SHA-256',digest,flush=True)
    records = []
    if args.recheck:
        for track in args.tracks:
            records.append(recheck(args.output/f'track-{track:02d}', track, digest, binary))
            if args.return_menu:
                journal = args.output/f'track-{track:02d}'/'startup.log'
                check_transition(journal.read_text(errors='replace'))
            if args.trial is not None:
                journal = args.output/f'track-{track:02d}'/'startup.log'
                check_trial(journal.read_text(errors='replace'),args.trial)
            if args.geometry_workers is not None:
                journal = args.output/f'track-{track:02d}'/'startup.log'
                check_geometry_workers(journal.read_text(errors='replace'), args.geometry_workers)
            if args.profile_frames:
                require('Frame trace rows' in (args.output/f'track-{track:02d}'/'startup.log').read_text(errors='replace'),
                        'No frame trace in journal')
        write_windows(args.output, records)
        (args.output/'verified.json').write_text(json.dumps(records,indent=2)+'\n')
    else:
        args.launch = args.full_race = args.test_drive = True
        sys.path.insert(0, str(args.bridge/'pc'))
        import vita_bridge as api
        client = api.Client(args.host, api.load_key(args.bridge/'pairing/pc-key.txt'))
        with reserve_device(args.host):
            try:
                for track in args.tracks:
                    result = run(args, track, api, client, args.output/f'track-{track:02d}', digest, binary)
                    records.append(result)
                    (args.output/'summary.json').write_text(json.dumps(records,indent=2)+'\n')
            finally:
                api.checked(query(client,'KEEP_AWAKE 0'))
    if args.require_60:
        for r in records:
            folder = args.output/f"track-{r['slot']:02d}"
            if b'Frame trace rows' in (folder/'startup.log').read_bytes():
                frames = json.loads((folder/'frames.json').read_text())['full']
                if frames['missed'] or frames['same'] or not 59.5 <= frames['flip_fps'] <= 60.5:
                    raise SystemExit(f"{r['track']} missed display cadence at VBlank")
            if not r['paced_60']:
                raise SystemExit(f"{r['track']} missed frame submission cadence")
