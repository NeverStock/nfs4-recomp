"""Test desktop and console disc checks against a local, read-only US BIN."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIZE = 733165440


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bin', type=Path)
    parser.add_argument('--chd', type=Path, help='Optional lossless conversion of the same disc')
    parser.add_argument('--cxx', default='c++')
    args = parser.parse_args()
    image = args.bin.resolve(strict=True)
    if image.stat().st_size != SIZE:
        parser.error('Expected a 733,165,440-byte raw US BIN')
    project = ROOT / 'tools/disc-checks'
    subprocess.run(['dotnet', 'build', project, '-c', 'Release'], check=True)
    checker = project / 'bin/Release/net10.0/disc-checks.dll'

    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        native = folder / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([args.cxx, '-std=c++17', '-O2', ROOT / 'tools/check_disc.cpp', '-o', native], check=True)

        def expect(command, message, success=False):
            run = subprocess.run(command, cwd=folder, capture_output=True, text=True, timeout=180)
            if run.returncode != (0 if success else 1) or message not in run.stdout + run.stderr:
                raise RuntimeError(f'{command}: {run.returncode}\n{run.stdout}{run.stderr}')

        cue = folder / 'test.cue'
        boot = ['dotnet', checker, cue]
        raw = folder / 'disc.bin'
        console = [native, raw]

        def select(path, mode='MODE2/2352'):
            cue.write_text(f'FILE "{path}" BINARY\n  TRACK 01 {mode}\n    INDEX 01 00:00:00\n')

        select(image)
        expect(boot, 'Verified US', True)
        select(image, 'MODE1/2352')
        expect(boot, 'MODE2/2352')
        select(raw)
        expect(boot, 'missing')
        expect(console, 'not found')
        raw.write_bytes(b'bad')
        expect(boot, 'Unexpected disc size')
        expect(console, 'Incorrect BIN size')
        with raw.open('wb') as output:
            output.truncate(SIZE)
        expect(boot, 'checksum mismatch')
        expect(console, 'checksum mismatch')
        raw.unlink()
        broken = folder / 'invalid.chd'
        broken.write_bytes(b'MComprHD')
        expect(['dotnet', checker, broken], 'Cannot read')
        if args.chd:
            chd = ['dotnet', checker, args.chd.resolve(strict=True)]
            expect(chd, 'Verified US', True)
            expect(chd, 'Verified US', True)

        # Exercise the exact split layout expected by the console loader.
        subprocess.run([sys.executable, ROOT / 'vita/disc_parts.py', image, folder], check=True)
        expect(console, 'Verified', True)
        cached = (folder / 'disc.bin.verified').exists()
        expect(console, 'Cached' if cached else 'Verified', True)
        part = folder / 'disc.bin.100'
        before = part.stat().st_mtime
        with part.open('r+b') as data:
            byte = data.read(1)[0]
            data.seek(0)
            data.write(bytes([byte ^ 1]))
        os.utime(part, (before + 10, before + 10))
        expect(console, 'checksum mismatch')
        part.unlink()
        expect(console, 'Missing BIN part')
    print('PASS desktop and console disc compatibility')


if __name__ == '__main__':
    main()
