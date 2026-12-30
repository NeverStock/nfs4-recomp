"""Pre-sign checks. Validate embedded versions and exact installer/update pairs."""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import plistlib
import re
import struct
from zipfile import ZipFile
import zlib

ROOT = Path(__file__).resolve().parents[1]


def require(ok, message):
    if not ok:
        raise ValueError(message)


def validate(folder, pending_mac=False):
    version = (ROOT / 'VERSION').read_bytes().strip()
    header = (ROOT / 'shared/update/release.hpp').read_bytes()
    pub = re.search(rb'NFS4_SIGNER_HEX "([0-9a-f]{128})"', header)[1]
    marker = b'NFS4_RELEASE_VERSION "' + version + b'"'
    require(marker in header, 'Outdated update header, run Prepare')
    major, minor, patch = map(int, version.split(b'.'))

    def archive(path):
        z = ZipFile(path)
        require(not z.testzip(), f'Corrupt ZIP {path}')
        names = set()
        for item in z.infolist():
            name = item.filename
            p = PurePosixPath(name)
            require(not p.is_absolute() and '..' not in p.parts and '\\' not in name and ':' not in name
                    and name.casefold() not in names and (item.external_attr >> 28) != 10,
                    f'Invalid entry {name}')
            names.add(name.casefold())
            require(p.name.casefold() not in ('settings.json', 'graphics.cfg', 'updates.off') and
                    p.suffix.lower() not in ('.cue','.chd','.sav','.log','.dpapi','.pem','.ini','.pfx') and
                    (p.suffix.lower() != '.bin' or name == 'eboot.bin'), f'Private file {name}')
        return z

    def check_channel(data, platform, encoding):
        base = 'https://github.com/NeverStock/nfs4-recomp/releases/'
        require(base.encode(encoding) in data and
                'latest/download/nfs4-updates.txt'.encode(encoding) in data,
                f'Wrong update channel in {platform} executable')

    def managed(data, platform):
        check_channel(data, platform, 'utf-16le')
        require(marker in data and pub in data, f'Wrong version or key in {platform} executable')

    for rid in ('win-x64','linux-x64'):
        with archive(folder / f'NFS4-{rid}.zip') as z:
            require(z.read('VERSION').strip() == version, f'Wrong {rid} VERSION')
            managed(z.read('nfs4.exe' if rid == 'win-x64' else 'nfs4'), rid)
            renderer = 'nfs4-renderer.dll' if rid == 'win-x64' else 'libnfs4-renderer.so'
            require(b'nfs4_set_update_provider' in z.read(renderer), f'Stale {renderer}')
    windows = (folder / 'NFS4-win-x64.zip').read_bytes()
    setup = (folder / 'NFS4-win-x64-Setup.exe').read_bytes()
    require(hashlib.sha256(windows).hexdigest().encode('utf-16-le') in setup and windows in setup,
            'Setup does not contain the exact Windows update ZIP')
    del windows, setup

    with archive(folder / 'NFS4-Switch.zip') as z:
        nro = z.read('switch/nfs4hs/nfs4.nro')
        require(nro == (folder/'nfs4.nro').read_bytes() and pub in nro, 'Switch payload or key mismatch')
        check_channel(nro, 'Switch', 'ascii')
        aset, = struct.unpack_from('<I',nro,24)
        nacp, = struct.unpack_from('<Q',nro,aset+24)
        require(nro[aset:aset+4] == b'ASET' and
                nro[aset+nacp+0x3060:aset+nacp+0x3070].split(b'\0')[0] == version,
                'Switch NACP version mismatch')
    with archive(folder / 'NFS4-Vita.vpk') as z:
        require(z.read('eboot.bin') == (folder/'nfs4.self').read_bytes(), 'Vita update differs from VPK')
        sfo = z.read('sce_sys/param.sfo')
        expected = f'{major:02d}.{minor}{patch}'.encode() + b'\0'
        require(expected in sfo and b'NFSH00004\0' in sfo, 'Vita APP_VER or title ID mismatch')
        for entry in ('eboot.bin','install.self'):
            data = z.read(entry)
            segment, = struct.unpack_from('<Q',data,0x58)
            start, length = struct.unpack_from('<QQ',data,segment)
            code = zlib.decompress(data[start:start+length])
            if entry == 'eboot.bin':
                check_channel(code, 'Vita', 'ascii')
            require(pub in code and version+b'\0' in code, f'Vita key or version mismatch in {entry}')

    if pending_mac:
        prefix = 'NFS4-Mac-arm64/'
        with archive(ROOT/'build/macos/NFS4-Mac-arm64.zip') as z:
            require(z.read(prefix+'VERSION').strip() == version,'Wrong Apple Silicon kit version')
            managed(z.read(prefix+'published/nfs4'),'Mac kit')
            for part in ('vita/lan.cpp','shared/update/menu.hpp','macos/Info.plist'):
                require(z.read(prefix+part) == (ROOT/part).read_bytes(), f'Stale kit source {part}')
    else:
        base = 'Need for Speed 4꞉ High Stakes.app/Contents/'
        with archive(folder / 'NFS4-osx-arm64.zip') as z:
            info = plistlib.loads(z.read(base+'Info.plist'))
            require(all(info[k].encode() == version for k in ('CFBundleVersion','CFBundleShortVersionString')),
                    'Mac bundle version mismatch')
            require(z.read(base+'Resources/VERSION').strip()==version, 'Mac resource version mismatch')
            managed(z.read(base+'MacOS/nfs4'),'Mac')
            require(b'nfs4_set_update_provider' in z.read(base+'MacOS/libnfs4-renderer.dylib'),
                    'Mac menu provider missing')
    print('PASS version, public key, installer contents and update pairs for v'+version.decode())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory',type=Path)
    parser.add_argument('--pending-mac',action='store_true')
    args = parser.parse_args()
    validate(args.directory,args.pending_mac)
