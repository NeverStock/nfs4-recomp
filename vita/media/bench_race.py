"""Run the same moving-camera race on chosen slots through the paired Vita bridge."""
import argparse
import contextlib
import hashlib
import os
import tempfile
import re
import sys
import shutil
import time
from pathlib import Path
from deploy import ROOT, TRACK_SLOTS, deploy

@contextlib.contextmanager
def reserve_device(host):
    # Only one benchmark can own the foreground game and its startup journal.
    key=hashlib.sha256(host.encode()).hexdigest()[:16]
    with (Path(tempfile.gettempdir())/f'nfs4-bench-{key}.lock').open('a+b') as handle:
        if os.name=='nt':
            import msvcrt
            while True:
                handle.seek(0)
                try:
                    msvcrt.locking(handle.fileno(),msvcrt.LK_NBLCK,1)
                    break
                except OSError:time.sleep(2)
        else:
            import fcntl
            fcntl.flock(handle.fileno(),fcntl.LOCK_EX)
        yield

WINDOW=re.compile(
    r'^Driving 300 frame intervals ([\d.]+) s ([\d.]+) fps, median/p95/p99/max '
    r'[\d.]+/([\d.]+)/[\d.]+/[\d.]+ ms, skipped vblanks (\d+)(?:, same vblank (\d+))?$')
CPU_WINDOW=re.compile(r'^CPU 300 frames [\d.]+ s active mask [\da-f]+, busy core 0/1/2/3 ((?:-?[\d.]+/){3}-?[\d.]+)%$')
GPU_PROBE=re.compile(r'^GXM completion scene (\d+), mesh passes (\d+), end through finish ([\d.]+) ms$')
CAR_LIST=re.compile(r'^Car list visibility: (\d+)/(\d+) prepared entries, (\d+) submitted views$')
WORLD_LIST=re.compile(r'^World list projection: (\d+) prepared vertices, (\d+) submitted groups$')
MODEL_LIST=re.compile(r'^Car list projection: (\d+) prepared vertices, (\d+) submitted groups$')
DRAW_PACKETS=re.compile(r'^Draw-list worker packets: (\d+) world, (\d+) cars, (\d+) barriers$')
DIRECT_DRAW_PACKETS=re.compile(r'^Draw-list direct road packets: (\d+)$')
NATIVE_ROAD_PACKETS=re.compile(r'^Native road packets: (\d+) recorded, (\d+) drawn, (\d+) materialized, (\d+) replaced$')
NATIVE_POLYGONS=re.compile(
    r'^Native polygons: road (\d+)/(\d+), cars (\d+)/(\d+) drawn/recorded, '
    r'(\d+) restored words, (\d+) discarded words, (\d+) reused slots$',re.M)
RESIDENT_INDICES=re.compile(
    r'^Resident indices (road|cars): (\d+) draws, (\d+) reused across scenes, '
    r'(\d+) uploads, (\d+) fallbacks, (\d+) bytes$',re.M)

def verify_direct(text, *, race=True):
    records=[]
    for line in text.splitlines():
        if not line.startswith('Direct frames='):continue
        row={name:int(value) for name,value in re.findall(r'(\w+)=(\d+)',line)}
        for key in ('packets','OT','clears','arenaWrites','orderWrites','offscreen'):
            if row.get(key)!=0:raise ValueError(f'Unexpected or missing {key} in {line}')
        records.append(row)
    if not records or 'Stopped at ' in text:
        raise ValueError('Missing direct renderer counters or stopped game')
    required=['frames','draws','menu','preview']
    if race:required.extend(('hud','map','tach','effects'))
    if any(records[-1].get(key,0)<=0 for key in required):
        raise ValueError(f'Incomplete native draw coverage: {records[-1]}')
    return records[-1]

def race_result(windows):
    elapsed=0.
    paced=True
    for window in windows:
        match=WINDOW.fullmatch(window)
        if not match:raise ValueError(f'Invalid frame timing record: {window}')
        duration,fps,_,missed,same=match.groups()
        elapsed+=float(duration)
        paced &= 59.5<=float(fps)<=60.5 and int(missed)==0 and same=='0'
    return len(windows)*300/elapsed,paced

def collect(args, track):
    import vita_bridge as api
    client = api.Client(args.host, api.load_key(args.bridge / 'pairing/pc-key.txt'))
    path = api.remote_path('ux0:data/nfs4hs/startup.log')
    marker = api.remote_path('ux0:data/nfs4hs/test-drive.once')
    args.track = track
    deploy(args)
    time.sleep(4)
    journal = bytearray()
    dest = args.output / f'track-{track:02}.log'
    startup = time.monotonic() + 180
    until = time.monotonic() + 900
    progress=time.monotonic()
    marker_consumed=False
    while time.monotonic() < until:
        if time.monotonic()>=startup and b'First game race scene' not in journal:
            raise RuntimeError(f'Race did not start within three minutes: {dest}')
        try:
            if not marker_consumed:
                result=client.request('FILE_HASH '+marker)
                if result.get('ok'):
                    time.sleep(2)
                    continue
                if result.get('code')!=-2147418110:
                    api.checked(result)
                marker_consumed=True
            response = api.checked(client.request(f'FILE_READ {path} {len(journal)} 4096'))
        except (OSError, api.BridgeError):
            time.sleep(2)
            continue
        chunk = bytes.fromhex(response['data_hex'])
        if not chunk:
            if b'First game race scene' in journal and time.monotonic()-progress>=45:
                raise RuntimeError(f'Race journal stopped advancing during driving: {dest}')
            time.sleep(2)
            continue
        progress=time.monotonic()
        journal.extend(chunk)
        dest.write_bytes(journal)
        text = journal.decode(errors='replace')
        if 'Stopped at ' in text:raise RuntimeError(text.split('Stopped at ')[-1][:100])
        # A bridge read may stop halfway through the newest timing record.
        complete=text.rpartition('\n')[0].splitlines()
        windows = [s for s in complete if WINDOW.fullmatch(s)]
        if len(windows) < args.windows:continue
        if getattr(args,'reference_subdivision',False) and 'Road subdivision reference' not in complete:
            raise RuntimeError(f'Original road subdivision was not selected: {dest}')
        if getattr(args,'require_direct',False):
            stats=verify_direct('\n'.join(complete))
            print('Device direct renderer counters',stats,flush=True)
        asset = re.search(r'Native race scene loaded (zTr\d\d)[NSW]?\.grp', text, re.I)
        if not asset and not getattr(args,'require_direct',False):
            asset=re.search(r'Race track asset (zTr\d\d)[NSW]?\.grp', text, re.I)
        positions = re.findall(r'Race scene (\d+), camera \d+, car XZ (-?\d+ -?\d+)', text)
        moving = {xyz for n,xyz in positions if int(n)>=470}
        for i in range(args.windows):
            first=470+300*i
            if len({xyz for n,xyz in positions if first<=int(n)<first+300})<2:
                raise RuntimeError(f'Car movement unverified in window {i+1}: {dest}')
        first_sample=next((s for s in complete if s.startswith('Race scene ') and int(s.split()[2].rstrip(','))>=470),None)
        timed=text.partition(first_sample)[2] if first_sample else ''
        draws=re.findall(r'Race [\d.]+ s: \d+ distinct native scenes, \d+ presents, (\d+) GXM / (\d+) guest primitives',timed)
        native=bool(draws) and all(int(gxm)>0 and int(guest)==0 for gxm,guest in draws)
        native&='source native world, destination 960 x 544' in text and 'Race capture 2, native GPU surface' in text
        native &= 'Native VITA gxm surface 960 x 544' in text and 'Native perspective and depth probe passed' in text
        if not asset or asset[1].lower()!=f'ztr{track:02}' or not native or len(moving)<2 or f'Race track slot {track}' not in text.splitlines():
            raise RuntimeError(f'Cannot verify selected track and movement: {dest}')
        if getattr(args,'weather',None) is not None or getattr(args,'night',None) is not None:
            state=re.search(r'^Race weather (\d+) night (\d+)$',text,re.M)
            if (not state or (args.weather is not None and int(state[1])!=args.weather) or
                    (args.night is not None and int(state[2])!=args.night)):
                raise RuntimeError(f'Cannot verify selected weather and time of day in {dest}')
        if getattr(args,'native_scene',False):
            built=re.findall(r'^Native race scene frame (\d+): (\d+) ground, (\d+) objects, (\d+) car triangles',text,re.M)
            if 'Native race scene enabled' not in complete or 'Native race scene fallback' in text:
                raise RuntimeError(f'The game used the compatibility builders: {dest}')
            for i in range(args.windows):
                start=470+300*i
                samples=[(int(ground),int(cars)) for n,ground,_,cars in built if start<=int(n)<start+300]
                if not samples or not all(ground>0 for ground,_ in samples) or not any(cars>0 for _,cars in samples):
                    raise RuntimeError(f'Native road and cars were not verified in window {i+1}: {dest}')
        if getattr(args,'require_road',False):
            weighted=[int(x) for x in re.findall(r'^Weighted road draws (\d+)$',timed,re.M)]
            indexed=[(int(a),int(b)) for a,b in re.findall(r'^Indexed road: (\d+) references, (\d+) GPU vertices$',timed,re.M)]
            if 'Road weighted GXM comparison passed' not in complete or not weighted or min(weighted)<=0 or not indexed or not all(0<b<=a for a,b in indexed) or not any(b<a for a,b in indexed):
                raise RuntimeError(f'Indexed road rendering was inactive during driving: {dest}')
        if getattr(args,'require_profile',False):
            core_windows=[match[1].split('/') for line in timed.splitlines() if (match:=CPU_WINDOW.fullmatch(line))]
            gpu_frames={int(match[1]) for line in complete if (match:=GPU_PROBE.fullmatch(line))
                        and int(match[2])>0 and float(match[3])>0}
            if (len(core_windows)<args.windows or any(not 0<=float(core)<=100 for sample in core_windows for core in sample)
                    or len(gpu_frames)<12):
                raise RuntimeError(f'Incomplete CPU or GPU profile: {dest}')
        if getattr(args,'require_car_list',False):
            records=[tuple(map(int,match.groups())) for line in timed.splitlines() if (match:=CAR_LIST.fullmatch(line))]
            if not any(0<used<=lookups and views>0 for used,lookups,views in records):
                raise RuntimeError(f'Parallel car visibility was inactive during driving: {dest}')
        if getattr(args,'require_world_list',False):
            records=[tuple(map(int,match.groups())) for line in timed.splitlines() if (match:=WORLD_LIST.fullmatch(line))]
            if not any(vertices>0 and groups>0 for vertices,groups in records):
                raise RuntimeError(f'Parallel world projection was inactive during driving: {dest}')
        if getattr(args,'require_model_list',False):
            records=[tuple(map(int,match.groups())) for line in timed.splitlines() if (match:=MODEL_LIST.fullmatch(line))]
            if not any(vertices>0 and groups>0 for vertices,groups in records):
                raise RuntimeError(f'Parallel car projection was inactive during driving: {dest}')
        if getattr(args,'require_draw_packets',False):
            records=[match.groups() for line in timed.splitlines() if (match:=DRAW_PACKETS.fullmatch(line))]
            if not all(sum(int(row[i]) for row in records)>0 for i in (0,1)):
                raise RuntimeError(f'Parallel packet writing was inactive during driving: {dest}')
        if getattr(args,'require_direct_packets',False):
            if not any(int(match[1])>0 for line in timed.splitlines() if (match:=DIRECT_DRAW_PACKETS.fullmatch(line))):
                raise RuntimeError(f'Parallel direct road packet writing was inactive during driving: {dest}')
        polygons=NATIVE_POLYGONS.findall(timed)
        if getattr(args,'native_geometry',False):
            if 'Native road and car geometry enabled' not in complete or not all(
                any(int(row[i])>0 for row in polygons) for i in (0,2)
            ):
                raise RuntimeError(f'Native road or car polygons did not reach the renderer during driving: {dest}')
        elif 'Native road and car geometry enabled' in complete:
            raise RuntimeError(f'Native geometry unexpectedly enabled in the control: {dest}')
        if getattr(args,'native_road',False):
            road_draws=any(int(row[0])>0 for row in polygons) or any(
                int(match[2])>0 for line in timed.splitlines() if (match:=NATIVE_ROAD_PACKETS.fullmatch(line)))
            if 'Native road command path enabled' not in complete or not road_draws:
                raise RuntimeError(f'Native road commands did not reach the renderer during driving: {dest}')
        if getattr(args,'resident_indices',False):
            reused={kind for kind,draws,hits,uploads,_,size in RESIDENT_INDICES.findall(timed)
                    if 0<int(hits)<=int(draws)-int(uploads) and int(size)>0}
            if 'Resident mesh indices enabled' not in complete or reused!={'road','cars'}:
                raise RuntimeError(f'Missing between-scene reuse for road or car indices: {dest}')
        elif 'Resident mesh indices enabled' in complete:
            raise RuntimeError(f'Resident indices unexpectedly enabled in the control: {dest}')
        print(f'Track {track}, {asset[1]}, {len(moving)} different car positions',flush=True)
        windows=windows[:args.windows]
        for window in windows: print(window,flush=True)
        fps,paced=race_result(windows)
        print(f'{asset[1]}: {len(windows)*300} intervals, {fps:.2f} fps, stable 60: {paced}',flush=True)
        return asset[1],paced
    raise TimeoutError(f'No complete on-device driving measurement: {dest}')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('host')
    p.add_argument('--package',type=Path,required=True)
    p.add_argument('--bridge',type=Path,default=ROOT.parent/'vita-agent-bridge')
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--tracks',type=int,choices=TRACK_SLOTS,nargs='+',required=True)
    p.add_argument('--windows',type=int,default=2)
    p.add_argument('--require-60',action='store_true',help='return a failure after completing all tracks if any missed the display cadence')
    p.add_argument('--require-road',action='store_true',help='also require the hardware road shader and indexed draws in the timed race')
    p.add_argument('--require-profile',action='store_true',help='require per-core CPU samples in each timed window and all twelve GXM probes')
    p.add_argument('--require-car-list',action='store_true',help='require worker-prepared car visibility in the timed race')
    p.add_argument('--require-world-list',action='store_true',help='require worker-prepared world projections in the timed race')
    p.add_argument('--require-model-list',action='store_true',help='require worker-prepared car projections in the timed race')
    p.add_argument('--require-draw-packets',action='store_true',help='require worker-written world and car packets in the timed race')
    p.add_argument('--require-direct-packets',action='store_true',help='require worker-written direct road packets in the timed race')
    p.add_argument('--serial-lists',action='store_true',help='use the original serial draw-list builders for this race')
    p.add_argument('--serial-packets',action='store_true',help='pack commands on the main thread while keeping parallel projection enabled')
    p.add_argument('--reference-subdivision',action='store_true',help='use the translated subdivision frame and LOD routines')
    p.add_argument('--native-road',action='store_true',help='submit opaque road commands directly through the ordering table')
    p.add_argument('--native-geometry',action='store_true',help='submit and verify direct GXM polygons for the road and cars')
    p.add_argument('--native-scene',action='store_true',help='verify the source-geometry road and car builders in a race')
    p.add_argument('--require-direct',action='store_true',help='verify native draws, HUD and zero legacy activity on the console')
    p.add_argument('--weather',type=int,choices=(0,1),help='select precipitation for every test track')
    p.add_argument('--night',type=int,choices=(0,1),help='select night lighting for every test track')
    p.add_argument('--resident-indices',action='store_true',help='use and verify persistent road and car indices')
    geometry=p.add_mutually_exclusive_group()
    geometry.add_argument('--pin-geometry',action='store_true',help='benchmark with the main and geometry threads pinned to distinct user cores')
    geometry.add_argument('--geometry-workers',type=int,choices=(1,2),help='select the number of geometry threads for the one-shot race')
    args=p.parse_args()
    if args.require_direct:args.native_scene=True
    if args.windows<1:p.error('at least one measured window is required')
    args.launch=args.test_drive=True
    args.output.mkdir(parents=True,exist_ok=True)
    sys.path.insert(0,str(args.bridge/'pc'))
    with reserve_device(args.host), tempfile.TemporaryDirectory() as work:
        # A build can finish while a long suite is running. Pin one binary for every track.
        package=Path(work)/'race.vpk'
        shutil.copyfile(args.package,package)
        args.package=package
        print('Benchmark VPK SHA-256',hashlib.sha256(package.read_bytes()).hexdigest(),flush=True)
        observed=set()
        failed=[]
        for track in args.tracks:
            asset,paced=collect(args,track)
            if not paced:failed.append(asset)
            if asset in observed:raise RuntimeError(f'The console loaded {asset} twice')
            observed.add(asset)
        if args.require_60 and failed:
            raise SystemExit('60 fps check failed on '+', '.join(failed))
