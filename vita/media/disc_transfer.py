"""Build and drive the title-scoped, resumable disc receiver via the registered developer title."""
import argparse
import hashlib
import secrets
import socket
import struct
import subprocess
import time
from pathlib import Path

ROOT=Path(__file__).resolve().parents[2]
OUT=ROOT/'build/vita/media'
PORT=43819
DIGEST='f0436c8dc7cf13d73974d75c2cc20bc35543726a5ca5bf51f88f961f6a28fe5d'
SIZE=733165440

def build(bridge,host):
    OUT.mkdir(parents=True,exist_ok=True)
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as link:
        link.connect((host,PORT));pc=link.getsockname()[0]
    keyfile=OUT/'session.key'
    if not keyfile.exists():keyfile.write_bytes(secrets.token_bytes(32))
    secret=keyfile.read_bytes()
    arr=lambda data:','.join(str(b) for b in data)
    (OUT/'media_config.h').write_text(f'static const char transfer_host[]="{pc}";\n'
        f'static const unsigned disc_port={PORT},disc_length={SIZE};\n'
        f'static const unsigned char transfer_key[32]={{{arr(secret)}}},disc_digest[32]={{{arr(bytes.fromhex(DIGEST))}}};\n')
    sdk=bridge/'work/vitasdk/bin';sha=bridge/'work/vita-toolchain/src'
    def run(tool,*args):subprocess.run([str(sdk/(tool+'.exe')),*map(str,args)],check=True)
    run('arm-vita-eabi-gcc','-O2','-ffunction-sections','-fdata-sections','-I'+str(OUT),'-I'+str(sha),'-I'+str(sha/'utils'),
        Path(__file__).with_name('receive.c'),sha/'utils/sha256.c','-Wl,-q,--gc-sections','-lSceNet_stub','-lSceNetCtl_stub','-lSceSysmodule_stub','-lSceLibKernel_stub','-o',OUT/'receiver.elf')
    run('vita-elf-create','-s',OUT/'receiver.elf',OUT/'receiver.velf')
    run('vita-make-fself','-s','-c',OUT/'receiver.velf',OUT/'receiver.bin')
    print('Built one-disc receiver for',pc,flush=True)

def exact(sock,n):
    b=b''
    while len(b)<n:
        chunk=sock.recv(n-len(b))
        if not chunk:raise EOFError('receiver disconnected')
        b+=chunk
    return b

def send(host,image,listen=False):
    if image.stat().st_size!=SIZE:raise ValueError('Unexpected length for SLUS_008.26')
    with image.open('rb') as f:
        if hashlib.file_digest(f,'sha256').hexdigest()!=DIGEST:raise ValueError('Unexpected disc SHA256')
    key=(OUT/'session.key').read_bytes()
    server=None
    if listen:
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as route:
            route.connect((host,PORT));addr=route.getsockname()[0]
        server=socket.socket();server.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
        server.bind((addr,PORT));server.listen(1);server.settimeout(30)
        print('Listening for the registered game on the local Wi-Fi interface',flush=True)
    for attempt in range(15):
        try:
            sock,peer=server.accept() if server else (socket.create_connection((host,PORT),15),(host,PORT))
            with sock,image.open('rb') as f:
                if peer[0]!=host:continue
                sock.settimeout(15)
                if server and not secrets.compare_digest(exact(sock,32),key):continue
                sock.settimeout(360)
                sock.sendall(key)
                pos=struct.unpack('!I',exact(sock,4))[0]
                if pos>SIZE:raise ValueError('Vita has a different existing image')
                print(f'Resuming from {pos}/{SIZE}',flush=True);f.seek(pos)
                reported=pos
                while data:=f.read(256*1024):
                    sock.sendall(data);pos+=len(data)
                    if pos-reported>=16*1024*1024:
                        print(f'{pos}/{SIZE}',flush=True);reported=pos
                if exact(sock,2)!=b'OK':raise ValueError('Vita did not confirm the disc digest')
                print('Verified on Vita:',DIGEST,flush=True);return
        except (TimeoutError,ConnectionError,EOFError,OSError) as err:
            print(f'Connection attempt {attempt+1}: {err}',flush=True);time.sleep(2)
    raise OSError('Vita disc transfer did not complete')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['build','send','serve']);p.add_argument('host')
    p.add_argument('--bridge',type=Path,default=ROOT.parent/'vita-agent-bridge')
    p.add_argument('--image',type=Path,default=ROOT/'disc/Need for Speed - High Stakes (USA).bin')
    args=p.parse_args()
    if args.action=='build':build(args.bridge,args.host)
    else:send(args.host,args.image,args.action=='serve')
