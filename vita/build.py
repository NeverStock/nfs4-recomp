"""Compile the three translated High Stakes overlays for ARMv7-A with VitaSDK."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import sys
from translate import ROOT, translate
from shaders import generate as generate_shaders
from precision import generate as generate_precision
from geometry import generate as generate_geometry
from movie import generate as generate_movie
from sound import generate as generate_sound
import pvr_paths
from check_lan_hooks import check_lan_hooks
from ui_assets import generate_ui

def generate_sources(output, projected, direct=False, vehicle_jobs=False, independent=False, part_transforms=False):
    sources=translate(output,projected,direct,vehicle_jobs,independent,part_transforms)
    if direct:
        check_lan_hooks(output)
        generate_ui(output)
    generate_shaders(ROOT,output)
    sources.extend(generate(output) for generate in (
        generate_precision,generate_geometry,generate_movie,generate_sound))
    return sources

def build(sdk, output, jobs, lto=False, profile=False, direct=False, projected=False, arm_state=False, vehicle_jobs=False, scene_jobs=False, independent=False):
    native=ROOT/'vita'
    generated=output/'generated'
    objects=output/'objects'
    objects.mkdir(parents=True,exist_ok=True)
    options=output/'arm-options.txt'
    settings=f'lto={int(lto)} profile={int(profile)} direct={int(direct)} projected={int(projected)}\n'
    if independent:
        if not (direct and projected) or scene_jobs or vehicle_jobs:
            raise ValueError('--independent-sim needs direct GXM and exclusive ownership of the frame queue')
        settings=settings.rstrip()+' independent=1\n'
    if scene_jobs or vehicle_jobs:
        if not (direct and projected):raise ValueError('Race jobs require direct GXM')
        settings=settings.rstrip()+' scene_jobs=1\n'
    if vehicle_jobs:
        settings=settings.rstrip()+' vehicle_jobs=1\n'
    if arm_state:settings=settings.rstrip()+' arm_state=1\n'
    if not options.exists() or options.read_text()!=settings:options.write_text(settings)
    sources=generate_sources(generated,projected,direct and projected,vehicle_jobs,independent)
    # Keep the same archive member order for both job configurations. The
    # vehicle unit is empty for scene-only tests. Preserve the release archive.
    sources.extend(p for p in sorted(native.glob('*.cpp'))
                   if p.name!='renderer.cpp' and (independent or p.name!='simulation_loop.cpp')
                   and (scene_jobs or vehicle_jobs or p.name!='vehicle_step.cpp'))
    if direct:sources.append(native/'gxm/mesh.cpp')
    suffix='.exe' if os.name=='nt' else ''
    compiler=sdk/'bin'/('arm-vita-eabi-g++'+suffix)
    headers={}
    for folder in (generated,native):
        for header in folder.rglob('*.hpp'):
            headers[header.relative_to(folder).as_posix()]=header
            headers.setdefault(header.name,header)
    references={p:re.findall(r'^#include "([^"]+)"',p.read_text(encoding='utf-8'),re.M) for p in set(headers.values())}
    for path in (ROOT/'shared/graphics').glob('*.hpp'):
        key='../shared/graphics/'+path.name
        headers[key]=headers[path.name]=path
        references[path]=re.findall(r'^#include "([^"]+)"',path.read_text(encoding='utf-8'),re.M)
    def dependencies(source):
        # Generated game units all include game.hpp. Platform-only edits should
        # not rebuild several thousand translated functions.
        deps={source,options,Path(__file__)}
        if source.name=='geometry.cpp':deps.update((native/'track_projection.hpp',native/'road_list_preview.hpp'))
        if source.name=='car_list.cpp' and projected:deps.add(generated/'car_visibility.inc')
        if direct and source.name in ('mesh.cpp','renderer_gxm.cpp'):
            deps.update((native/'gxm/mesh.hpp',native/'gxm/clip.hpp',native/'gxm/mesh_program.inc',native/'gxm/road_program.inc',native/'gxm/coverage_program.inc',native/'gxm/light_program.inc',native/'gxm/packet_queue.hpp',native/'gxm/frame_probe.hpp'))
        with source.open(encoding='utf-8') as src:
            # world.cpp includes its native simulation units inside the
            # namespace, well past the prologue. Track all of their headers.
            text=src.read() if source.name=='world.cpp' else src.read(2048)
            includes=re.findall(r'^#include "([^"]+)"',text,re.M)
        while includes:
            header=headers.get(includes.pop())
            if header and header not in deps:
                deps.add(header)
                includes.extend(references[header])
        return deps
    def compile_unit(source):
        obj=objects/(source.stem+'.o')
        if obj.exists() and obj.stat().st_mtime_ns>=max(p.stat().st_mtime_ns for p in dependencies(source)):
            return obj
        tmp=obj.with_suffix('.pending')
        cmd=[compiler,'-std=gnu++17','-mcpu=cortex-a9','-mfpu=neon','-mfloat-abi=hard',
             '-O2','-fno-math-errno','-fwrapv','-fno-strict-aliasing','-fno-exceptions','-fno-rtti',
             '-ffunction-sections','-fdata-sections','-fno-unwind-tables',
             '-I'+str(native),'-I'+str(generated)]
        if independent:cmd.append('-DNFS4_INDEPENDENT_SIM')
        if scene_jobs or vehicle_jobs:
            cmd.append('-DNFS4_SCENE_JOBS')
        if arm_state:cmd.append('-marm')
        if lto:cmd.extend(['-flto','-fno-fat-lto-objects','-fno-semantic-interposition','-fno-math-errno'])
        if projected:cmd.append('-DNFS4_PROJECTED_PRECISION')
        if projected and direct:cmd.append('-DNFS4_DIRECT_DRAWS')
        if profile:cmd.append('-DNFS4_PROFILE_FUNCTIONS')
        if source.name in ('renderer_gxm.cpp','mesh.cpp','feedback.cpp'):
            cmd.append('-I'+str(pvr_paths.sdl/'include/SDL2'))
            if direct:cmd.append('-DNFS4_DIRECT_GXM')
        if source.name=='mesh.cpp':
            cmd.extend(['-D__VITA__','-I'+str(pvr_paths.sdl_source)])
        cmd.extend(['-c',source,'-o',tmp])
        subprocess.run(cmd,check=True)
        tmp.replace(obj)
        return obj
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        built=list(pool.map(compile_unit,sources))
    archive=output/'libnfs4-vita.a'
    tmp=archive.with_suffix('.pending')
    tmp.unlink(missing_ok=True)
    subprocess.run([sdk/'bin'/(('arm-vita-eabi-gcc-ar' if lto else 'arm-vita-eabi-ar')+suffix),'rcs',tmp,*built],check=True)
    tmp.replace(archive)
    print(f'{len(built)} ARM objects: {archive}')

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk',type=Path,default=os.environ.get('VITASDK','D:/Projects/vita-agent-bridge/work/vitasdk'))
    parser.add_argument('--output',type=Path,default=ROOT/'build/vita')
    parser.add_argument('--jobs',type=int,default=min(8,os.cpu_count() or 1))
    parser.add_argument('--lto', action='store_true',help='optimize calls across the translated game and runtime')
    parser.add_argument('--independent-sim',action='store_true',
                        help='run the simulation on the input clock and submit immutable views on a render worker')
    parser.add_argument('--scene-jobs',action='store_true',
                        help='prepare world commands in parallel with car capture')
    parser.add_argument('--vehicle-jobs',action='store_true',
                        help='enable --scene-jobs plus experimental physics and AI jobs on the list worker')
    parser.add_argument('--arm-state',action='store_true',
                        help='Compile game and runtime for Cortex-A9 ARM state instead of the SDK default')
    parser.add_argument('--profile-functions',action='store_true',help='capture hot game functions during a one-shot race test')
    parser.add_argument('--direct-gxm',action=argparse.BooleanOptionalAction,default=True,
                        help='use direct GXM draws and projected precision (default)')
    parser.add_argument('--projected-precision',action='store_true',help='track geometry provenance without expanding scalar-only registers')
    args=parser.parse_args()
    build(args.sdk.resolve(),args.output.resolve(),args.jobs,args.lto,args.profile_functions,args.direct_gxm,
          args.projected_precision or args.direct_gxm, args.arm_state, args.vehicle_jobs, args.scene_jobs, args.independent_sim)
