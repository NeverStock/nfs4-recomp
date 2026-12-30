"""Verify the optimized halo matrices against the original instructions in the same host."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from check_vita_render_pairs import fixed_clock_host

AUDIT = r'''
#include <cstdio>
namespace nfs4vita {
static unsigned paths[3],hits[3];
static void record_basis(Cpu& c,Memory& m,unsigned id,bool fast){
    static FILE* out=std::fopen("basis.bin","wb");
    auto word=[&](u32 x){std::fwrite(&x,4,1,out);};
    word(id);word(graphics_scene_number());word(poll_countdown);
    std::fwrite(&c,sizeof(c),1,out);
    word(projection_tags::regs.general);word(projection_tags::regs.special);
    for(unsigned a=c.SP+0x50;a<c.SP+0xac;a+=4){
        word(m.ReadU32(a));word(projection_tags::word(a));
    }
    for(unsigned r:{9,10,11,25,26,27}){
        word(Gte_Read(r));word(projection_tags::coprocessor_precise(r));
    }
    word(Gte_ReadControl(31));
    ++paths[id];hits[id]+=fast;
    if((paths[id]&255)==0)std::printf("Basis %u %u %u\n",id,paths[id],hits[id]);
}
}
'''


def instrument(build, enabled):
    code=(build/'generated/nfs4_040.cpp').read_text()
    pos=code.index('namespace nfs4vita {')
    code=code[:pos]+AUDIT+code[pos:]
    # Replay the original angular division too. The trace includes every
    # register, tag and matrix at the first use of the new rotation.
    angle='        halo_angle(c, m);'
    if code.count(angle)!=1:
        raise ValueError('Unexpected halo angle count')
    if not enabled:
        code=code.replace(angle,'        nfs4_fixedatan(c, m);')
    start='        if(!geometry::flare_basis('
    if code.count(start)!=3:
        raise ValueError('Unexpected halo matrix count')
    for i in range(3):
        a=code.index(start)
        b=code.index('){\n',a)
        z=code.index('\n        }\n',b)
        call=code[a+len('        if(!'):b]
        code=(code[:a]+'        {\n        const bool fast='+('' if enabled else 'false && ')+call+
              ';\n        if(!fast)'+code[b+1:z]+'\n        }\n'+
              f'        record_basis(c,m,{i},fast);'+code[z:])
    return code


def run(args, directory, enabled):
    build=args.build.resolve()
    fixed_clock_host(build,directory/'host',args.compiler,
                     overrides=[('nfs4_040',instrument(build,enabled))])
    env={k:v for k,v in os.environ.items() if not k.startswith('NFS4_')}
    env.update(NFS4_TRACE_START='1',NFS4_TRACE_FULL_RACE='1',NFS4_TRACE_NATIVE_SCENE='1',
               NFS4_TRACE_GLES='1',NFS4_TRACE_TRACK='0',NFS4_TRACE_NIGHT='1',NFS4_TRACE_WEATHER='1',
               NFS4_TRACE_FRAME=str(directory/'scene'),NFS4_TRACE_STOP_AFTER_CAPTURE='1',
               NFS4_TRACE_SCENE=','.join(map(str,args.frames)))
    result=subprocess.run([directory/'host/nfs4-host.exe',args.disc.resolve()],env=env,cwd=directory,
                          stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=1000)
    log=result.stdout.decode(errors='replace')
    if result.returncode or 'Host capture complete' not in log:
        raise RuntimeError(log[-600:])
    counts=[[0,0] for _ in range(3)]
    for line in log.splitlines():
        if line.startswith('Basis '):
            i,n,f=map(int,line.split()[1:])
            counts[i]=[n,f]
    if sum(n for n,f in counts)<256 or (enabled and not any(f for n,f in counts)):
        raise ValueError(f'No coverage {counts}')
    return counts


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build',type=Path)
    parser.add_argument('disc',type=Path)
    parser.add_argument('--compiler',default='clang++')
    parser.add_argument('--frames',nargs='+',type=int,default=[140,365,780,1080,1600,2100,3200])
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    with TemporaryDirectory(prefix='nfs4-halo-') as temp:
        root=Path(temp)
        with ThreadPoolExecutor(2) as pool:
            runs=[pool.submit(run,args,root/name,fast) for name,fast in [('base',False),('new',True)]]
            base,fast=[job.result() for job in runs]
        if [n for n,f in base]!=[n for n,f in fast]:
            raise ValueError('Different matrix counts')
        checks={}
        for file in ['basis.bin',*(f'scene-{i}.ppm' for i in args.frames)]:
            digest=hashlib.sha256()
            size=0
            with (root/'base'/file).open('rb') as a,(root/'new'/file).open('rb') as b:
                while True:
                    x,y=a.read(1<<20),b.read(1<<20)
                    if x!=y:
                        raise ValueError(f'{file} mismatch in block starting at {size}')
                    if not x:
                        break
                    digest.update(x)
                    size+=len(x)
            if not size:
                raise ValueError('Empty trace')
            checks[file]=dict(bytes=size,sha256=digest.hexdigest())
        args.output.write_text(json.dumps(dict(samples_and_hits_at_least=fast,matched=checks),indent=2)+'\n')
        print('Matched halo matrices and frames',fast)


if __name__=='__main__':
    main()
