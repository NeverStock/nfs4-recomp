"""Check and decode the paired Vita's CPU, GXM notification and flip records."""
from collections import namedtuple
import csv
from hashlib import sha256
import json
import math
from pathlib import Path
import re
import struct

BASE_ROW = struct.Struct('<19I')
SIM_ROW = struct.Struct('<24I')
ROW = struct.Struct('<27I')
BaseFrame = namedtuple('BaseFrame', 'scene begin render mesh_submit mesh_vertex mesh_fragment '
                   'screen_submit screen_vertex screen_fragment enqueue returned present_tick '
                   'callback flipped flip_tick cpu world cars commands')
STAGES = ('scheduler','physics','camera','skidmarks','steps')
SimulationFrame = namedtuple('SimulationFrame',BaseFrame._fields+STAGES)
DETAILS = ('scheduler','physics','camera','skidmarks','pose','steps','scheduler_cpu','skid_quads')
Frame = namedtuple('Frame',BaseFrame._fields+DETAILS)


def unpack(data, count):
    if len(data) == BASE_ROW.size*count:
        return [BaseFrame(*v) for v in BASE_ROW.iter_unpack(data)]
    if len(data)==SIM_ROW.size*count:
        return [SimulationFrame(*v) for v in SIM_ROW.iter_unpack(data)]
    require(len(data)==ROW.size*count, 'Unexpected frame layout')
    return [Frame(*v) for v in ROW.iter_unpack(data)]
END = re.compile(r'Frame trace rows (\d+) bytes (\d+) fences (\d+) callbacks (\d+) errors (\d+)')


def require(test, message):
    if not test:
        raise ValueError(message)


def race_clocks(text):
    """Read end-of-window samples. Boot clocks do not describe a live profile change."""
    pattern = re.compile(r'^Race clocks MHz: CPU (\d+) GPU (\d+) bus (\d+) crossbar (\d+) scene (\d+)$', re.M)
    samples = [list(map(int, match)) for match in pattern.findall(text)]
    if not samples and 'Race clocks MHz:' not in text:
        return {}  # Preserve the original report format for archived benchmarks.
    require(len(samples) == text.count('Race clocks MHz:') and
            len(samples) == len(re.findall(r'^Race [\d.]+ s: \d+ distinct native scenes', text, re.M))
            and all(min(s[:4]) > 0 for s in samples), 'Missing or invalid race clocks')
    profiles = sorted({tuple(s[:4]) for s in samples})
    cpu, gpu = profiles[0][:2] if len(profiles) == 1 else (None, None)
    return dict(cpu_mhz=cpu, gpu_mhz=gpu, clock_profiles=[list(p) for p in profiles],
                clock_samples=[dict(scene=s[4], mhz=s[:4]) for s in samples])


def trace_size(text):
    found = END.findall(text)
    require(len(found) == 1, 'Missing or ambiguous frame trace')
    count, size, *_ = map(int, found[0])
    require(1 < count <= 65536 and size in (BASE_ROW.size*count,SIM_ROW.size*count,ROW.size*count), 'Invalid frame trace size')
    return size


def delta(b, a):
    return (b-a) & 0xffffffff


def interval(a, b):
    # The callback can start before AddEntry returns. The notification thread
    # can wake later than the callback. Never derive busy time by subtraction.
    row = dict(scene=b.scene, present=delta(b.returned, a.returned), flip=delta(b.flipped, a.flipped),
               present_ticks=delta(b.present_tick, a.present_tick), flip_ticks=delta(b.flip_tick, a.flip_tick),
               queue=delta(b.returned, b.enqueue), wait_vblank=delta(b.flipped, b.callback),
               pending=delta(b.callback, b.enqueue), compose=delta(b.enqueue, b.render))
    # Measure the lifetime of this buffer, independently of flip cadence.
    # This includes presentation waits. It does not timestamp controller input.
    row['flip_age'] = delta(b.flipped, b.begin)
    row['producer'] = delta(b.enqueue, a.returned)
    for key in ('cpu', 'world', 'cars', 'commands'):
        row[key] = delta(getattr(b, key), getattr(a, key))
    if isinstance(b,(SimulationFrame,Frame)):
        for key in (DETAILS if isinstance(b,Frame) else STAGES):
            row[key] = delta(getattr(b,key), getattr(a,key))
    for pass_name in ('mesh', 'screen'):
        submit = getattr(b, pass_name+'_submit')
        for stage in ('vertex', 'fragment'):
            key = pass_name+'_'+stage
            row[key] = delta(getattr(b,key), submit) if submit else None
    row['prepare'] = delta(b.mesh_submit,b.begin) if b.mesh_submit else None
    return row


def statistics(values):
    v = sorted(x for x in values if x is not None)
    if not v:
        return None
    return dict(n=len(v), mean=round(sum(v)/len(v),2), p50=v[(len(v)-1)//2],
                p95=v[math.ceil(.95*len(v))-1], p99=v[math.ceil(.99*len(v))-1], max=v[-1],
                over_budget=sum(x*60>1000000 for x in v))


def summary(rows):
    def misses(key):
        return sum(max(0,r[key]-1) for r in rows)
    def same(key):
        return sum(r[key]==0 for r in rows)
    total = sum(r['flip'] for r in rows)
    return dict(intervals=len(rows), flip_elapsed_us=total, flip_fps=round(1e6*len(rows)/total,3),
                missed=misses('flip_ticks'), same=same('flip_ticks'),
                present_missed=misses('present_ticks'), present_same=same('present_ticks'),
                us={key:statistics(r[key] for r in rows) for key in rows[0]
                    if key not in ('scene','present_ticks','flip_ticks','steps','skid_quads')},
                ticks=sum(r['steps'] for r in rows) if 'steps' in rows[0] else None,
                skid_quads=sum(r['skid_quads'] for r in rows) if 'skid_quads' in rows[0] else None,
                slowest=sorted(rows,key=lambda x:-x['flip'])[:5])


REGION = re.compile(r'^Race CPU (\w+) calls (\d+) us (\d+) peak (\d+) over8 (\d+)$',re.M)
STREAM = re.compile(r'^Race disc requests (\d+) cached sectors (\d+) fallback sectors (\d+)$',re.M)


def latency_windows(text, finish):
    """Match complete 300-interval test windows, excluding startup and the finish."""
    if 'Race CPU ' not in text:
        return None
    parts = re.split('^Driving 300 frame intervals ', text, flags=re.M)[1:]
    require(parts, 'No timing markers for race CPU statistics')
    result = []
    labels = {'interrupt','cd','read','dispatch','scene'}
    if 'Race CPU idle ' in text:
        labels.add('idle')
    for optional in ('lighting','audio'):
        if f'Race CPU {optional} ' in text:
            labels.add(optional)
    previous = None
    for index,section in enumerate(parts):
        first = 471+300*index
        last = first+299
        rows = REGION.findall(section)
        require(len(rows)==len(labels) and {r[0] for r in rows}==labels,
                f'Incomplete CPU window ending at scene {last}')
        regions = {}
        for name,calls,total,peak,late in rows:
            count,us,maximum,delayed = map(int,(calls,total,peak,late))
            require(delayed<=count and maximum<=us and (delayed>0)==(maximum>8000)
                    and (count or not us), f'Invalid CPU timing for {name}')
            regions[name] = dict(calls=count,elapsed_us=us,peak_us=maximum,over_8ms=delayed)
        block = dict(first=first,last=last,regions=regions)
        if 'Race disc requests ' in text:
            matches = STREAM.findall(section)
            require(len(matches)==1, f'Incomplete disc window ending at scene {last}')
            now = tuple(map(int,matches[0]))
            if previous is not None:
                values = [x-y for x,y in zip(now,previous)]
                require(min(values)>=0,'Disc counters decreased')
                block['disc'] = dict(zip(('requests','cached','fallback'),values))
            previous = now
        # On the first report the extra timers still include the pre-race scenes.
        if index and last<=finish:
            result.append(block)
    return result


def verify(folder):
    text = (folder/'startup.log').read_text(errors='replace')
    report = json.loads((folder/'result.json').read_text())
    data = (folder/'frame-times.bin').read_bytes()
    digest = sha256(data).hexdigest()
    require(digest == (folder/'frame-times.sha256').read_text().strip(), 'Trace SHA-256 mismatch')
    require(len(data)==trace_size(text), 'Trace truncated')
    n, _, fences, callbacks, errors = map(int, END.search(text).groups())
    records = unpack(data,n)
    require(not errors and callbacks==n and n==report['last_scene']==report['intervals']+1,
            f'Frame trace incomplete ({n} rows, {callbacks} callbacks, {errors} errors)')
    require(all(r.scene==i and r.begin and r.render and r.enqueue and r.returned and
                r.callback and r.flipped for i,r in enumerate(records,1)), 'Missing frame or callback')
    for prefix in ('mesh','screen'):
        for r in records:
            stamps = [getattr(r,prefix+'_'+key) for key in ('submit','vertex','fragment')]
            require(all(stamps) or not any(stamps), f'Incomplete {prefix} fence on frame {r.scene}')
    meshes = sum(bool(r.mesh_submit) for r in records)
    screens = sum(bool(r.screen_submit) for r in records)
    require(screens==n and meshes and screens+meshes==fences, 'GXM fence coverage mismatch')
    rows = [interval(a,b) for a,b in zip(records,records[1:])]
    all_frames = summary(rows)
    require(sum(r['present'] for r in rows)==report['elapsed_us'] and
            max(r['present'] for r in rows)/1000==report['maximum_ms'] and
            all_frames['present_missed']==report['skipped_vblanks'] and
            all_frames['present_same']==report['same_vblank'], 'Trace disagrees with the game journal')
    # Charge each interval to its ending scene. Include the transition to
    # results and retain the first scene's preparation time separately.
    start = summary([r for r in rows if r['scene'] <= 470])
    drive = summary([r for r in rows if 470 < r['scene'] <= report['finish_scene']])
    after_finish = summary([r for r in rows if r['scene'] > report['finish_scene']])
    for field in ('intervals', 'missed', 'same', 'flip_elapsed_us'):
        require(start[field]+drive[field]+after_finish[field]==all_frames[field],
                'Incomplete display phase coverage')
    result = dict(track=report['track'], vpk_sha256=report['vpk_sha256'], trace_sha256=digest,
                  mesh_fences=meshes, screen_fences=screens, callbacks=callbacks, full=all_frames,
                  first_scene_us=delta(records[0].flipped,records[0].begin),
                  start=start, drive=drive, after_finish=after_finish)
    windows = latency_windows(text,report['finish_scene'])
    if windows is not None:
        result['latency_windows'] = windows
    with (folder/'frames.csv').open('w', newline='') as f:
        writer = csv.DictWriter(f,fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    (folder/'frames.json').write_text(json.dumps(result,indent=2)+'\n')
    print(report['track'], n, 'frames, display', all_frames['flip_fps'], 'fps, missed',
          all_frames['missed'], 'same', all_frames['same'], 'main p99 us', drive['us']['cpu']['p99'], flush=True)
    return result


if __name__ == '__main__':
    import sys
    for name in sys.argv[1:]:
        verify(Path(name))
