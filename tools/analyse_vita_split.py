"""CPU budget sensitivity, never an FPS prediction.

The trace samples scheduler CPU run time on the same thread as the main
timer. Treat moving the whole scheduler as free, keeping every other cost.
Also replay bounded two-stage overlap on that unchanged work sequence.
"""
import argparse
import csv
import json
from pathlib import Path
from collections import Counter


def analyze(root):
    budget=16683
    total=Counter()
    tracks=[]
    for path in sorted(root.glob('track-*/frames.csv')):
        meta=json.loads((path.parent/'result.json').read_text())
        stats=Counter()
        previous=older=0
        release=done=last_consumer_start=0
        with path.open() as stream:
            for r in csv.DictReader(stream):
                scene=int(r['scene'])
                if not 470<scene<=meta['finish_scene']:continue
                main,sim,steps,flip=(int(r[k]) for k in ('cpu','scheduler_cpu','steps','flip_ticks'))
                assert 0<=sim<=main and steps>=0
                other=main-sim
                missed=max(0,flip-1)
                stats['n']+=1
                stats['missed']+=missed
                stats['over']+=main>budget
                stats['over_without_scheduler']+=other>budget
                stats['scheduler_over']+=sim>budget
                # A producer at each nominal refresh can start the next job
                # once the consumer starts the previous job. No copying cost.
                ready=max(release,last_consumer_start)+sim
                last_consumer_start=max(ready,done)
                done=last_consumer_start+other
                stats['above_two_periods']+=done>release+2*budget
                stats['worst_latency_us']=max(stats['worst_latency_us'],done-release)
                release+=budget
                if steps in (1,2):
                    stats['n'+str(steps)]+=1
                    stats['lost'+str(steps)]+=missed
                    if not previous and not older:
                        stats['quiet'+str(steps)]+=1
                        stats['new'+str(steps)]+=missed
                older,previous=previous,missed
        frames=json.loads((path.parent/'frames.json').read_text())['drive']
        assert stats['n']==frames['intervals'] and stats['missed']==frames['missed']
        tracks.append(dict(track=meta['track'],**stats))
        previous_max=total['worst_latency_us']
        total.update(stats)
        total['worst_latency_us']=max(previous_max,stats['worst_latency_us'])
    if not tracks:raise ValueError('No verified traces')
    return dict(budget_us=budget,scope='driving only',tracks=tracks,aggregate=dict(total))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('input',type=Path,nargs='+')
    p.add_argument('--output',type=Path,required=True)
    args=p.parse_args()
    results={str(root):analyze(root) for root in args.input}
    for name,report in results.items():print(name,report['aggregate'])
    args.output.write_text(json.dumps(results,indent=2)+'\n')
