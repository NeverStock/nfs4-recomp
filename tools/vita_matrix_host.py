"""Run deterministic race workloads on the Windows GLES development host.

Host timing checks the experiment itself, never Vita frame rate. Capture
contact inputs, immutable per-view transforms and actual sector demand for
the separate replay tests. Training and evaluation use different tracks.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys

from check_vita_render_pairs import fixed_clock_host, NATIVE
from replay_vita_stress import instrument, run, CASES

UNITS = ('world','nfs4_033','nfs4_034','scene_meshes','race_scene','car_list','disc')


def replace(src, target, patch):
    if src.count(target)!=1:
        raise ValueError('Source changed near '+target)
    return src.replace(target, patch)


def trace(sources):
    # Never serialize a guest pointer in place of the data it refers to.
    key = '        draw_race_scene(view,m,cameras[view]);'
    sources['race_scene'] = '#include <cstdio>\n'+replace(sources['race_scene'],key,r'''
        {
            const auto& a=cameras[view];
            static auto* f=std::fopen("views.bin","wb");
            auto put=[&](const void* data,size_t size){
                if(!f||std::fwrite(data,1,size,f)!=size)std::abort();
            };
            u32 header[]={u32(a.cars.size()),u32(a.objects.size()),u32(view)};
            put(header,sizeof(header));
            float perspective[]={a.lens,a.centre_x,a.centre_y};
            put(perspective,sizeof(perspective));
            for(auto& car:a.cars)put(&car.part.transform,48);
            for(auto& obj:a.objects)put(&obj.transform,48);
        }
'''+key)
    key = 'bool Disc::raw_sector(u32 lba,u8 *data) {'
    sources['disc']=replace(sources['disc'],key,key+r'''
    if(ahead&&Display_RaceActive){
        static auto* f=std::fopen("lba.bin","wb");
        if(!f||std::fwrite(&lba,4,1,f)!=1)std::abort();
    }
''')
    key = '#include "simulation_contacts.hpp"'
    code=(NATIVE/'simulation_contacts.hpp').read_text()
    start='    const u32 longitudinal='
    code=replace(code,start,r'''
    {
        static auto* f=std::fopen("contacts.bin","wb");
        if(!f||std::fwrite(obj,0x140,1,f)!=1)std::abort();
    }
'''+start)
    sources['world']='#include <cstdio>\n'+replace(sources['world'],key,code.replace('#pragma once',''))


def build(args,mode,flags,link):
    root = args.output/mode
    gen = args.build/'generated'
    sources={name:((gen if name.startswith('nfs4_') else NATIVE)/(name+'.cpp')).read_text()
             for name in UNITS}
    if mode=='capture':
        trace(sources)
    if mode=='variant':
        for path in args.override:
            if path.stem not in sources:
                raise ValueError(path)
            sources[path.stem]=path.read_text()
    pad=instrument(NATIVE)[0][1]
    key='    previous_scene=scene;'
    pad='#include <chrono>\n'+replace(pad,key,key+r'''
    {
        using Clock=std::chrono::steady_clock;
        static auto then=Clock::now();
        auto now=Clock::now();
        if(scene>470&&scene%300==0)
            log_line("Host section %u %u",scene,unsigned(std::chrono::duration_cast<std::chrono::microseconds>(now-then).count()));
        if(scene%300==0)then=now;
    }
''')
    fixed_clock_host(args.build,root,args.compiler,overrides=[('pad',pad),*sources.items()],
                     unit_flags={name:flags for name in sources},link_flags=link)
    return root/'nfs4-host.exe'


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build',type=Path)
    parser.add_argument('disc',type=Path)
    parser.add_argument('--compiler',required=True,type=Path)
    parser.add_argument('--output',required=True,type=Path)
    parser.add_argument('--override',type=Path,nargs='+')
    parser.add_argument('--tracks',nargs='+',type=int,choices=CASES,default=[0,2,7])
    parser.add_argument('--last',type=int,default=5400)
    parser.add_argument('--first',type=int,default=600)
    parser.add_argument('--step',type=int,default=300)
    parser.add_argument('--finish',action='store_true')
    parser.add_argument('--mode',choices=['capture','pgo','variant'],required=True)
    args=parser.parse_args()
    if not 30<args.first<args.last or args.step<1 or len(set(args.tracks))!=len(args.tracks):
        parser.error('invalid sample range or duplicate tracks')
    if args.mode=='variant' and not args.override:parser.error('variant requires --override')
    for k in ('build','output','compiler','disc'):
        setattr(args,k,getattr(args,k).resolve())
    args.output.mkdir(exist_ok=False,parents=True)
    if args.mode=='pgo' and len(args.tracks)<2:parser.error('need a training track and evaluation track')
    plain=build(args,'reference',[],[])
    result=dict(mode=args.mode,units=UNITS,reference=sha256(plain.read_bytes()).hexdigest(),tracks=[])
    if args.mode=='pgo':
        instrumented=build(args,'train',['-fprofile-instr-generate'],['-fprofile-instr-generate'])
        prof=args.output/'train.profraw'
        db=args.output/'train.profdata'
        os.environ['LLVM_PROFILE_FILE']=str(prof)
        result['training']=run(args.tracks[0],[plain,instrumented],args)
        os.environ.pop('LLVM_PROFILE_FILE')
        tool=args.compiler.with_name('llvm-profdata.exe')
        subprocess.run([tool,'merge','-o',db,prof],check=True)
        result['statistics']=subprocess.check_output([tool,'show',db],text=True)
        print(result['statistics'],flush=True)
        candidate=build(args,'pgo',['-fprofile-instr-use='+str(db),'-Werror=profile-instr-out-of-date'],[])
        args.tracks=args.tracks[1:]
    else:
        candidate=build(args,args.mode,[],[])
    result.update(candidate=sha256(candidate.read_bytes()).hexdigest())
    for slot in args.tracks:
        check=run(slot,[plain,candidate],args)
        d=args.output/f'track-{slot:02}'
        for mode in ('record','play'):
            log=(d/(mode+'.log')).read_text(errors='replace')
            windows=[int(us) for scene,us in re.findall(r'Host section (\d+) (\d+)',log) if int(scene)>=900]
            check[mode+'_us_per_300']=windows
        if args.mode=='capture':
            for filename,size in [('contacts.bin',320),('views.bin',24),('lba.bin',4)]:
                data=(d/filename).read_bytes()
                if not data or len(data)%size:raise ValueError(filename)
                check[filename]=dict(bytes=len(data),sha256=sha256(data).hexdigest())
        result['tracks'].append(check)
        (args.output/'summary.json').write_text(json.dumps(result,indent=2)+'\n')
    print('Verified',len(args.tracks),'tracks on the host')


if __name__=='__main__':
    main()
