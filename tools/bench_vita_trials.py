"""Run one or more independent Vita trials, archive and recheck the hardware traces."""
import argparse
from audit_track_polygons import TRACK_NAMES
import json
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]


def run_one(a,mode):
    pkg=a.package.resolve()
    digest=sha256(pkg.read_bytes()).hexdigest()
    trial=mode is not None
    folder=a.output/(f'trial-{mode}' if trial else pkg.stem)
    extra=['--trial',str(mode)] if trial else []
    command=[sys.executable,'-u',ROOT/'vita/media/bench_full_races.py']
    slots=list(map(str,a.tracks))
    args=['--package',pkg,'--output',folder,'--tracks',*slots,'--geometry-workers','1','--profile-frames',*extra]
    print('Package',pkg.name,'experiment',mode,'tracks',slots,flush=True)
    if not a.recheck:
        if folder.exists():
            raise FileExistsError(folder)
        subprocess.run([*command,a.host,*args],check=True)
    subprocess.run([*command,'--recheck',*args],check=True)
    subprocess.run([sys.executable,ROOT/'tools/analyse_vita_frames.py',pkg,folder,'--tracks',*slots],check=True)
    subprocess.run([sys.executable,ROOT/'tools/analyse_vita_cores.py',folder],check=True)
    data=json.loads((folder/'display-profile.json').read_text())
    assert data['vpk_sha256']==digest and len(data['tracks'])==len(slots)
    details=[]
    for entry in data['tracks']:
        d=folder/('track-%02d'%entry['slot'])
        meta=json.loads((d/'result.json').read_text())
        text=(d/'startup.log').read_text(errors='replace')
        if 'Native VITA gxm surface 960 x 544' not in text or 'Game clocks MHz: CPU 444 GPU 222' not in text:
            raise RuntimeError('Unexpected device settings')
        row=dict(slot=entry['slot'],mode=mode,track=entry['track'],fps=entry['full']['flip_fps'],
                 lost=entry['full']['missed'],drive_lost=entry['drive']['missed'],stable=entry['stable'],
                 main=entry['drive']['us']['cpu'],recoveries=meta['recoveries'])
        if trial:
            records=re.findall(r'Vita trial (\d+) hits (\d+) waits (\d+) errors (\d+)',text)
            m,h,w,e=map(int,records[-1])
            if m!=mode:raise RuntimeError('Wrong trial')
            row.update(hits=h,waits=w,fallback=e,exercised=mode==0 or h>0)
            if mode==8:
                row.update(gxm_check='Trial GXM constant stream 1' in text)
                row['exercised'] &= row['gxm_check']
            if not row['exercised']:print('Control path used instead of trial',mode,flush=True)
        details.append(row)
        print('VERIFIED',row,flush=True)
    (folder/'trial-result.json').write_text(json.dumps(details,indent=2)+'\n')
    return all(row['stable'] and row.get('exercised',True) for row in details)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('host',nargs='?')
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--package',type=Path,required=True)
    p.add_argument('--modes',type=int,nargs='+',choices=(0,1,2,3,4,5,7,8))
    p.add_argument('--tracks',type=int, choices=TRACK_NAMES,nargs='+',required=True)
    p.add_argument('--recheck',action='store_true')
    p.add_argument('--require-60',action='store_true')
    a=p.parse_args()
    if bool(a.host)==a.recheck:p.error('Specify host or --recheck')
    if a.modes and len(set(a.modes))!=len(a.modes):p.error('Duplicate trial')
    success=[run_one(a,x) for x in (a.modes or [None])]
    if a.require_60 and not all(success):
        raise SystemExit('The complete run did not meet the refresh target')

