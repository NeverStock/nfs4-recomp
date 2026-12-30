"""Correlate real display misses with system idle and per-thread run clocks."""
import argparse
import csv
from hashlib import sha256
import json
from pathlib import Path
import re
import statistics


SYSTEM = re.compile(r'^CPU 300 frames ([\d.]+) s active mask (\w+), busy core 0/1/2/3 ([\d./-]+)%$', re.M)
MAIN = re.compile(r'^CPU 300 frames main ([\d.]+) ms/frame affinity (\w+) core (\d+), queue wait ([\d.]+)', re.M)
BURST = re.compile(r'^CPU bursts 15 frames valid (\d+) peak permille (\d+)/(\d+)/(\d+) main (\d+) near full (\d+)/(\d+)/(\d+) main (\d+)$', re.M)
REFLECTION = re.compile(r'^Reflection views: (\d+) queued (\d+) local (\d+) joined late$', re.M)


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def drive_stats(frames, finish):
    """Count missed refreshes once even when two adjacent frames were expensive."""
    keys = ('cpu','scheduler_cpu','cars','pose','commands','mesh_fragment','screen_fragment','queue')
    sums = {k:0 for k in keys}
    late_sums = sums.copy()
    total = late_frames = missed = prev_or_now = 0
    previous_cpu = 0
    for r in frames:
        cpu = int(r['cpu'])
        if 470 < int(r['scene']) <= finish:
            total += 1
            lost = max(0,int(r['flip_ticks'])-1)
            if lost:
                late_frames += 1
                missed += lost
                if max(cpu,previous_cpu)>16683:
                    prev_or_now += lost
            for k in keys:
                sums[k] += int(r[k])
                if lost:
                    late_sums[k] += int(r[k])
        previous_cpu = cpu
    def means(totals,count):
        return {k:round(v/count,2) for k,v in totals.items()} if count else None
    return dict(intervals=total, missed=missed, missed_after_cpu_over=prev_or_now,
                mean_us=means(sums,total), late_intervals=late_frames,
                late_mean_us=means(late_sums,late_frames))


def analyze(root):
    by_track = {}
    rows, views = [], [0, 0, 0]
    for folder in sorted(root.glob('track-*')):
        if not (folder/'frames.json').is_file():
            continue
        meta = json.loads((folder/'result.json').read_text())
        raw = (folder/'startup.log').read_bytes()
        require(sha256(raw).hexdigest() == meta['log_sha256'], str(folder))
        text = raw.decode(errors='replace').replace('\r\n', '\n')
        for a in REFLECTION.findall(text):
            views = [v+int(w) for v, w in zip(views, a)]
        with (folder/'frames.csv').open() as stream:
            frames = list(csv.DictReader(stream))
        require(len(frames) == meta['intervals'], 'Incomplete trace')
        require(meta['track'] not in by_track, 'Duplicate race')
        by_track[meta['track']] = drive_stats(frames,meta['finish_scene'])
        start = 470
        systems, mains, bursts = SYSTEM.findall(text), MAIN.findall(text), BURST.findall(text)
        require(len(systems) == len(mains) == meta['measured_windows'], 'Missing CPU windows')
        require(not bursts or len(bursts) == len(systems), 'Incomplete burst log')
        for i, ((seconds, mask, busy), (main, affinity, core, queue)) in enumerate(zip(systems, mains)):
            first = start+i*300+1
            data = frames[first-2:first+298]
            require(len(data)==300 and int(data[0]['scene'])==first and int(data[-1]['scene'])==first+299, 'Trace alignment')
            us = sum(int(x['present']) for x in data)
            cpu = sum(int(x['cpu']) for x in data)
            require(abs(us-float(seconds)*1e6)<4000 and abs(cpu/300000-float(main))<0.1, 'CPU alignment')
            loads = [float(n) for n in busy.split('/')]
            row = dict(track=meta['track'], first=first, last=first+299, active=mask, affinity=affinity,
                       last_cpu=core, main_pct=round(100*cpu/us, 3), wait_ms=float(queue),
                       missed=sum(max(0, int(x['flip_ticks'])-1) for x in data))
            for j, v in enumerate(loads):
                row[f'cpu{j}_pct'] = v
            if bursts:
                valid, *fields = map(int, bursts[i])
                require(0<=valid<=20 and all(0<=x<=valid for x in fields[4:]), 'Invalid burst counters')
                row['valid'] = valid
                for j,k in enumerate(('cpu0','cpu1','cpu2','main')):
                    row[k+'_peak15'] = fields[j]/10
                    row[k+'_near_full15'] = fields[j+4]
            rows.append(row)
    require(rows, 'No verified race logs')
    summary = dict(windows=len(rows), reflection_queued=views[0], reflection_local=views[1],
                   reflection_late=views[2], intervals15=sum(r.get('valid',0) for r in rows))
    for name in ('cpu0','cpu1','cpu2','cpu3','main'):
        values = [r[name+'_pct'] for r in rows if r[name+'_pct']>=0]
        require(values, 'No valid samples for '+name)
        item = dict(avg=round(statistics.fmean(values),2), peak=max(values))
        if summary['intervals15'] and name!='cpu3':
            item.update(peak15=max(r[name+'_peak15'] for r in rows),
                        near_full15=sum(r[name+'_near_full15'] for r in rows))
        summary[name] = item
    for key in ('cpu0','cpu1','cpu2','main'):
        if summary['intervals15']:
            peaks = [r for r in rows if r[key+'_peak15']>=100]
            summary[key]['blocks_with_100'] = len(peaks)
            summary[key]['max_block'] = max(rows,key=lambda r:r[key+'_peak15'])
    drive = dict(by_track=by_track)
    for k in ('intervals','late_intervals','missed','missed_after_cpu_over'):
        drive[k] = sum(v[k] for v in by_track.values())
    for k,weight in [('mean_us','intervals'),('late_mean_us','late_intervals')]:
        if drive[weight]:
            drive[k] = {field:round(sum(v[k][field]*v[weight] for v in by_track.values() if v[weight])
                                    /drive[weight],2) for field in next(iter(by_track.values()))['mean_us']}
    (root/'core-stalls.json').write_text(json.dumps(drive,indent=2)+'\n')
    with (root/'cores.csv').open('w', newline='', encoding='utf8') as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    (root/'cores.json').write_text(json.dumps(summary,indent=2)+'\n')
    return summary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folders', type=Path, nargs='+')
    for path in parser.parse_args().folders:
        result = analyze(path)
        print(path, result['windows'], 'blocks,', result['intervals15'], 'short samples')
        for name in ('cpu0','cpu1','cpu2','main'):
            print(name, {k:v for k,v in result[name].items() if k!='max_block'})
