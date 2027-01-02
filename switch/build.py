"""Build an SD-ready homebrew NRO from the existing desktop translation."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
VITA = ROOT / 'vita'
sys.path.insert(0, str(VITA))
from build import generate_sources
from ui_assets import embed


def build(args):
    version=(ROOT/'VERSION').read_text(encoding='ascii').strip()
    header=(ROOT/'shared/update/release.hpp').read_text(encoding='ascii')
    if f'#define NFS4_RELEASE_VERSION "{version}"' not in header.splitlines():
        raise SystemExit('Update the shared release header to match VERSION first.')
    work = args.work.resolve()
    sdk = args.sdk.resolve()
    gen, obj = work/'gen', work/'objects'
    gen.mkdir(exist_ok=True, parents=True)
    obj.mkdir(exist_ok=True, parents=True)
    nx, ports = sdk/'libnx', sdk/'portlibs/switch'
    a64 = sdk/'devkitA64'
    cross = (args.compiler or a64).resolve()/'bin'
    gxx = cross/'aarch64-none-elf-g++'
    tools = sdk/'tools/bin'
    os.environ['DEVKITPRO'] = sdk.as_posix()
    os.environ['PATH'] = os.pathsep.join((str(cross), str(tools), os.environ['PATH']))
    if not (nx/'lib/libnx.a').exists() or not all((ports/'lib'/lib).exists()
            for lib in ('libEGL.a','libcurl.a','libz.a')):
        raise SystemExit('Install the Switch SDK, libnx, switch-mesa, switch-libdrm_nouveau, switch-curl and switch-zlib.')
    if not (ROOT/'generated/nfs4.cs').exists():
        raise SystemExit('Run the game translation and tools/apply_patches.py first.')
    generated = generate_sources(gen, True, True, part_transforms=True)
    embed(gen/'font_data.hpp', (ROOT/'switch/font.a8.z').read_bytes())
    generated.append(ROOT/'switch/font.cpp')
    sources = [p for p in sorted(VITA.glob('*.cpp'))
               if p.name not in ('renderer_gxm.cpp', 'simulation_loop.cpp', 'vehicle_step.cpp')]
    sources.extend((VITA/'dev/entry.cpp', ROOT/'switch/launch.cpp', ROOT/'switch/update.cpp', *generated))
    # Put namespace-scope destructors in .fini_array. The Switch newlib
    # build has only 32 exit slots, also needed by EGL and game workers.
    # launch.cpp registers the array once, before the runtime callbacks.
    flags = ['-std=gnu++17','-O2','-march=armv8-a+crc+crypto','-mtune=cortex-a57',
             '-fno-use-cxa-atexit','-DNFS4_SWITCH_FINI_ARRAY',
             '-fPIE','-fwrapv','-ffunction-sections','-fdata-sections',
             '-fno-strict-aliasing','-fno-exceptions','-fno-rtti','-ffp-contract=off',
             '-D__SWITCH__','-DNFS4_HOST_NATIVE_SCENE','-DNFS4_DIRECT_DRAWS',
             '-DNFS4_PROJECTED_PRECISION','-I'+str(gen),'-I'+str(VITA),
             '-I'+str(nx/'include'),'-I'+str(ports/'include')]
    if args.compiler:
        # An upstream Arm GNU compiler can use the target sysroot from the
        # official devkitA64 distribution. Do not mix two newlib ABIs.
        target = a64/'aarch64-none-elf'
        gcc_version = next((target/'include/c++').iterdir()).name
        cxx = target/'include/c++'/gcc_version
        machine = cxx/'aarch64-none-elf'
        crt = a64/'lib/gcc/aarch64-none-elf'/gcc_version/'pic'
        flags += ['-nostdinc++']
        for inc in [cxx, machine/'pic', machine, cxx/'backward', target/'include']:
            flags += ['-isystem', str(inc)]
    stamp = hashlib.sha256(repr([str(gxx),flags]).encode()).hexdigest()
    def compile_one(source):
        out = obj/(source.stem+'.o')
        dep = out.with_suffix('.d')
        marker = out.with_suffix('.flags')
        if out.exists() and dep.exists() and marker.exists() and marker.read_text()==stamp:
            paths = dep.read_text().replace('\\\n',' ').split(': ',1)[-1].replace('\\','/')
            if all(Path(p).exists() and Path(p).stat().st_mtime_ns <= out.stat().st_mtime_ns for p in paths.split()):
                return out
        log = out.with_suffix('.log')
        with log.open('w') as f:
            rc = subprocess.call([gxx,*flags,'-MD','-MF',dep,
                                  '-c',source,'-o',out],stdout=f,stderr=subprocess.STDOUT)
        if rc:
            print(source.name, log.read_text(errors='replace')[:1300],flush=True)
            return None
        marker.write_text(stamp)
        return out
    print('Compiling',len(sources),'units for Switch',flush=True)
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        objects = list(pool.map(compile_one,sources))
    if None in objects:
        raise SystemExit(f'{objects.count(None)} compilation failures')
    link(objects,work,nx,ports,tools,gxx,flags,crt if args.compiler else None,version)


def verify_nro(data, icon, nacp):
    # Validate the actual loader offsets, including the relative asset offsets.
    entry, mod = struct.unpack_from('<II', data)
    size = struct.unpack_from('<I', data, 24)[0]
    if data[16:20] != b'NRO0' or entry != 0x14000020 or data[mod:mod+4] != b'MOD0':
        raise ValueError('Invalid NRO entry or module header')
    end = 0
    for segment in range(3):
        start, length = struct.unpack_from('<II', data, 32+8*segment)
        if start != end or not length or length % 4096:
            raise ValueError('Invalid NRO segment layout')
        end += length
    if end != size or data[size:size+4] != b'ASET':
        raise ValueError('Invalid NRO image size or asset header')
    for index, expected in enumerate((icon.read_bytes(), nacp.read_bytes(), b'')):
        start, length = struct.unpack_from('<QQ', data, size+8+16*index)
        if length != len(expected) or data[size+start:size+start+length] != expected:
            raise ValueError('Unexpected NRO asset contents')


def link(objects,work,nx,ports,tools,gxx,flags,crt,version):
    elf = work/'nfs4.elf'
    command = [gxx,*flags,'-o',elf,'-L'+str(ports/'lib'),'-L'+str(nx/'lib')]
    command.append('-Wl,--wrap=nvGpuChannelKickoff')
    command.append('-Wl,--wrap=envGetHeapOverrideAddr,--wrap=envGetHeapOverrideSize')
    if crt is None:
        command += ['-specs='+str(nx/'switch.specs')]
    else:
        command += ['-nostdlib','-Wl,-T,'+str(nx/'switch.ld'),
                    '-Wl,-pie,--no-dynamic-linker,--spare-dynamic-tags=0,--gc-sections,-z,text,-z,now',
                    '-Wl,-z,pack-relative-relocs,--build-id=sha1,-u,_start',
                    '-L'+str(crt),'-L'+str(nx.parent/'devkitA64/aarch64-none-elf/lib/pic'),
                    crt/'crti.o',crt/'crtbegin.o']
    response = work/'inputs.rsp'
    response.write_text(''.join('"'+p.as_posix()+'"\n' for p in objects))
    command += ['@'+str(response),'-Wl,--start-group','-lEGL','-lGLESv2','-lglapi','-ldrm_nouveau',
                '-lcurl','-lz','-lnx','-lstdc++','-lm','-lc','-lsysbase','-lpthread','-lgcc','-Wl,--end-group']
    if crt is not None:
        command += [crt/'crtend.o',crt/'crtn.o']
    subprocess.run(command,check=True)
    nacp = work/'nfs4.nacp'
    subprocess.run([tools/'nacptool','--create','Need for Speed 4: High Stakes','NFS4 community port',version,nacp],check=True)
    if nacp.read_bytes()[0x3060:0x3070].split(b'\0',1)[0]!=version.encode('ascii'):
        raise ValueError('NACP display version does not match the release')
    nro = work/'nfs4.nro'
    icon = ROOT/'switch/icon.jpg'
    subprocess.run([tools/'elf2nro',elf,nro,'--icon='+str(icon),'--nacp='+str(nacp)],check=True)
    data = nro.read_bytes()
    verify_nro(data, icon, nacp)
    if b'/releases/latest/download/nfs4-updates.txt' not in data:
        raise ValueError('Missing update channel in Switch release')
    dest = ROOT/'build/switch'
    dest.mkdir(parents=True,exist_ok=True)
    (dest/'nfs4.nro').write_bytes(data)
    with zipfile.ZipFile(dest/'NFS4-Switch.zip','w',zipfile.ZIP_DEFLATED) as z:
        z.writestr('switch/nfs4hs/nfs4.nro',data)
        z.write(ROOT/'LICENSE','switch/nfs4hs/LICENSE.txt')
        z.write(ROOT/'shared/update/micro-ecc/LICENSE.txt','switch/nfs4hs/micro-ecc-license.txt')
        z.write(ROOT/'switch/curl-license.txt','switch/nfs4hs/curl-license.txt')
        z.write(ROOT/'switch/README.md','switch/nfs4hs/README.md')
    with zipfile.ZipFile(dest/'NFS4-Switch.zip') as z:
        if z.testzip() or z.read('switch/nfs4hs/nfs4.nro') != data:
            raise ValueError('SD archive verification failed')
    print('Built',len(data),'bytes',hashlib.sha256(data).hexdigest())


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk',type=Path,default=os.getenv('DEVKITPRO','/opt/devkitpro'))
    parser.add_argument('--compiler',type=Path,help='Optional upstream Arm GNU toolchain matching the SDK major version')
    parser.add_argument('--work',type=Path,default=ROOT/'build/switch/work')
    parser.add_argument('--jobs',type=int,default=min(8,os.cpu_count() or 1))
    build(parser.parse_args())
