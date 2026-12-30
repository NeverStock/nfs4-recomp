"""Verify the evidence for each build and export comparable per-race metrics."""
import argparse
import csv
from hashlib import sha256
import json
from pathlib import Path
import re
import zipfile

def load(path):
    return json.loads(path.read_text(encoding='utf-8'))


def verify(root, folder):
    verified=load(folder/'verified.json')
    trace=load(folder/'display-profile.json')
    cores=load(folder/'cores.json')
    if cores['windows']!=sum(t['measured_windows'] for t in verified):raise ValueError('CPU windows')
    family='trials' if folder.name.startswith('trial-') else folder.name
    pkg=root.parent/'coda/NFS4-High-Stakes.vpk' if family=='coda' else root/(family+'.vpk')
    digest=sha256(pkg.read_bytes()).hexdigest()
    if digest!=trace['vpk_sha256']:raise ValueError(pkg)
    with zipfile.ZipFile(pkg) as archive:
        if archive.testzip():raise ValueError('VPK CRC')
        executable=sha256(archive.read('eboot.bin')).hexdigest()
    results={t['slot']:t for t in trace['tracks']}
    if len(verified)!=len(results):raise ValueError('Missing results')
    for summary in verified:
        slot=summary['slot']
        t=results[slot]
        path=folder/f'track-{slot:02}'
        frame=load(path/'frames.json')
        log=(path/'startup.log').read_bytes()
        text=log.decode(errors='replace')
        if summary['eboot_sha256']!=executable or summary['vpk_sha256']!=digest:raise ValueError('Executable')
        if (summary['log_sha256']!=sha256(log).hexdigest() or
            frame['trace_sha256']!=sha256((path/'frame-times.bin').read_bytes()).hexdigest() or
            summary['screen_sha256']!=sha256((path/'results.ppm').read_bytes()).hexdigest()):
            raise ValueError('Changed recording')
        if not (summary['laps']==2 and summary['result_frames']==60 and summary['finish_scene']<summary['results_scene']
                and 'Native VITA gxm surface 960 x 544' in text
                and 'Game clocks MHz: CPU 444 GPU 222' in text and 'Stopped at ' not in text
                and frame['callbacks']==frame['screen_fences']==summary['intervals']+1):
            raise ValueError('Incomplete run')
        counters=summary['counters']
        if any(counters[k] for k in ('packets','OT','clears','offscreen','arenaWrites','orderWrites')):
            raise ValueError('Legacy activity')
        drive=t['drive']
        full=t['full']
        cpu=drive['us']['cpu']
        row=dict(series=folder.name,slot=slot,track=t['track'],weather=summary['weather'],night=summary['night'],
                 frames=summary['intervals'],full_fps=full['flip_fps'],full_lost=full['missed'],
                 drive_n=drive['intervals'],drive_lost=drive['missed'],per10k=round(10000*drive['missed']/drive['intervals'],3),
                 main_us=cpu['mean'],p95=cpu['p95'],p99=cpu['p99'],peak=cpu['max'],over=cpu['over_budget'],
                 slowest=t['slowest_300_drive']['fps'],recoveries=summary['recoveries'],
                 start=t['slowest_300_drive']['first'],stable=t['stable'],same=full['same'])
        for stage in ('cars','commands','scheduler_cpu','physics','queue','mesh_fragment','screen_fragment'):
            row[stage]=drive['us'][stage]['mean']
        row['read_late']=t['timers']['regions']['read']['over_8ms']
        row['read_peak']=t['timers']['regions']['read']['peak_us']
        row['fallback_sectors']=t['timers']['disc']['fallback']
        row['second_ticks']=t['simulation_drive']['by_steps']['2']['intervals']
        row['second_missed']=t['simulation_drive']['by_steps']['2']['missed']
        row.update(hits=None,waits=None,fallback=None,applied=True)
        if family=='trials':
            records=re.findall(r'Vita trial (\d+) hits (\d+) waits (\d+) errors (\d+)',text)
            if len(records)!=2:raise ValueError('Invalid trial log')
            m,h,w,e=map(int,records[-1])
            if folder.name!=f'trial-{m}':raise ValueError('Wrong trial')
            row.update(hits=h,waits=w,fallback=e,applied=bool(m==0 or h))
            if m==8:
                row['applied'] &= 'Trial GXM constant stream 1' in text
        row.update(sha256=digest,eboot=executable)
        yield row


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('root',type=Path)
    args=p.parse_args()
    root=args.root.resolve()
    rows=[]
    for group in ('hardware','rerun'):
        if not (root/group).is_dir():continue
        for folder in sorted((root/group).iterdir()):
            if not (folder/'cores.json').exists():continue
            for row in verify(root,folder):
                row['group']=group
                rows.append(row)
    if not rows:raise ValueError('No verified races yet')
    pairs={(r['group'],r['series'],r['slot']):r for r in rows}
    for row in rows:
        series=row['series']
        control=('plain' if series=='use' else 'trial-0' if series.startswith('trial-') else '')
        ref=pairs.get((row['group'],control,row['slot']))
        if ref and series!=control and row['applied']:
            row.update(control=control,
                       delta_peak99_us=row['p99']-ref['p99'],
                       delta_avg_us=round(row['main_us']-ref['main_us'],3),
                       delta_per10k=round(row['per10k']-ref['per10k'],3))
        print(row['group'],series,row['slot'],row['drive_lost'],row['per10k'],row['main_us'],row['p99'],row['applied'])
    (root/'runs.json').write_text(json.dumps(rows,indent=2)+'\n')
    with (root/'runs.csv').open('w',newline='',encoding='utf8') as out:
        w=csv.DictWriter(out,fieldnames=list(dict.fromkeys(k for r in rows for k in r)))
        w.writeheader()
        w.writerows(rows)


if __name__=='__main__':
    main()
