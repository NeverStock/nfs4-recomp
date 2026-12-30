"""Exercise the results transition with a deliberately late music buffer on GLES."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from check_vita_render_pairs import NATIVE, fixed_clock_host

sys.path.insert(0,str(NATIVE/'media'))
from bench_full_races import CASES, require, verify_direct


def fixture(args, temp):
    # Change only the music queries in the temporary host. Do not write
    # fake sectors, substitute guest state, or advance the emulated clock.
    root=Path(temp)
    source=root/'source'
    source.mkdir()
    cd=(NATIVE/'cd.cpp').read_text()
    anchor='        threshold=streaming&&more?m.ReadU32(player+0x84):0;'
    require(cd.count(anchor)==1,'Refill check changed')
    cd=cd.replace(anchor,anchor+'''
        if(!active || m.ReadU32(0x8013ef8c)-start<unsigned(std::atoi(std::getenv("REFILL_TICKS"))))
            buffered=0;
''')
    (source/'cd.cpp').write_text('#include <cstdlib>\n'+cd)
    unit=args.build/'generated/nfs4_014.cpp'
    code=unit.read_text()
    anchor='        c.RA = 0x80077878u; PgxpCpu_Invalidate(31);\n        nfs4_AudioMus_Buffered__Fv(c, m);'
    require(code.count(anchor)==1,'Music wait changed')
    code=code.replace(anchor,anchor+'''
        if(graphics_scene_number() && Display_RaceActive) c.V0=0;
''')
    # Continue past 60 results frames so the timeout is observed as well.
    pad=(NATIVE/'pad.cpp').read_text()
    exit_at = 'if(!return_menu&&result_frames==60)'
    report_at = 'if(result_frames==1||result_frames==60)'
    require(pad.count(exit_at)==1 and pad.count(report_at)==1 and pad.count('result_frames<60')==1, 'Results hook changed')
    pad=pad.replace('result_frames<60','result_frames<180').replace(exit_at,'if(!return_menu&&result_frames==180)')
    pad=pad.replace(report_at,'if(result_frames==1||result_frames==60||result_frames==180)')
    fixed_clock_host(args.build.resolve(),root/'host',args.compiler,
                     overrides=[(unit.stem,'#include "renderer.hpp"\n'+code),('pad',pad)],previous_sources=source)
    return root/'host/nfs4-host.exe'


def run(args,exe,delay):
    name,weather,night,_=CASES[args.track]
    path=args.output/f'ticks-{delay}'
    path.mkdir(parents=True,exist_ok=True)
    env=dict(os.environ,REFILL_TICKS=str(delay),NFS4_TRACE_START='1',NFS4_TRACE_NATIVE_SCENE='1',
             NFS4_TRACE_FULL_RACE='1',NFS4_TRACE_GLES='1',NFS4_TRACE_TRACK=str(args.track),
             NFS4_TRACE_NIGHT=str(night),NFS4_TRACE_WEATHER=str(weather),NFS4_BOOT_TRACE_SECONDS='1500')
    journal=path/'profile.log'
    with journal.open('w') as stream:
        result=subprocess.run([exe,args.disc.resolve()],cwd=path,stdout=stream,
                              stderr=subprocess.STDOUT,env=env,timeout=1700)
    log=journal.read_text(errors='replace')
    require(result.returncode==0 and 'Stopped at ' not in log, log[-300:])
    events=re.findall(r'Music refill deferred scene (\d+) buffered 0 threshold (\d+)',log)
    require(len(events)==1, 'No deferred refill')
    scene,threshold=map(int,events[0])
    results=[tuple(map(int,x)) for x in re.findall(r'Full race results scene (\d+) frames (\d+)',log)]
    require(results==[(scene+1,1),(scene+60,60),(scene+180,180)],'Missing results frames')
    done=re.findall(r'Music refill (ready|timeout) scene (\d+) ticks (\d+)',log)
    require(len(done)==1,'Missing or duplicate completion')
    state,origin,ticks=done[0]
    require(int(origin)==scene and int(ticks)>=min(256,delay),'Early completion')
    require(state==('timeout' if delay>256 else 'ready'),'Unexpected buffer status')
    require(log.index('Full race results scene') < log.index('Music refill '+state),'Late initial results')
    require(int(threshold)>0 and 'Full race finish scene' in log,'Missing music or finish')
    checked=dict(track=name,requested_ticks=delay,buffered_at_transition=0,threshold=threshold,
                 result_scene=scene+1,frames=180,completion=done,counters=verify_direct(log))
    print(name,delay,results,done,flush=True)
    return checked


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build',type=Path)
    parser.add_argument('disc',type=Path)
    parser.add_argument('--track',type=int,choices=CASES,default=7)
    parser.add_argument('--compiler',default='clang++')
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    with TemporaryDirectory(prefix='nfs4-buffer-') as folder:
        exe=fixture(args,folder)
        with ThreadPoolExecutor(2) as pool:
            report=list(pool.map(lambda t:run(args,exe,t),(48,256,320)))
        (args.output/'summary.json').write_text(json.dumps(report,indent=2)+'\n')
