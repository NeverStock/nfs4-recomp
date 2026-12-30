"""Replay native simulation blocks against the translation on identical state.

Requires a direct projected Vita build and the corresponding Windows host.
Only audit objects are rebuilt. The shipping archive and VPK stay unchanged.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from check_vita_render_pairs import host_build_flags, host_libraries

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'vita/media'))
from bench_full_races import CASES
from bench_race import verify_direct


def build(build_dir, output, compiler, verify_visibility=False, opponents=False):
    host = build_dir / 'host'
    generated = build_dir / 'generated'
    objects = {obj.stem: obj for obj in host.glob('*.o')}
    sources = [ROOT/'vita/boot_runtime.cpp', ROOT/'vita/world.cpp']
    for source in sorted(generated.glob('nfs4_*.cpp')):
        if re.search(r'\b(?:check_simulation|try_simulation|check_pose|check_camera_probes|check_sleeping_tasks)\(', source.read_text()):
            sources.append(source)
    if len(sources) == 2 or not all(s.stem in objects for s in sources):
        raise RuntimeError('Missing projected translation or host objects')
    jobs = '#define NFS4_VEHICLE_JOBS 1' in (generated/'game.hpp').read_text()
    if opponents and not jobs:
        raise ValueError('Use --vehicle-jobs in vita/build.py before checking controller decisions')
    if jobs:
        sources.append(ROOT/'vita/vehicle_step.cpp')
    if verify_visibility:
        sources.append(ROOT/'vita/car_list.cpp')

    if opponents:
        from vita_rival_grid import with_opponents
        pad = output/'pad.cpp'
        pad.write_text(with_opponents((ROOT/'vita/pad.cpp').read_text()))
        sources.append(pad)

    flags = host_build_flags(build_dir)

    def compile_one(source):
        obj = output / (source.stem + '.o')
        subprocess.run([compiler, '-std=gnu++17', '-O2', '-include', 'algorithm',
                        '-I'+str(ROOT/'vita'), '-I'+str(generated), '-fwrapv',
                        '-fno-strict-aliasing', '-fno-exceptions', '-fno-rtti',
                        '-DNFS4_DIRECT_DRAWS', '-DNFS4_PROJECTED_PRECISION',
                        '-DNFS4_VERIFY_SIMULATION',
                        *flags,
                        *(['-DNFS4_CAR_LIST_VERIFY'] if source.name == 'car_list.cpp' else []),
                        '-c', source, '-o', obj], check=True)
        return obj

    with ThreadPoolExecutor(4) as pool:
        for obj in pool.map(compile_one, sources):
            objects[obj.stem] = obj
    exe = output / 'audit.exe'
    subprocess.run([compiler, *objects.values(), *host_libraries(host),
                    '-o', exe], check=True)
    return exe


def check_track(exe, disc, slot, frame, verify_visibility=False, opponents=False, finish=False):
    name, weather, night, _ = CASES[slot]
    work = exe.parent / f'track-{slot:02}'
    work.mkdir(exist_ok=True)
    env = dict(os.environ, NFS4_TRACE_START='1', NFS4_TRACE_NATIVE_SCENE='1',
               NFS4_TRACE_FULL_RACE='1', NFS4_TRACE_TRACK=str(slot), NFS4_TRACE_GLES='1',
               NFS4_TRACE_NIGHT=str(night), NFS4_TRACE_WEATHER=str(weather),
               NFS4_BOOT_TRACE_SECONDS='540', NFS4_TRACE_STOP_AFTER_CAPTURE='1',
               NFS4_TRACE_FRAME=str(work/'capture.ppm'), NFS4_TRACE_SCENE=str(frame))
    if finish:
        env.pop('NFS4_TRACE_STOP_AFTER_CAPTURE')
        env['NFS4_BOOT_TRACE_SECONDS'] = '2400'
    log = work / 'game.log'
    with log.open('w') as stream:
        result = subprocess.run([exe, disc], env=env, cwd=work, stdout=stream,
                                stderr=subprocess.STDOUT, timeout=2420 if finish else 560)
    text = log.read_text(errors='replace')
    if (result.returncode or 'Stopped at ' in text or (not finish and 'Host capture complete' not in text) or
            f'Host capture at frame {frame}' not in text or
            not re.search(fr'Native race scene loaded zTr{slot:02}[NSW]?\.grp', text, re.I)
            or f'Race weather {weather} night {night}' not in text):
        raise RuntimeError(f'{name} check failed\n{text[-470:]}')
    counts = {key: int(count) for key, count in
              re.findall(r'Simulation matched (\w+) (\d+) of \d+', text)}
    counts['sleeping_groups'] = max(map(int,re.findall(r'Simulation matched sleeping groups (\d+)',text)),default=0)
    if verify_visibility:
        counts['visibility'] = sum(map(int, re.findall(r'Car list visibility: (\d+)/', text)))
        if not counts['visibility']:
            raise RuntimeError(f'{name} never accepted a prepared car')
    for key in ('contacts', 'bodyParts', 'slot', 'advance', 'pose', 'material', 'scheduleNext', 'sleeping_groups'):
        if not counts.get(key):
            raise RuntimeError(f'{name} never used {key}')
    for groups, cars, joined, tail, player, ai, gravity in re.findall(
            r'Vehicle groups (\d+) cars (\d+) joined (\d+) tail (\d+) .*?player (\d+) AI (\d+) ground (\d+)', text):
        counts.update(zip(('vehicle_groups', 'cars', 'joined', 'tail', 'player', 'ai', 'vehicle_ground'),
                          map(int, (groups, cars, joined, tail, player, ai, gravity))))
    if '#define NFS4_VEHICLE_JOBS 1' in (exe.parent.parent/'generated/game.hpp').read_text() and not all(
            counts.get(k) for k in ('vehicle_groups','player','ai','vehicle_ground','joined')):
        raise RuntimeError(f'{name} missing vehicle coverage {counts}')
    for groups, traffic, rivals, remote in re.findall(
            r'AI groups (\d+) traffic (\d+) rivals (\d+) remote (\d+)', text):
        counts.update(zip(('ai_groups', 'traffic', 'rivals', 'remote'), map(int,(groups,traffic,rivals,remote))))
    if opponents and not counts.get('rivals'):
        raise RuntimeError(f'{name} no opponent decisions validated')
    options = exe.parent.parent/'arm-options.txt'
    if options.exists() and 'independent=1' in options.read_text():
        probes = re.findall(r'Simulation pipe frames (\d+) ticks (\d+) concurrent (\d+) updates (\d+) '
                            r'integrated (\d+) poses (\d+) cars (\d+)', text)
        if not probes or not counts.get('integrate'):
            raise RuntimeError(f'{name} no independent simulation coverage')
        counts.update(zip(('published','ticks','pending_ticks','updates','moving','poses','cars'),map(int,probes[-1])))
        if frame >= 1200 and not all(counts[k] for k in ('pending_ticks','moving','poses','cars')):
            raise RuntimeError(f'{name} missing independent simulation work {counts}')
    report = dict(track=name, slot=slot, matched_at_least=counts, counters=verify_direct(text))
    if finish:
        from replay_vita_stress import race_results
        report['race'] = race_results(name, text)
    print(name, counts, flush=True)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('disc', type=Path)
    parser.add_argument('--compiler', default='clang++')
    parser.add_argument('--tracks', nargs='+', type=int, choices=CASES, default=[7, 0, 6])
    parser.add_argument('--frame', type=int, default=1800)
    parser.add_argument('--verify-visibility', action='store_true',
                        help='Replay every accepted background car visibility calculation')
    parser.add_argument('--opponents',action='store_true',help='Check high-level decisions of three racing opponents')
    parser.add_argument('--finish', action='store_true', help='Keep verifying through two laps and 60 results frames')
    args = parser.parse_args()
    if len(set(args.tracks)) != len(args.tracks) or args.frame < 1:
        parser.error('Supply distinct tracks and a positive frame number')
    output = args.build.resolve()/('rival-audit' if args.opponents else 'simulation-audit')
    if args.finish:
        output = output.with_name(output.name+'-full')
    output.mkdir(exist_ok=True)
    exe = build(args.build.resolve(), output, args.compiler, args.verify_visibility, args.opponents)
    with ThreadPoolExecutor(3) as pool:
        data = list(pool.map(lambda t: check_track(exe, args.disc.resolve(), t, args.frame, args.verify_visibility, args.opponents, args.finish),
                             args.tracks))
    (output/'summary.json').write_text(json.dumps(data, indent=2)+'\n', encoding='utf8')


if __name__ == '__main__':
    main()
