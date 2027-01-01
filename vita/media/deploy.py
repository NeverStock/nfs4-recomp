"""Update the registered NFS High Stakes development title over its paired bridge."""
import argparse
import hashlib
import sys
import tempfile
import time
from pathlib import Path
from zipfile import ZipFile
from bridge_put import put, UploadRejected

ROOT = Path(__file__).resolve().parents[2]
TITLE = 'NFSH00004'
# Internal disc slots, not ordinal positions in the frontend.
TRACK_SLOTS = (0, *range(2, 11))
MODULES = ('libgpu_es4_ext', 'libIMGEGL', 'libpvr2d', 'libpvrPSP2_WSEGL', 'libGLESv2')

def query(client, command):
    # Only retry a lost transport for idempotent queries and the wake lease.
    # A successful reply reporting an error still reaches the caller intact.
    if not command.startswith(('FILE_HASH ', 'KEEP_AWAKE ')) and command != 'STATUS':
        raise ValueError('Not a repeatable query')
    for attempt in range(6):
        try:
            return client.request(command)
        except OSError:
            if attempt==5:
                raise
            print('Retrying',command.split()[0],'after transport loss',flush=True)
            time.sleep(2)


def deploy(args,*,heartbeat=None):
    if args.test_drive and args.track is not None and args.track not in TRACK_SLOTS:
        raise ValueError(f'Unavailable test track slot {args.track}. Valid slots are {TRACK_SLOTS}')
    if getattr(args,'lan',None):
        if not (args.test_drive and args.track is not None and getattr(args,'full_race',False)):
            raise ValueError('LAN testing requires --test-drive, --track and --full-race')
        if args.lan not in ('host','join'):
            from ipaddress import IPv4Address
            IPv4Address(args.lan)
    sys.path.insert(0, str(args.bridge / 'pc'))
    import vita_bridge as api
    client = api.Client(args.host, api.load_key(args.bridge / 'pairing/pc-key.txt'))
    def running():
        if any(e.get('title_id') == TITLE for e in api.checked(client.request('RUNNING'))['entries']):
            return True
        process=client.request('PROCESS '+TITLE)
        return process.get('ok') and bool(process.get('process_id'))
    def stop_title():
        result=client.request('APP_STOP '+TITLE)
        for _ in range(50):
            if not running():return
            time.sleep(.2)
        api.checked(result)
        raise TimeoutError('The running game did not close')
    def path_hash(remote):
        result = query(client,'FILE_HASH ' + api.remote_path(remote))
        if result['ok']:
            return result['sha256']
        if result.get('code') == -2147418110:
            return 'missing'
        api.checked(result)
    prefix = f'ux0:app/{TITLE}/'
    with ZipFile(args.package) as package, tempfile.TemporaryDirectory() as work:
        names = [f'module/{name}.suprx' for name in MODULES if f'module/{name}.suprx' in package.namelist()] + ['eboot.bin']
        if package.testzip() or not set(names + ['sce_sys/param.sfo']).issubset(package.namelist()):
            raise ValueError('Incomplete game package')
        metadata=package.read('sce_sys/param.sfo')
        if TITLE.encode() + bytes([0]) not in metadata:
            raise ValueError('Unexpected package title ID')
        if path_hash(prefix+'sce_sys/param.sfo') != hashlib.sha256(metadata).hexdigest():
            raise ValueError('The installed development title has different registration metadata')
        if running():
            stop_title()
        module_dir = api.remote_path(prefix+'module')
        if len(names)>1 and not client.request('FILE_LIST '+module_dir+' 0')['ok']:
            api.checked(client.request('FILE_MKDIR '+module_dir))
        for name in names:
            local=Path(work)/Path(name).name
            local.write_bytes(package.read(name))
            remote=prefix+name
            expected=path_hash(remote)
            try:
                put(client,api,local,remote,expected,heartbeat=heartbeat)
            except UploadRejected as error:
                if error.error=='commit_failed' and name=='eboot.bin':
                    # The app mount can survive leaving RUNNING. Reuse only the
                    # complete, verified upload for this stopped development title.
                    desired=hashlib.sha256(local.read_bytes()).hexdigest()
                    status=api.checked(client.request('UPLOAD_STATUS'))
                    if (not status.get('active') or status['path']!=remote
                            or status['received']!=status['total'] or status['total']!=local.stat().st_size
                            or path_hash(remote)!=expected or path_hash(remote+'.vab-up2')!=desired):
                        raise
                    stop_title()
                    time.sleep(1)
                    try:
                        api.checked(client.request('UPLOAD_COMMIT '+status['token']))
                    except (OSError, api.BridgeError):
                        if path_hash(remote)!=desired:raise
                    else:
                        if path_hash(remote)!=desired:
                            raise RuntimeError('Retried NFS executable failed readback verification')
                elif (error.error,error.code)==('stage_create',-2147418099):
                    stop_title()
                    time.sleep(1)
                    put(client,api,local,remote,expected,heartbeat=heartbeat)
                else:raise
        if args.test_drive:
            marker=Path(work)/'test-drive.once'
            contents=f'track={args.track}' if args.track is not None else 'One race capture'
            if getattr(args,'full_race',False):
                contents+='\nfull_race=1\n'
                if getattr(args,'look_test',False):
                    mode={'parked':3,'quick':4}.get(args.look_test,1)
                    contents+=f'look_test={mode}\n'
                if getattr(args,'rivals',None) is not None:
                    contents+=f'rivals={args.rivals}\n'
                if getattr(args,'audio_compare',False):contents+='audio_compare=1\n'
                if getattr(args,'laps',None) is not None:
                    contents+=f'\nlaps={args.laps}\n'
                if getattr(args,'return_menu',False):
                    contents+='\nreturn_menu=1\n'
                if getattr(args,'capture_replay',False):contents+='capture_replay=1\n'
            if getattr(args,'frontend',None):
                contents+=f'\nfrontend={args.frontend}\n'
            if getattr(args,'save_test',False):
                contents+='\nsave_test=1\n'
            if getattr(args,'issue_test',False):
                contents+='\nissue_test=1\n'
            if getattr(args,'motion_capture',False):
                contents+='\nmotion_capture=1\n'
                if getattr(args,'truck_capture',False):
                    contents+='truck_capture=1\n'
                if getattr(args,'sample_scenes',None):
                    if getattr(args,'by_slice',False):contents+='by_slice=1\n'
                    if getattr(args,'sample_car',None) is not None:
                        contents+=f'sample_car={args.sample_car}\n'
                    for scene in args.sample_scenes:
                        contents+=f'shot_at={scene}\n'
                    if getattr(args,'look_right',None):
                        begin,end=args.look_right
                        contents+=f'look_begin={begin}\nlook_end={end}\n'
                if getattr(args,'defect_capture',False):
                    contents+='defect_capture=1\n'
                    if getattr(args,'impact_car',None) is not None:
                        contents+=f'impact_car={args.impact_car}\n'
                        if getattr(args,'impact_upgrades',None) is not None:
                            contents+=f'impact_upgrades={args.impact_upgrades}\n'
                        if getattr(args,'arch_capture',False):
                            contents+='arch_capture=1\n'
                            if getattr(args,'contact_capture',False):
                                contents+='contact_capture=1\n'
                                if getattr(args,'audio_settings_test',False):contents+='audio_settings_test=1\n'
                                if getattr(args,'pause_sequence',None):contents+=f'pause_sequence={args.pause_sequence}\n'
                                if getattr(args,'pause_forfeit',False):contents+='pause_forfeit=1\n'
                                if getattr(args,'curb_capture',False):contents+='curb_capture=1\n'
                                if getattr(args,'arch_sweep',False):contents+='arch_sweep=1\n'
                                if getattr(args,'wheel_crop',False):contents+='wheel_crop=1\n'
                                if getattr(args,'opposite_side',False):contents+='opposite_side=1\n'
                            if getattr(args,'wheel_field',None):
                                contents+=f'wheel_field={args.wheel_field}\n'
                        if getattr(args,'traffic_capture',False):
                            contents+='traffic_capture=1\n'
            for option in ('weather','night','mirror'):
                value=getattr(args,option,None)
                if args.track is not None and value is not None:
                    contents+=f'\n{option}={value}\n'
            if getattr(args,'trial',None) is not None and getattr(args,'full_race',False):
                if args.trial not in (0,1,2,3,4,5,7,8):
                    raise ValueError('Unknown Vita trial')
                contents+=f'\ntrial={args.trial}\n'
            if getattr(args,'pin_geometry',False) and args.track is not None:
                contents+='\npin_geometry=1\n'
            if getattr(args,'geometry_workers',None) is not None and args.track is not None:
                contents+=f'\ngeometry_workers={args.geometry_workers}\n'
            if getattr(args,'serial_lists',False) and args.track is not None:
                contents+='\nserial_lists=1\n'
            if getattr(args,'serial_packets',False) and args.track is not None:
                contents+='\nserial_packets=1\n'
            if getattr(args,'reference_subdivision',False) and args.track is not None:
                contents+='\nreference_subdivision=1\n'
            if getattr(args,'native_road',False) and args.track is not None:
                contents+='\nnative_road=1\n'
            if getattr(args,'native_geometry',False) and args.track is not None:
                contents+='\nnative_geometry=1\n'
            if getattr(args,'native_scene',False) and args.track is not None:
                contents+='\nnative_scene=1\n'
            if getattr(args,'resident_indices',False) and args.track is not None:
                contents+='\nresident_indices=1\n'
            if getattr(args,'lan',None):
                contents+='\nlan='+args.lan+'\n'
            marker.write_text(contents,encoding='ascii')
            destination='ux0:data/nfs4hs/test-drive.once'
            put(client,api,marker,destination,path_hash(destination))
        elif getattr(args,'native_scene',False):
            marker=Path(work)/'native-race-scene'
            marker.write_text('1\n',encoding='ascii')
            destination='ux0:data/nfs4hs/native-race-scene'
            put(client,api,marker,destination,path_hash(destination))
    if args.launch:
        api.checked(client.request('LAUNCH '+TITLE))
        print('Launch requested for',TITLE,flush=True)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('host')
    p.add_argument('--lan',help='LAN race test role: host, join or host IPv4 address')
    p.add_argument('--audio-compare',action='store_true',
                   help='compare mixer priorities for 120 seconds during a one-shot full race')
    p.add_argument('--package',type=Path,default=ROOT/'build/vita/NFS4-High-Stakes-dev.vpk')
    p.add_argument('--bridge',type=Path,default=ROOT.parent/'vita-agent-bridge')
    p.add_argument('--test-drive',action='store_true')
    p.add_argument('--frontend',type=int,choices=(1,2,3,4,5),help='profile intro and menus (1), skip intro (2), time one minute of rotation (3), test reverse navigation (4), or stay on the LAN menu for music testing (5)')
    p.add_argument('--opposite-side',action='store_true',help='test the other side at full steering lock during a contact capture')
    p.add_argument('--save-test',action='store_true',help='exercise the save menu with isolated memory card images')
    p.add_argument('--wheel-crop',action='store_true',help='save the native 560 x 240 wheel region for contact shots 2-9')
    p.add_argument('--arch-sweep',action='store_true',help='repeat an oblique camera sweep during the wheel contact test')
    p.add_argument('--curb-capture',action='store_true',help='use chase camera and braking during the contact test')
    p.add_argument('--contact-capture',action='store_true',help='test pause and record four wheel contacts through a barrier collision')
    p.add_argument('--audio-settings-test',action='store_true',help='open Audio Settings during the pause test, adjust volume and resume')
    p.add_argument('--pause-sequence',help='pause test inputs: UDLR, lr held, X cross, T triangle, S start, P capture, - wait')
    p.add_argument('--pause-forfeit',action='store_true',help='select the mode 6 pause menu on isolated test cards')
    p.add_argument('--wheel-field',type=int,choices=(1,2),help='capture nearby traffic (1) or a hot pursuit duel (2) during wheel tests')
    p.add_argument('--arch-capture',action='store_true',help='capture five pairs of wheel arch and road contact frames')
    p.add_argument('--traffic-capture',action='store_true',help='follow traffic and capture a damaged panel during an impact test')
    p.add_argument('--impact-upgrades',type=int,choices=range(8),help='upgrade bitmask applied to the temporary test car only')
    p.add_argument('--impact-car',type=int,choices=range(18),help='stock entry for a guardrail contact test')
    p.add_argument('--defect-capture',action='store_true',help='capture side/front views and contact effects during a motion test')
    p.add_argument('--truck-capture',action='store_true',help='capture oncoming white box trucks in a one-shot Route Adonf race')
    p.add_argument('--sample-scenes',nargs=10,type=int,help='ten ascending race scene numbers for motion capture')
    p.add_argument('--sample-car',type=int,choices=range(18),help='stock car for the sampled race')
    p.add_argument('--by-slice',action='store_true',help='interpret --sample-scenes as forward track slices')
    p.add_argument('--capture-replay',action='store_true',help='open and capture the replay after results')
    p.add_argument('--look-right',nargs=2,type=int,metavar=('FIRST','END'),help='side camera interval during custom sampling')
    p.add_argument('--look-test',nargs='?',const='moving',choices=('moving','parked','quick'),
                   help='test moving or parked orbit, or immediate rear view and release')
    p.add_argument('--rivals',type=int,choices=range(8),help='AI drivers in the isolated offline race test')
    p.add_argument('--motion-capture',action='store_true',help='save native menu and driving frames for visual checks')
    p.add_argument('--laps',type=int,choices=(1,2),help='override the two-lap full race test')
    p.add_argument('--return-menu',action='store_true',help='confirm results and check another 120 menu frames')
    p.add_argument('--full-race',action='store_true',help='drive two complete laps through the results screen')
    p.add_argument('--track',type=int,choices=TRACK_SLOTS,help='track slot for the one-shot driving test')
    p.add_argument('--weather',type=int,choices=(0,1),help='precipitation in a one-shot driving test')
    p.add_argument('--night',type=int,choices=(0,1),help='night lighting in a one-shot driving test')
    p.add_argument('--mirror',type=int,choices=(0,1),help='horizontal reflection in a one-shot driving test')
    p.add_argument('--issue-test',action='store_true',help='test annotated menu and race captures with --test-drive --track')
    p.add_argument('--launch',action='store_true')
    p.add_argument('--resident-indices',action='store_true',help='use persistent GXM indices for this driving test')
    p.add_argument('--native-geometry',action='store_true',help='submit road and car polygons directly to GXM')
    p.add_argument('--native-scene',action='store_true',help='build road and cars from source geometry in GXM')
    args=p.parse_args()
    if args.rivals is not None and (not args.full_race or args.lan):
        p.error('--rivals requires an offline --full-race test')
    if args.look_test and (not args.full_race or args.motion_capture or args.lan):
        p.error('--look-test requires --full-race without --motion-capture or LAN')
    if args.audio_compare and not args.full_race:
        p.error('--audio-compare requires --full-race')
    if args.save_test and (not args.test_drive or args.track is None or args.motion_capture or args.full_race or args.issue_test or args.frontend):
        p.error('--save-test requires --test-drive --track without other menu or driving tests')
    if args.curb_capture and not args.contact_capture:
        p.error('--curb-capture requires --contact-capture')
    if args.audio_settings_test and not args.contact_capture:
        p.error('--audio-settings-test requires --contact-capture')
    if args.pause_forfeit and not args.pause_sequence:
        p.error('--pause-forfeit requires --pause-sequence')
    if args.pause_sequence is not None:
        if not args.contact_capture or args.audio_settings_test:
            p.error('--pause-sequence requires --contact-capture without --audio-settings-test')
        if not 1<=len(args.pause_sequence)<=40 or set(args.pause_sequence)-set('UDLRlrXTSP-'):
            p.error('--pause-sequence expects 1 to 40 characters from UDLRlrXTSP-')
    if args.truck_capture and (not args.test_drive or args.track!=3 or not args.full_race or
            not args.motion_capture or args.defect_capture or args.sample_scenes or args.lan):
        p.error('--truck-capture needs --test-drive --track 3 --full-race --motion-capture without LAN or other captures')
    if args.sample_car is not None and not args.sample_scenes:
        p.error('--sample-car needs --sample-scenes')
    if args.by_slice and not args.sample_scenes:
        p.error('--by-slice needs --sample-scenes')
    if args.capture_replay and (not args.sample_scenes or args.return_menu or args.lan):
        p.error('--capture-replay needs --sample-scenes without --return-menu or LAN')
    if args.sample_scenes and (not args.test_drive or args.track is None or not args.full_race or not args.motion_capture
            or args.defect_capture or min(args.sample_scenes)<1 or sorted(set(args.sample_scenes))!=args.sample_scenes):
        p.error('--sample-scenes needs ten increasing positive scenes, --test-drive --track --full-race --motion-capture without --defect-capture')
    if args.look_right and (not args.sample_scenes or not 0<args.look_right[0]<args.look_right[1]):
        p.error('--look-right needs a positive start and later end with --sample-scenes')
    if args.issue_test and (not args.test_drive or args.track is None or args.motion_capture or args.full_race):
        p.error('--issue-test requires --test-drive --track without motion capture or full race')
    if args.frontend and (not args.test_drive or args.track is None or args.full_race or args.motion_capture):
        p.error('--frontend requires --test-drive and --track without full race or readback')
    if args.wheel_crop and not args.contact_capture:
        p.error('--wheel-crop requires --contact-capture')
    if args.arch_sweep and (not args.contact_capture or args.curb_capture):
        p.error('--arch-sweep requires --contact-capture without --curb-capture')
    if args.opposite_side and not args.contact_capture:
        p.error('--opposite-side requires --contact-capture')
    if args.contact_capture and (not args.arch_capture or args.wheel_field):
        p.error('--contact-capture requires --arch-capture without --wheel-field')
    if args.wheel_field and not args.arch_capture:
        p.error('--wheel-field requires --arch-capture')
    if args.arch_capture and (args.impact_car is None or args.traffic_capture):
        p.error('--arch-capture requires --impact-car without --traffic-capture')
    if args.traffic_capture and args.impact_car is None:
        p.error('--traffic-capture requires --impact-car')
    if args.impact_upgrades is not None and args.impact_car is None:
        p.error('--impact-upgrades requires --impact-car')
    if args.impact_car is not None and not args.defect_capture:
        p.error('--impact-car requires --defect-capture')
    if args.defect_capture and not (args.motion_capture and args.full_race):
        p.error('--defect-capture requires --motion-capture and --full-race')
    if args.motion_capture and (not args.test_drive or args.track is None):
        p.error('--motion-capture requires --test-drive and --track')
    if args.laps is not None and not args.full_race:
        p.error('--laps requires --full-race')
    if args.return_menu and not args.full_race:
        p.error('--return-menu requires --full-race')
    if args.full_race and (not args.test_drive or args.track is None):
        p.error('--full-race requires --test-drive and --track')
    if (args.weather is not None or args.night is not None) and (not args.test_drive or args.track is None):
        p.error('--weather and --night require --test-drive and --track')
    deploy(args)
