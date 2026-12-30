"""Compare native effect submissions for two hosts on identical game clocks."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from check_vita_render_pairs import fixed_clock_host, NATIVE
from check_vita_skid_runs import DRAWS, replace

sys.path.insert(0, str(NATIVE/'media'))
from bench_full_races import CASES
from bench_race import verify_direct


def digest(path):
    with path.open('rb') as f:
        h=hashlib.sha256()
        for block in iter(lambda:f.read(1024*1024),b''):
            h.update(block)
        return h.hexdigest()


def compile_host(args,build,root,overlay):
    source=(overlay or NATIVE)/'direct_draw.cpp'
    submit='    if(!graphics_draw(pts,d.count,s,d.identity,d.sprite))'
    code='#include <cstdio>\n#include <cstddef>\n'+replace(source.read_text(),submit,DRAWS+submit)
    target=root/'host'
    fixed_clock_host(build.resolve(),target,args.compiler,
                     overrides=[('direct_draw',code)],previous_sources=overlay)
    return target/'nfs4-host.exe'


def run(args,exe,slot):
    root=exe.parent.parent/f'track-{slot:02}'
    root.mkdir()
    name,weather,night,_=CASES[slot]
    env={k:v for k,v in os.environ.items() if not k.startswith('NFS4_')}
    env.update(NFS4_TRACE_START='1',NFS4_TRACE_FULL_RACE='1',
               NFS4_TRACE_NATIVE_SCENE='1',NFS4_TRACE_GLES='1',
               NFS4_TRACE_TRACK=str(slot),NFS4_TRACE_WEATHER=str(weather),
               NFS4_TRACE_NIGHT=str(night),NFS4_TRACE_FRAME=str(root/'end.ppm'),
               NFS4_TRACE_SCENE=str(args.frame),NFS4_TRACE_STOP_AFTER_CAPTURE='1')
    log=root/'game.log'
    with log.open('w') as f:
        ret=subprocess.run([exe,args.disc.resolve()],cwd=root,env=env,
                           stdout=f,stderr=subprocess.STDOUT,timeout=900)
    text=log.read_text(errors='replace')
    if (ret.returncode or f'Host capture at frame {args.frame}' not in text or
            'Host capture complete' not in text or f'Race track slot {slot}\n' not in text or
            f'Race weather {weather} night {night}' not in text):
        raise RuntimeError(f'{name} capture failed\n{text[-500:]}')
    geometry=root/'geometry.bin'
    counters=verify_direct(text)
    if not geometry.stat().st_size or not counters['effects']:
        raise ValueError('No submitted effects')
    return dict(track=name,slot=slot,scene=args.frame,weather=weather,night=night,
                bytes=geometry.stat().st_size,geometry_sha256=digest(geometry),
                image_sha256=digest(root/'end.ppm'),counters=counters)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ('reference','candidate','disc'):
        parser.add_argument(key,type=Path)
    parser.add_argument('--reference-native',type=Path,required=True)
    parser.add_argument('--compiler',default='clang++')
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--frame',type=int,default=3600)
    parser.add_argument('--tracks',nargs='+',type=int,choices=CASES,default=[7,0,2])
    args=parser.parse_args()
    if args.frame<1 or len(args.tracks)!=len(set(args.tracks)):
        parser.error('Expected distinct tracks and a positive frame count')
    with TemporaryDirectory(prefix='vita-effects-') as tmp,ThreadPoolExecutor(3) as pool:
        runs=[]
        for key,overlay in [('reference',args.reference_native),('candidate',None)]:
            exe=compile_host(args,getattr(args,key),Path(tmp)/key,overlay)
            runs.append(list(pool.map(lambda s:run(args,exe,s),args.tracks)))
            print(key,sum(t['bytes'] for t in runs[-1]),'geometry bytes',flush=True)
        matches=runs[0]==runs[1]
        args.output.write_text(json.dumps(dict(equal=matches,reference=runs[0],
                                    candidate=runs[1]),indent=2)+'\n')
        if not matches:
            raise SystemExit('Drawing commands, counters or images differ')


if __name__=='__main__':
    main()
