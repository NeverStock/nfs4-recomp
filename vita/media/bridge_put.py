"""Stage a file of this development title with the bridge's checked, resumable upload."""
from pathlib import Path
import argparse
from contextlib import closing
import hashlib
import sys
import time

class UploadRejected(RuntimeError):
    def __init__(self,error,code):
        super().__init__(f"Bridge reported {error} ({code})")
        self.error,self.code=error,code

def put(client,api,local,remote,expected,*,heartbeat=None):
    if not remote.startswith(('ux0:app/NFSH00004/','ux0:data/nfs4hs/')) or '..' in remote.split('/'):
        raise ValueError('Expected an NFS High Stakes destination')
    data=local.read_bytes()
    if len(data)>16*1024*1024:raise ValueError('Bridge file limit exceeded')
    digest=hashlib.sha256(data).hexdigest()
    encoded=api.remote_path(remote)
    for attempt in range(30):
        try:
            current=client.request('FILE_HASH '+encoded)
            if current.get('sha256')==digest:
                print('Verified',remote,digest,flush=True);return
            if current.get('ok') and current.get('sha256')!=expected:
                raise ValueError('Refusing to replace a different existing file')
            status=api.checked(client.request('UPLOAD_STATUS'))
            if status.get('active'):
                if status['path']!=remote or status['total']!=len(data):raise ValueError('Bridge is handling another file')
                token=status['token'];offset=status['received']
            else:
                begin=api.checked(client.request(f'UPLOAD_BEGIN {encoded} {expected} {digest} {len(data)}'))
                token=begin['token'];offset=0
            if offset<0 or offset>len(data):raise ValueError('Invalid bridge offset')
            print('Sending',remote,offset,'/',len(data),flush=True)
            # End the series before calling the lease callback. The bridge
            # prepares the next connection while sending the current chunk.
            # Do not interleave another request into an open series.
            batch=128*1024 if heartbeat else max(1,len(data))
            for start in range(offset,len(data),batch):
                if heartbeat:heartbeat()
                positions=range(start,min(start+batch,len(data)),1024)
                commands=(f'UPLOAD_CHUNK {token} {pos} {data[pos:pos+1024].hex()}' for pos in positions)
                with closing(client.request_series(commands)) as replies:
                    for pos,reply in zip(positions,replies,strict=True):
                        res=api.checked(reply)
                        if res['received']!=min(pos+1024,len(data)):raise ValueError('Bridge position mismatch')
            res=api.checked(client.request('UPLOAD_COMMIT '+token))
            if res.get('sha256')!=digest:raise ValueError('Bridge digest mismatch')
            print('Verified',remote,digest,flush=True);return
        except (api.BridgeError,OSError,TimeoutError) as exc:
            if isinstance(exc,api.BridgeError) and str(exc).startswith('{'):
                import json
                err=json.loads(str(exc))
                raise UploadRejected(err.get('error'),err.get('code')) from None
            print('Transport interrupted, checking committed file and upload position',flush=True);time.sleep(2)
    raise RuntimeError('Bridge transfer could not finish')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('host');p.add_argument('local',type=Path);p.add_argument('remote')
    p.add_argument('--expected',default='missing')
    p.add_argument('--bridge',type=Path,default=Path(__file__).resolve().parents[3]/'vita-agent-bridge')
    a=p.parse_args()
    sys.path.insert(0,str(a.bridge/'pc'))
    import vita_bridge as api
    put(api.Client(a.host,api.load_key(a.bridge/'pairing/pc-key.txt')),api,a.local,a.remote,a.expected)
