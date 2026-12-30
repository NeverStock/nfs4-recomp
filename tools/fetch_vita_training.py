"""Fetch the bounded GCC training stream from the paired Vita and verify its contents."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
import time

from build_vita_trial import TRAIN, ROOT

sys.path.insert(0,str(ROOT/'vita/media'))
from bench_race import reserve_device


def split(raw):
    pos=0
    def get(n):
        nonlocal pos
        if n>len(raw)-pos:raise ValueError('Truncated training stream')
        pos+=n
        return raw[pos-n:pos]
    def word():return struct.unpack('<I',get(4))[0]
    if word()!=0x3150474e:raise ValueError('Invalid profile header')
    outputs={}
    allowed={name+'.gcda' for name in TRAIN}
    while True:
        size=word()
        if not size:break
        name=get(size).decode('ascii')
        if name not in allowed or name in outputs:raise ValueError('Unexpected unit '+repr(name))
        data=bytearray()
        while True:
            n=word()
            if not n:break
            data.extend(get(n))
        if data[:4]!=b'adcg':raise ValueError('Invalid GCDA file '+name)
        outputs[name]=data
    if set(outputs)!=allowed or pos!=len(raw):raise ValueError('Missing GCC records or extra data')
    return outputs


def fetch(api,client):
    remote=api.remote_path('ux0:data/nfs4hs/arm-training.bin')
    digest=lambda:api.checked(client.request('FILE_HASH '+remote))['sha256']
    expected=digest()
    data=bytearray()
    for _ in range(10):
        try:
            while len(data)<8000000:
                r=api.checked(client.request(f'FILE_READ {remote} {len(data)} 4096'))
                chunk=bytes.fromhex(r['data_hex'])
                if r['offset']!=len(data) or len(chunk)>4096:raise ValueError('Invalid offset')
                data.extend(chunk)
                if len(chunk)<4096 or sha256(data).hexdigest()==expected:
                    if sha256(data).hexdigest()!=expected or digest()!=expected:
                        raise ValueError('Training stream changed')
                    return data
            raise ValueError('Excessive training data')
        except (api.BridgeError,OSError):
            if digest()!=expected:raise ValueError('Profile changed on device')
            time.sleep(1)
    raise TimeoutError('Training file transfer failed')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('host')
    p.add_argument('work',type=Path)
    p.add_argument('race',type=Path)
    p.add_argument('--bridge',type=Path,default=ROOT.parent/'vita-agent-bridge')
    a=p.parse_args()
    log=(a.race/'startup.log').read_text(errors='replace')
    if log.count('PGO training units '+str(len(TRAIN)))!=1:raise ValueError('No complete training run')
    sys.path.insert(0,str(a.bridge/'pc'))
    import vita_bridge as api
    client=api.Client(a.host,api.load_key(a.bridge/'pairing/pc-key.txt'),timeout=12)
    with reserve_device(a.host):
        api.checked(client.request('KEEP_AWAKE 600'))
        raw=fetch(api,client)
    pieces=split(raw)
    (a.race/'arm-training.bin').write_bytes(raw)
    meta={}
    for key,value in pieces.items():
        (a.work/'objects'/key).write_bytes(value)
        meta[key]=dict(bytes=len(value),sha256=sha256(value).hexdigest())
    (a.race/'training.json').write_text(json.dumps(meta,indent=2)+'\n')
    print(len(meta),'ARM profiling units verified',len(raw),'bytes')

