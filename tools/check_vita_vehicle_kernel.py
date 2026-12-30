"""Check isolated vehicle arithmetic against a compiled Vita Windows host."""
import argparse
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from check_vita_render_pairs import host_libraries

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('--compiler', default='clang++')
    args = parser.parse_args()
    host = args.build.resolve()/'host'
    existing = [p for p in host.glob('*.o') if p.stem not in ('entry', 'vehicle_kernel', 'vehicle_step')]
    header = host.parent/'generated/game.hpp'
    if (not (host/'vehicle_kernel.o').exists() or not header.exists() or
            '#define NFS4_VEHICLE_JOBS 1' not in header.read_text()):
        parser.error('Compile the direct projected host with --vehicle-jobs first')
    flags = [args.compiler, '-std=gnu++17', '-O2', '-fwrapv', '-fno-strict-aliasing',
             '-fno-rtti', '-fno-exceptions', '-DNFS4_DIRECT_DRAWS', '-DNFS4_PROJECTED_PRECISION',
             '-DNFS4_HOST_NATIVE_SCENE', '-DNFS4_SCENE_JOBS', '-I'+str(ROOT/'vita'), '-I'+str(host.parent/'generated')]
    with TemporaryDirectory(prefix='nfs4-vehicle-') as folder:
        out = Path(folder)
        subprocess.run([*flags, '-Dmain=unused_entry', '-c', ROOT/'vita/dev/entry.cpp',
                        '-o', out/'entry.o'], check=True)
        subprocess.run([*flags, ROOT/'tools/test_vita_vehicles.cpp', out/'entry.o', *existing,
                        *host_libraries(host), '-o', out/'vehicles.exe'], check=True)
        subprocess.run([out/'vehicles.exe'], cwd=out, check=True, timeout=90)


if __name__ == '__main__':
    main()
