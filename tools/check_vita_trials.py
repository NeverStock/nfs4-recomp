"""Check the selectable CPU experiments against a recorded race with the same clock."""
import argparse
from audit_track_polygons import TRACK_NAMES
from hashlib import sha256
from pathlib import Path
import json
import os
import re
import shutil
import subprocess
import sys
from check_vita_render_pairs import NATIVE, fixed_clock_host
from replay_vita_stress import instrument
from vita_trial_variants import apply, combined
sys.path.insert(0,str(NATIVE))
import pvr_paths
from bench_full_races import verify_direct


def check(a):
    src=a.output/'variant'
    shutil.copytree(NATIVE,src)
    gen=a.output/'generated'
    gen.mkdir()
    shutil.copy2(a.base/'generated/nfs4_033.cpp',gen/'nfs4_033.cpp')
    if a.combined:
        combined(src,gen)
        a.modes=[24]
    else:
        apply(src,gen)
    pad=instrument(src)[0][1]
    key='    previous_scene=scene;'
    assert pad.count(key)==1
    pad=pad.replace(key,key+'''
    if(scene%300==0)log_line("Trial snapshot %u %u %u %u",trial::mode,trial::hits,trial::waits,trial::errors);
''')
    if a.combined:
        pad=pad.replace('trial::mode,trial::hits,trial::waits,trial::errors',
                        '24u,trial::contacts,trial::schedules,0u')
    overrides=[('pad',pad)]
    for unit in ('race_scene','renderer','car_list','world','dispatch','disc','nfs4_033'):
        overrides.append((unit,((gen if unit.startswith('nfs4_') else src)/(unit+'.cpp')).read_text()))
    folder=a.output/'host'
    fixed_clock_host(a.base,folder,a.compiler,overrides=overrides,previous_sources=src,
                     unit_flags={'renderer':['-I'+str(pvr_paths.headers)]})
    host=folder/'nfs4-host.exe'
    reference=json.loads((a.capture/'summary.json').read_text())
    evidence=[]
    for mode in a.modes:
        for info in reference['tracks']:
            slot=info['slot']
            if slot not in a.tracks:continue
            name=f'track-{slot:02}'
            leaf=a.output/f'mode-{mode}'/name
            leaf.mkdir(parents=True)
            shutil.copy2(a.capture/name/'drive.bin',leaf/'drive.bin')
            assert sha256((leaf/'drive.bin').read_bytes()).hexdigest()==info['trace_sha256']
            env=dict(os.environ,NFS4_REPLAY_TRACE='1',NFS4_TRIAL=str(mode),NFS4_TRACE_START='1',
                     NFS4_TRACE_GLES='1',NFS4_TRACE_NATIVE_SCENE='1',NFS4_TRACE_FULL_RACE='1',
                     NFS4_TRACE_STOP_AFTER_CAPTURE='1',NFS4_TRACE_FRAME=str(leaf/'play'),
                     NFS4_TRACE_WEATHER=str(info['weather']),NFS4_TRACE_NIGHT=str(info['night']),
                     NFS4_TRACE_TRACK=str(slot),NFS4_BOOT_TRACE_SECONDS='1200',
                     NFS4_TRACE_SCENE=','.join(info['frames']))
            with (leaf/'game.log').open('w') as log:
                result=subprocess.run([host,a.disc],cwd=leaf,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=1200)
            text=(leaf/'game.log').read_text(errors='replace')
            if result.returncode or 'Host capture complete' not in text or text.count('Drive trace consumed at ')!=1:
                raise RuntimeError(text[-470:])
            stats=verify_direct(text)
            for frame,digest in info['frames'].items():
                if sha256((leaf/f'play-{frame}.ppm').read_bytes()).hexdigest()!=digest:
                    raise RuntimeError(f'Image mismatch {mode} {name} {frame}')
            obs=re.findall(r'Trial snapshot (\d+) (\d+) (\d+) (\d+)',text)
            m,h,w,e=map(int,obs[-1])
            if a.combined and not w:
                raise RuntimeError('Combined schedule was not exercised')
            if m!=mode or not h:raise RuntimeError(f'Trial did not run {mode} {obs[-1]}')
            evidence.append(dict(mode=mode,slot=slot,hits=h,waits=w,errors=e,frames=len(info['frames']),
                                 ticks=info['ticks'],counters=stats))
            if a.combined:
                evidence[-1]['schedules']=evidence[-1].pop('waits')
                evidence[-1]['contacts']=evidence[-1].pop('hits')
            print(mode,info['track'],h,w,e,flush=True)
            (a.output/'checked.json').write_text(json.dumps(evidence,indent=2)+'\n')
    assert len(evidence)==len(a.tracks)*len(a.modes)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for field in ('base','capture','disc','compiler','output'):
        p.add_argument(field,type=lambda x:Path(x).resolve())
    p.add_argument('--combined',action='store_true')
    p.add_argument('--modes',nargs='+',type=int,choices=[1,2,3,4,5,7],default=[1,2,3,4,5,7])
    p.add_argument('--tracks',nargs='+',type=int, choices=TRACK_NAMES,default=[0])
    check(p.parse_args())
