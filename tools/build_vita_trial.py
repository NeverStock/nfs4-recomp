"""Build isolated Vita comparison packages from a verified direct-GXM LTO build."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

ROOT=Path(__file__).resolve().parents[1]
NATIVE=ROOT/'vita'
sys.path.insert(0,str(NATIVE))
import devbuild
import pvr_paths

TRAIN=('nfs4_033','nfs4_034','car_list','world','scene_meshes')


def replace(text,before,after):
    if text.count(before)!=1:
        raise ValueError('Expected exactly one '+before)
    return text.replace(before,after)


def build(a):
    base=a.base.resolve()
    out=a.work.resolve()
    options=(base/'arm-options.txt').read_text()
    if options.strip()!='lto=1 profile=0 direct=1 projected=1':
        raise ValueError(options)
    if base==out or base in out.parents or out in base.parents:
        raise ValueError('Use a separate build directory')
    out.mkdir(exist_ok=True,parents=True)
    tree=out/'source'
    sources=tree/'vita'
    target=out/'objects'
    generated=out/'generated'
    if not (out/'seed.json').exists():
        seed=base/'libnfs4-vita.a'
        for sub in ('generated','objects','lto-cache'):
            if (base/sub).exists():
                shutil.copytree(base/sub,out/sub,dirs_exist_ok=True)
        shutil.copy2(base/'arm-options.txt',out/'arm-options.txt')
        (out/'seed.json').write_text(json.dumps(dict(source=str(base),sha256=sha256(seed.read_bytes()).hexdigest())))
    seed=json.loads((out/'seed.json').read_text())
    if seed['sha256']!=sha256((base/'libnfs4-vita.a').read_bytes()).hexdigest():
        raise ValueError('Base changed')
    shutil.copytree(NATIVE,sources,ignore=shutil.ignore_patterns('__pycache__'),dirs_exist_ok=True)
    shutil.copytree(ROOT/'shared/graphics',tree/'shared/graphics',dirs_exist_ok=True)
    sections=set(TRAIN)|{'pad'}
    profile=a.kind=='train'
    if profile:
        path=sources/'pad.cpp'
        hook='            log_line("Full race results scene %u frames %u",scene,result_frames);'
        code=replace(path.read_text(),hook,hook+'\n            if(result_frames==60)log_line("PGO training units %u",training::save());')
        shutil.copy2(ROOT/'tools/vita_trial_pgo.hpp',sources/'vita_trial_pgo.hpp')
        path.write_text('#include "vita_trial_pgo.hpp"\n'+code)
    if a.kind in ('trials','combined'):
        shutil.copy2(base/'generated/nfs4_033.cpp',generated/'nfs4_033.cpp')
        from vita_trial_variants import apply,combined
        insert=combined if a.kind=='combined' else apply
        sections.update(insert(sources,generated))
    else:
        for name in TRAIN:
            if name.startswith('nfs4_'):
                shutil.copy2(base/'generated'/(name+'.cpp'),generated/(name+'.cpp'))
    if (out/'trials.json').exists() and json.loads((out/'trials.json').read_text())['kind']!=a.kind:
        raise ValueError('Use a dedicated work directory for runtime trials')
    devbuild.ROOT=tree
    gcc=a.sdk/'bin/arm-vita-eabi-g++.exe'
    ar=a.sdk/'bin/arm-vita-eabi-gcc-ar.exe'
    archive=out/'libnfs4-vita.a'
    if not archive.exists():
        shutil.copy2(base/archive.name,archive)
    def compile_one(unit):
        src=(generated if unit.startswith('nfs4_') else sources)/(unit+'.cpp')
        obj=target/(src.stem+'.o')
        if not src.is_file() or not obj.is_file():raise ValueError(src)
        cmd=[gcc,'-std=gnu++17','-mcpu=cortex-a9','-mfpu=neon','-mfloat-abi=hard','-O2',
             '-fno-math-errno','-fwrapv','-fno-strict-aliasing','-fno-exceptions','-fno-rtti',
             '-ffunction-sections','-fdata-sections','-fno-unwind-tables',
             '-I'+str(sources),'-I'+str(generated),'-DNFS4_PROJECTED_PRECISION','-DNFS4_DIRECT_DRAWS',
             '-fno-semantic-interposition']
        if unit in ('renderer_gxm','gxm/mesh'):
            cmd+=['-DNFS4_DIRECT_GXM','-I'+str(pvr_paths.sdl/'include/SDL2')]
        if unit=='gxm/mesh':cmd+=['-D__VITA__','-I'+str(pvr_paths.sdl_source)]
        # Train only selected game code. Keep the other objects in the
        # original LTO archive. Use the same object path for both passes.
        if unit in TRAIN and a.kind in ('train','use','plain'):
            if profile:cmd+=['-fprofile-arcs','-fprofile-info-section=nfsprofile']
            if a.kind=='use':cmd+=['-fprofile-use','-fprofile-correction','-Werror=missing-profile','-Werror=coverage-mismatch']
        else:cmd+=['-flto','-fno-fat-lto-objects']
        subprocess.run([*cmd,'-c',src,'-o',obj],check=True)
        return obj
    with ThreadPoolExecutor(5) as pool:
        objects=list(pool.map(compile_one,sorted(sections)))
    subprocess.run([ar,'rcs',archive,*objects],check=True)
    def run(*args):
        cmd=list(map(str,args))
        if profile and '-Wl,--no-whole-archive' in cmd:
            cmd.insert(cmd.index('-Wl,--no-whole-archive')+1,'-lgcov')
        subprocess.run(cmd,check=True)
    devbuild.run=run
    package=a.package.resolve()
    package.parent.mkdir(exist_ok=True,parents=True)
    devbuild.build(argparse.Namespace(sdk=a.sdk,output=out,host=None,verify_simulation=False,
                                    package=package,fresh_lto=False))
    meta={'kind':a.kind,'vpk_sha256':sha256(package.read_bytes()).hexdigest(),'seed':seed['sha256'],
          'units':{f.name:sha256(f.read_bytes()).hexdigest() for f in objects}}
    with zipfile.ZipFile(package) as z:
        for f in ('eboot.bin','sce_sys/param.sfo'):meta[f]=sha256(z.read(f)).hexdigest()
    package.with_suffix('.json').write_text(json.dumps(meta,indent=2)+'\n')
    if a.kind in ('trials','combined'):(out/'trials.json').write_text(json.dumps(meta))
    print('Verified',a.kind,meta['eboot.bin'])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('base',type=Path)
    p.add_argument('work',type=Path)
    p.add_argument('kind',choices=('plain','train','use','trials','combined'))
    p.add_argument('package',type=Path)
    p.add_argument('--sdk',type=Path,required=True)
    build(p.parse_args())
