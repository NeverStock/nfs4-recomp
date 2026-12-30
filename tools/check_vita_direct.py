"""Validate the production Vita draw sites with the Windows GLES host."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'vita/media'))
from bench_race import verify_direct
from deploy import TRACK_SLOTS
from audit_track_polygons import TRACK_NAMES

def check_missing_slot(args):
    # The retail course IDs skip 1. Forcing that internal slot used
    # to leave the loader waiting indefinitely for a missing texture.
    if set(TRACK_SLOTS) != set(TRACK_NAMES):
        raise RuntimeError('Device and host track lists disagree')
    env = dict(os.environ, NFS4_TRACE_START='1', NFS4_TRACE_TRACK='1',
               NFS4_TRACE_NATIVE_SCENE='1', NFS4_BOOT_TRACE_SECONDS='20')
    log = args.output/'missing-slot-01.log'
    with log.open('w') as stream:
        result = subprocess.run([args.exe, args.image], env=env, cwd=args.output,
                                stdout=stream, stderr=subprocess.STDOUT, timeout=30)
    message = 'Test track slot 1 unavailable: missing or empty ZTR01.GRP'
    text = log.read_text()
    if result.returncode != 2 or message not in text or 'Race track slot' in text:
        raise RuntimeError(f'Unexpected missing track result {result.returncode}: {text[-240:]}')
    return dict(slot=1, exit_code=result.returncode, reason=message)


def capture(case):
    track, weather, night = case
    tag = f'track-{track:02}-{weather}-{night}'
    path = args.output/tag
    env = dict(os.environ, NFS4_TRACE_START='1', NFS4_TRACE_NATIVE_SCENE='1',
               NFS4_TRACE_NIGHT=str(night), NFS4_TRACE_WEATHER=str(weather),
               NFS4_TRACE_TRACK=str(track), NFS4_BOOT_TRACE_SECONDS='210',
               NFS4_TRACE_FRAME=str(path), NFS4_TRACE_STOP_AFTER_CAPTURE='1',
               NFS4_TRACE_SCENE=','.join(map(str, args.frames)))
    for key in ('NFS4_TRACE_MENU_FRAME','NFS4_TRACE_HOLD_PREVIEW'):
        env.pop(key,None)
    with path.with_suffix('.log').open('w') as log:
        result = subprocess.run([args.exe, args.image], env=env, cwd=args.output, stdout=log,
                                stderr=subprocess.STDOUT, timeout=240)
    text = path.with_suffix('.log').read_text()
    if result.returncode or 'Host capture complete' not in text:
        raise RuntimeError(f'{tag} stopped: {text[-240:]}')
    counters = verify_direct(text)
    mesh = re.search(r'Native race scene loaded (zTr(\d+)[NSW]?\.grp)', text, re.I)
    if not mesh or int(mesh[2]) != track or f'Race weather {weather} night {night}' not in text:
        raise RuntimeError(f'{tag} track setup mismatch')
    if not re.search(r'[1-9]\d* car triangles', text):
        raise RuntimeError(f'{tag} has no active car draws')
    hashes = {}
    for frame in args.frames:
        data = (args.output/f'{tag}-{frame}.ppm').read_bytes()
        if not data.startswith(b'P6\n960 544\n255\n') or len(data)!=960*544*3+15:
            raise RuntimeError(f'{tag} frame {frame} incomplete')
        if len(set(data[15::113]))<32:
            raise RuntimeError(f'{tag} frame {frame} has insufficient colour variation')
        hashes[frame] = hashlib.sha256(data).hexdigest()
    if len(set(hashes.values()))<2:
        raise RuntimeError(f'{tag} has no motion')
    print(tag, mesh[1], counters, flush=True)
    return dict(track=TRACK_NAMES[track], asset=mesh[1], weather=weather, night=night,
                counters=counters, frame_sha256=hashes)

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('image', type=Path)
    parser.add_argument('--jobs', type=int, default=3)
    parser.add_argument('--tracks', type=int, choices=TRACK_NAMES, nargs='+', default=list(TRACK_NAMES))
    parser.add_argument('--frames', type=int, nargs='+', default=[240,365,420,500,501,502,650,780])
    args = parser.parse_args()
    args.image = args.image.resolve()
    args.exe = args.build.resolve()/'host/nfs4-host.exe'
    args.output = args.build.resolve()/'checks'
    args.output.mkdir(exist_ok=True)
    if len(args.frames)<2 or args.frames!=sorted(set(args.frames)):
        parser.error('Provide at least two increasing frame numbers')
    rejection = check_missing_slot(args)
    cases=[(t,int(t in (0,2,4,5)),int(t in (0,3,7))) for t in args.tracks]
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        results = list(pool.map(capture,cases))
    report = dict(host_sha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(), checks=results, missing_track=rejection)
    (args.output/'summary.json').write_text(json.dumps(report,indent=2)+'\n')
