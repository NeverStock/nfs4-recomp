"""Compare two existing Vita GLES hosts under identical synthetic timer inputs.

The test executables are temporary and never used for frame-rate measurements.
Each build supplies its own generated game code and renderer object files.
"""
import argparse
from audit_track_polygons import TRACK_NAMES
import json
import shutil
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
NATIVE = ROOT / 'vita'


def host_libraries(host):
    """Link new hosts with Winsock while keeping pre-LAN captures usable."""
    libraries = [host/'libEGL.a', host/'libGLESv2.a']
    if sys.platform == 'win32' and (host/'lan.o').is_file():
        libraries.append('-lws2_32')
    return libraries


def host_build_flags(build):
    """Match the host configuration when recompiling selected test objects."""
    options = build/'arm-options.txt'
    enabled = options.read_text().split() if options.is_file() else ()
    return [flag for option, flag in (
        ('independent=1', '-DNFS4_INDEPENDENT_SIM'),
        ('scene_jobs=1', '-DNFS4_SCENE_JOBS'),
        ('profile=1', '-DNFS4_PROFILE_FUNCTIONS'),
    ) if option in enabled]


def fixed_clock_host(build, out, compiler, *, overrides=(), previous_sources=None,
                     unit_flags=None, link_flags=()):
    native = NATIVE
    if previous_sources:
        # Restore the native headers used by the archived objects as well
        # as the sources that are recompiled to use the virtual clock.
        native = out.parent / 'fixture-native'
        shutil.copytree(NATIVE, native, ignore=shutil.ignore_patterns('__pycache__'))
        shutil.copytree(previous_sources, native, dirs_exist_ok=True)
        shared = previous_sources.parent / 'shared/graphics'
        if not shared.is_dir():
            shared = ROOT / 'shared/graphics'
        target = out.parent / 'shared/graphics'
        if shared.resolve() != target.resolve():
            shutil.copytree(shared, target, dirs_exist_ok=True)
    host = build / 'host'
    objects = {o.stem: o for o in host.glob('*.o')}
    if not all(name in objects for name in ('entry', 'devices', 'world', 'renderer')):
        raise ValueError(f'Compile the projected Windows host in {build} first')
    entry = (native / 'dev/entry.cpp').read_text()
    start = entry.index('u32 vblank_count() {')
    end = entry.index('#ifdef __vita__\nstruct RaceCapture', start)
    if entry[start:end].count('void wait_vblank()') != 1:
        raise ValueError('Clock implementation changed')
    entry = entry[:start] + '''
static std::uint64_t virtual_ticks;
u32 vblank_count(){return u32(++virtual_ticks/128);}
void wait_vblank(){virtual_ticks+=128;}
double trace_seconds(){return ++virtual_ticks/(60.*128.);}
''' + entry[end:]
    devices = (native / 'devices.cpp').read_text()
    start = devices.index('double seconds(){')
    end = devices.index('double rate(', start)
    devices = (devices[:start] + 'double seconds(){return trace_seconds();}\n' +
               devices[end:]).replace('namespace nfs4vita {', 'namespace nfs4vita {\ndouble trace_seconds();', 1)
    # Menu CD callbacks and SPU sample consumption affect game timing too.
    sources = [('devices', devices), ('entry', entry)]
    for source in ('cd', 'stream', 'sound'):
        directory = build/'generated' if source == 'sound' else native
        code = (directory / (source+'.cpp')).read_text()
        code = code.replace('std::chrono::steady_clock::now()', 'fixture_now()')
        code = code.replace('steady_clock::now()', 'fixture_now()')
        if source not in objects or 'fixture_now()' not in code:
            raise ValueError(f'Missing clock in {source}')
        sources.append((source, '''
#include <chrono>
namespace nfs4vita { double trace_seconds(); }
static auto fixture_now(){
    using namespace std::chrono;
    return steady_clock::time_point(duration_cast<steady_clock::duration>(
        duration<double>(nfs4vita::trace_seconds())));
}
''' + code))
    for source, code in overrides:
        if source not in objects:
            raise ValueError(f'Missing host object {source}')
        sources.append((source, code))
    out.mkdir(parents=True)
    flags = host_build_flags(build)
    for source, code in sources:
        path = out / (source+'.cpp')
        path.write_text(code)
        obj = path.with_suffix('.o')
        subprocess.run([compiler, '-std=gnu++17', '-O2', '-fwrapv', '-fno-strict-aliasing',
                        '-fno-exceptions', '-fno-rtti', '-DNFS4_DIRECT_DRAWS',
                        '-DNFS4_PROJECTED_PRECISION', '-DNFS4_HOST_NATIVE_SCENE',
                        *flags,
                        '-I'+str(native), '-I'+str(build/'generated'),
                        *(unit_flags or {}).get(source, ()), '-c', path, '-o', obj],
                       check=True)
        objects[source] = obj
    subprocess.run([compiler, *link_flags, *objects.values(), *host_libraries(host),
                    '-o', out/'nfs4-host.exe'], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reference', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('disc', type=Path)
    parser.add_argument('--reference-native', type=Path,
                        help='Overlay archived native sources and headers on the reference host')
    parser.add_argument('--compiler', default='clang++')
    parser.add_argument('--tracks', nargs='+', type=int, choices=TRACK_NAMES)
    parser.add_argument('--frames', nargs='+', type=int, default=[140, 240, 365, 420, 500, 780, 1080])
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if len(args.frames)<2 or args.frames!=sorted(set(args.frames)) or min(args.frames)<=0:
        parser.error('Provide at least two increasing positive frame numbers')
    if args.tracks and len(set(args.tracks))!=len(args.tracks):
        parser.error('Duplicate track')
    summaries = []
    for build in (args.reference, args.candidate):
        with TemporaryDirectory(prefix='nfs4-host-check-') as folder:
            temp = Path(folder)
            fixed_clock_host(build.resolve(), temp/'host', args.compiler,
                             previous_sources=args.reference_native if not summaries else None)
            cmd = [sys.executable, ROOT/'tools/check_vita_direct.py', temp, args.disc.resolve(),
                   '--frames', *map(str, args.frames)]
            if args.tracks:
                cmd += ['--tracks', *map(str, args.tracks)]
            subprocess.run(cmd, check=True)
            summaries.append(dict(build=build.name, **json.loads((temp/'checks/summary.json').read_text())))
    equal, different = 0, []
    for left, right in zip(*(s['checks'] for s in summaries), strict=True):
        if any(left[k] != right[k] for k in ('track', 'asset', 'weather', 'night')):
            raise ValueError('Mismatched capture conditions')
        if left['frame_sha256'].keys() != right['frame_sha256'].keys():
            raise ValueError('Mismatched frame numbers')
        for frame, digest in left['frame_sha256'].items():
            if digest == right['frame_sha256'][frame]:
                equal += 1
            else:
                different.append([left['track'], frame])
    args.output.write_text(json.dumps(dict(matched=equal, different=different,
        reference=summaries[0], candidate=summaries[1]), indent=2)+'\n', encoding='utf8')
    print('Identical captures', equal, 'different', len(different), flush=True)
    if different:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
