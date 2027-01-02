"""Build a development title that stops and reports the first missing PC runtime service."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import re
import shutil
import struct
import subprocess
import zipfile
import zlib
from translate import ROOT, write
from build import generate_sources
import pvr_paths

def run(*args):
    subprocess.run(list(map(str,args)),check=True)

def check_release_self(data, helper):
    """Check the compressed SELF actually shipped, including its update key."""
    if data[:4]!=b'SCE\0' or len(data)<4096:
        raise ValueError('Invalid Vita SELF')
    # A normal homebrew helper and a safe game, both compressed by vita-make-fself.
    qword=lambda offset: struct.unpack_from('<Q',data,offset)[0]
    auth=qword(qword(0x38))
    if auth!=(0x2f00000000000001 if helper else 0x2f00000000000002):
        raise ValueError('Unexpected homebrew permissions')
    start,length,compression,mode=struct.unpack_from('<QQQQ',data,qword(0x58))
    if (compression,mode)!=(2,2) or start+length>len(data):
        raise ValueError('Unexpected VitaSDK segment format')
    program=zlib.decompress(data[start:start+length])
    header=(ROOT/'shared/update/release.hpp').read_text()
    key=re.search(r'#define NFS4_SIGNER_HEX "([0-9a-f]{128})"',header)
    if not key:
        raise ValueError('Missing release verifier key')
    required=[key[1].encode(),(ROOT/'VERSION').read_bytes().strip()+b'\0',b'NFS4-UPDATE-1 ']
    if helper:
        required.extend([b'ux0:app/NFSH00004/nfs4-a.self',b'ux0:app/NFSH00004/nfs4-b.self'])
    else:
        required.extend([b'UPDATES',b'UPDATE NOW',b'AUTO ON',b'AUTO OFF',
                         b'app0:install.self',b'ux0:data/nfs4hs/updates.off'])
    if any(word not in program for word in required):
        raise ValueError('Incomplete Vita updater or outdated release signing header')

def package_vita(tool, dev, package, release=None):
    title = 'Need for Speed 4: High Stakes'
    app_ver = '00.02'
    if release:
        version = (ROOT/'VERSION').read_text().strip()
        if f'#define NFS4_RELEASE_VERSION "{version}"' not in (ROOT/'shared/update/release.hpp').read_text():
            raise ValueError('Regenerate the update header from VERSION before packaging')
        major, minor, patch = map(int,version.split('.'))
        if major>99 or minor>9 or patch>9:
            raise ValueError('Assign a new Vita APP_VER mapping before publishing this version')
        app_ver = f'{major:02d}.{minor}{patch}'
    run(tool('vita-mksfoex'), '-s', 'TITLE_ID=NFSH00004', '-s', 'APP_VER='+app_ver,
        '-s', 'STITLE=' + title, title, dev/'param.sfo')
    resources = ('icon0.png', 'pic0.png', 'livearea/contents/template.xml',
                 'livearea/contents/bg.png', 'livearea/contents/startup.png')
    files = {'sce_sys/' + name: ROOT/'vita/sce_sys'/name for name in resources}
    if release:
        files.update({'install.self': dev/'install.self', 'NOTICE.txt': release/'NOTICE.txt'})
    additions = [arg for dest, src in files.items() for arg in ('-a', f'{src}={dest}')]
    run(tool('vita-pack-vpk'), '-s', dev/'param.sfo', '-b', dev/'eboot.bin', *additions, package)
    files.update({'eboot.bin': dev/'eboot.bin', 'sce_sys/param.sfo': dev/'param.sfo'})
    with zipfile.ZipFile(package) as f:
        if f.testzip() or sorted(f.namelist())!=sorted(files) or any(f.read(name) != src.read_bytes() for name, src in files.items()):
            raise ValueError('invalid VPK')
        if release:
            check_release_self(f.read('eboot.bin'),False)
            check_release_self(f.read('install.self'),True)
    if release:
        shutil.copyfile(dev/'eboot.bin',package.parent/'nfs4.self')

def build(args):
    sdk=args.sdk.resolve()
    out=args.output.resolve()
    options=out/'arm-options.txt'
    lto=not args.host and options.exists() and 'lto=1' in options.read_text()
    gen=out/'generated'
    native=ROOT/'vita'
    if args.verify_simulation and not args.host:
        raise ValueError('--verify-simulation is for host builds only')
    if args.release and args.host:
        raise ValueError('--release builds the portable Vita package only')
    dev=out/('host-simulation' if args.verify_simulation else 'host' if args.host else 'dev')
    dev.mkdir(parents=True,exist_ok=True)
    ext='.exe' if os.name=='nt' else ''
    tool=lambda name: sdk/'bin'/(name+ext)
    archive=out/'libnfs4-vita.a'
    if args.host and not options.exists():
        generated_sources=generate_sources(gen,projected=True,direct=True)
        projected=True
    else:
        generated_sources=list(gen.glob('*.cpp'))
        projected=options.exists() and 'projected=1' in options.read_text()
    headers=(gen/'game.hpp').read_text()
    def find_missing(nm, files):
        symbols=subprocess.check_output([nm,'-g','-C','--defined-only',*files],text=True)
        existing=set(re.findall(r' [TW] nfs4vita::(\w+)\(',symbols))
        missing=[]
        traps=['#include "game.hpp"','#include "platform.hpp"','namespace nfs4vita {']
        for result,name,params in re.findall(r'^(void|u32|float) (\w+)\((.*?)\);$',headers,re.M):
            if name in existing:continue
            if name.startswith(('main_','front_','nfs4_')):raise ValueError('missing game function '+name)
            params=re.sub(r'\s*=\s*[^,)]+','',params)
            traps.append(f'{result} {name}({params}) {{ unavailable("{name}"); }}')
            missing.append(name)
        write(dev/'unimplemented.cpp','\n'.join(traps+['}'])+'\n')
        write(dev/'unimplemented.txt','\n'.join(missing)+'\n')
        return missing
    cpp=args.host or tool('arm-vita-eabi-g++')
    includes=['-I'+str(native),'-I'+str(gen)]
    flags=['-std=gnu++17','-fwrapv','-fno-strict-aliasing','-fno-exceptions','-fno-rtti']
    if not args.host and args.system_clocks:flags.append('-DNFS4_SYSTEM_CLOCKS')
    if projected:flags.append('-DNFS4_PROJECTED_PRECISION')
    if '#define NFS4_DIRECT_DRAWS' in headers:flags.append('-DNFS4_DIRECT_DRAWS')
    additions=[native/'dev/entry.cpp',dev/'unimplemented.cpp']
    if options.exists() and 'independent=1' in options.read_text():flags.append('-DNFS4_INDEPENDENT_SIM')
    if options.exists() and 'scene_jobs=1' in options.read_text():flags.append('-DNFS4_SCENE_JOBS')
    if args.host:
        flags.append('-DNFS4_HOST_NATIVE_SCENE')
        if args.verify_simulation:flags.append('-DNFS4_VERIFY_SIMULATION')
        if options.exists() and 'profile=1' in options.read_text():flags.append('-DNFS4_PROFILE_FUNCTIONS')
        sources=generated_sources+list(native.glob('*.cpp'))+[additions[0]]
        def compile_host(src):
            obj=dev/(src.stem+'.o')
            deps=[src,native/'runtime.hpp',native/'direct_draw.hpp',gen/'game.hpp',Path(__file__)]
            if options.exists():
                deps.append(options)
            if projected and src.stem.startswith('nfs4_'):
                deps.extend([native/'register_span.hpp',native/'projected_state.hpp',gen/'projected_cpu.hpp'])
            if not re.fullmatch(r'(main|front|nfs4)_\d+|tables',src.stem):
                deps.extend([*native.rglob('*.hpp'),*(ROOT/'shared/graphics').glob('*.hpp'),gen/'precision.hpp'])
            if src.name=='renderer.cpp':
                deps.extend([gen/'shaders.hpp'])
            if projected and src.name=='car_list.cpp':
                deps.append(gen/'car_visibility.inc')
            if not obj.exists() or obj.stat().st_mtime_ns<max(d.stat().st_mtime_ns for d in deps):
                extra=['-I'+str(pvr_paths.headers)] if src.name=='renderer.cpp' else []
                run(cpp,*includes,*extra,*flags,'-O2','-c',src,'-o',obj)
            return obj
        with ThreadPoolExecutor(max_workers=8) as pool:
            objs=list(pool.map(compile_host,sources))
        missing=find_missing(cpp.with_name('llvm-nm'+ext),objs)
        objs.append(compile_host(additions[1]))
        renderer=(native/'renderer.cpp').read_text()
        imports=[]
        for dll,prefix in [('libEGL','egl'),('libGLESv2','gl')]:
            names=sorted(set(re.findall(r'\b('+prefix+r'[A-Z]\w+)\(',renderer)))
            definition=dev/(dll+'.def')
            write(definition,'LIBRARY '+dll+'.dll\nEXPORTS\n'+'\n'.join(names)+'\n')
            library=dev/(dll+'.a')
            run(cpp.with_name('llvm-dlltool'+ext),'-m','i386:x86-64','-d',definition,'-l',library)
            imports.append(library)
        run(cpp,*objs,*imports,'-lws2_32','-o',dev/'nfs4-host.exe')
    else:
        missing=find_missing(tool('arm-vita-eabi-gcc-nm' if lto else 'arm-vita-eabi-nm'),[archive])
        # Match the game archive for the platform wrappers and the LTO link.
        if options.exists() and 'arm_state=1' in options.read_text():flags.append('-marm')
        common=sdk/'share/gcc-arm-vita-eabi/samples/common'
        run(tool('arm-vita-eabi-gcc'),'-O2','-c',common/'debugScreen.c','-o',dev/'screen.o')
        sdl=pvr_paths.sdl
        sdl_libs=(sdl/'lib/pkgconfig/sdl2.pc').read_text().split(' -lSDL2 ',1)[1].splitlines()[0].split()
        optimize=[]
        if lto:
            optimize=['-flto=4','-mcpu=cortex-a9','-mfpu=neon',
                      '-mfloat-abi=hard','-fno-semantic-interposition','-fno-math-errno']
            if not args.fresh_lto:
                cache=out/'lto-cache'
                cache.mkdir(exist_ok=True)
                optimize.append('-flto-incremental='+str(cache))
            if os.name=='nt' and not os.environ.get('MAKE') and not shutil.which('make'):
                make=next(pvr_paths.prefix.glob('llvm-mingw*/*/bin/mingw32-make.exe'),None)
                if make:
                    # GCC's LTO wrapper probes by command name. An absolute
                    # Windows path here silently falls back to serial LTRANS.
                    os.environ['PATH']=str(make.parent)+os.pathsep+os.environ['PATH']
                    os.environ['MAKE']=make.stem
        wraps=['-Wl,--wrap='+name for name in ('sceGxmInitialize','sceGxmEndScene','sceGxmDisplayQueueAddEntry')] if '#define NFS4_DIRECT_DRAWS' in headers else []
        release=None
        update_libs=[]
        if args.release:
            from release_dependencies import prepare
            release=prepare(out)
            # The offline helper can only update the inactive slot under this title.
            # Game SELFs remain in the default safe sandbox.
            run(cpp,*flags,'-I'+str(common),'-O2','-Wl,-q,--gc-sections',
                native/'dev/release_installer.cpp',dev/'screen.o','-lSceAppMgr_stub',
                '-lSceDisplay_stub','-lSceCtrl_stub','-lSceSysmem_stub','-lSceIofilemgr_stub',
                '-lSceKernelThreadMgr_stub','-lSceLibKernel_stub','-o',dev/'install.elf')
            run(tool('vita-elf-create'),'-s',dev/'install.elf',dev/'install.velf')
            run(tool('vita-make-fself'),'-c',dev/'install.velf',dev/'install.self')
            flags+=['-DNFS4_VITA_RELEASE','-I'+str(release/'include')]
            additions.append(native/'dev/release_update.cpp')
            update_libs=['-L'+str(release/'lib'),'-Wl,--start-group','-lcurl','-lmbedtls',
                         '-lmbedx509','-lmbedcrypto','-leverest','-lp256m','-lz','-lzstd',
                         '-lc','-lpthread','-Wl,--end-group','-lSceAppMgr_stub',
                         '-lSceNetCtl_stub','-lSceKernelModulemgr_stub','-lSceProcessmgr_stub']
        run(cpp,*includes,*flags,'-O2',*optimize,*wraps,'-I'+str(common),*additions,dev/'screen.o',
            '-Wl,-q,--gc-sections,--whole-archive',archive,'-Wl,--no-whole-archive',
            *update_libs,
            '-lSceNet_stub','-lSceIme_stub_weak','-lSceRtc_stub','-lSceDisplay_stub','-lSceCtrl_stub','-lSceSysmem_stub','-lSceIofilemgr_stub',
            '-Wl,--undefined=sceLibcHeapSize','-lSceSysmodule_stub','-lSceAudio_stub','-lScePower_stub','-lSceKernelThreadMgr_stub',
            '-L'+str(sdl/'lib'),'-lSDL2',*sdl_libs,'-lSceLibKernel_stub',
            '-o',dev/'game.elf')
        run(tool('vita-elf-create'),'-s',dev/'game.elf',dev/'game.velf')
        run(tool('vita-make-fself'),'-s','-c',dev/'game.velf',dev/'eboot.bin')
        package=args.package or out/('NFS4-High-Stakes.vpk' if release else 'NFS4-High-Stakes-dev.vpk')
        package.parent.mkdir(parents=True,exist_ok=True)
        package_vita(tool, dev, package, release)
        print(package)
    print(len(missing),'unresolved named game/runtime calls (link check)')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--sdk',type=Path,default=os.environ.get('VITASDK','D:/Projects/vita-agent-bridge/work/vitasdk'))
    p.add_argument('--output',type=Path,default=ROOT/'build/vita',
                   help='directory containing the ARM archive or receiving a standalone host build')
    p.add_argument('--package',type=Path,help='destination of the Vita package')
    p.add_argument('--system-clocks', action='store_true',help='leave every CPU, GPU and bus clock under system control')
    p.add_argument('--release', action='store_true',help='include the signed GitHub updater and emit nfs4.self alongside the VPK')
    p.add_argument('--verify-simulation',action='store_true',help='compare native simulation calls to the translated reference on identical host inputs')
    p.add_argument('--fresh-lto',action='store_true',help='link without reading or updating the incremental LTO cache')
    p.add_argument('--host',type=Path,help='llvm-mingw clang++ for the Windows development build')
    build(p.parse_args())
