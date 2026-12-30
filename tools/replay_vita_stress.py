"""Record a deterministic driving trace and check it on a second GLES host."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

from check_vita_render_pairs import fixed_clock_host, NATIVE

sys.path.insert(0, str(NATIVE/'media'))
from bench_full_races import CASES, require, verify_direct


# Store inputs per simulation tick, not per displayed frame. Validate the state
# before applying a control. Never restore a car position to hide divergence.
INJECT = r'''
    struct Sample {
        u32 frame, count, state[16][10], controls[4];
    };
    static_assert(sizeof(Sample)==664);
    static const bool replay=std::getenv("NFS4_REPLAY_TRACE")!=nullptr;
    static FILE* trace=std::fopen("drive.bin",replay?"rb":"wb");
    if(!trace)unavailable("Drive trace open");
    Sample sample{};
    sample.frame=frame;
    sample.count=m.ReadU32(0x8013dae8);
    if(sample.count>16||!sample.count)unavailable("Drive trace cars",frame);
    constexpr unsigned offsets[]={8,0xa0,0xa4,0xa8,0x108,0x10c,0x110,0x114,0x118,0x420};
    for(unsigned j=0;j<sample.count;++j){
        const u32 obj=m.ReadU32(0x80110ca0+4*j);
        if(!obj||!m.mapped_span(obj,0x424,false))unavailable("Drive trace object",frame);
        for(unsigned k=0;k<10;++k)sample.state[j][k]=m.ReadU32(obj+offsets[k]);
    }
    if(replay){
        Sample expected;
        if(std::fread(&expected,sizeof(expected),1,trace)!=1||
           std::memcmp(&expected,&sample,sizeof(sample)-sizeof(sample.controls)))
            unavailable("Drive trace diverged",frame);
        m.WriteU8(car+0x43c,u8(expected.controls[0]));
        m.WriteU8(car+0x43d,u8(expected.controls[1]));
        m.WriteU8(car+0x43e,u8(expected.controls[2]));
        m.WriteU32(car+0x44c,expected.controls[3]);
        if(std::fgetc(trace)==EOF)log_line("Drive trace consumed at %u",frame);
        else std::fseek(trace,-1,SEEK_CUR);
        return;
    }
    struct Recorder {
        Memory& memory;
        Sample& record;
        u32 player;
        ~Recorder(){
            auto x=record.controls;
            x[0]=memory.ReadU8(player+0x43c);x[1]=memory.ReadU8(player+0x43d);
            x[2]=memory.ReadU8(player+0x43e);x[3]=memory.ReadU32(player+0x44c);
            if(std::fwrite(&record,sizeof(record),1,trace)!=1)unavailable("Drive trace write",record.frame);
        }
    } recorder{m,sample,car};
'''


def instrument(folder, rivals=False):
    src = (folder/'pad.cpp').read_text()
    if rivals:
        from vita_rival_grid import with_opponents
        src = with_opponents(src)
    marker = '    const int speed=int(std::abs(int64_t(int32_t(m.ReadU32(car+0x420))))>>16);'
    require(src.count(marker)==1, 'Driver changed')
    return [('pad', src.replace(marker, INJECT+marker))]


def race_results(name, log):
    finishes = re.findall(r'Full race finish scene (\d+) laps 2/2 state 2', log)
    results = [(int(x),int(y)) for x,y in re.findall(r'Full race results scene (\d+) frames (\d+)', log)]
    require(len(finishes)==1 and len(results)==2 and int(finishes[0])<results[0][0]
            and results==[(results[0][0],1),(results[0][0]+59,60)], name+' incomplete race')
    return dict(finish=int(finishes[0]), results=results[0][0], last=results[-1][0])


def run(slot, hosts, args):
    name, weather, night, _ = CASES[slot]
    work = args.output/f'track-{slot:02}'
    work.mkdir(parents=True, exist_ok=True)
    frames = list(range(args.first, args.last, args.step))+[args.last]
    env = dict(os.environ, NFS4_TRACE_START='1', NFS4_TRACE_NATIVE_SCENE='1', NFS4_TRACE_GLES='1',
               NFS4_TRACE_TRACK=str(slot), NFS4_TRACE_NIGHT=str(night), NFS4_TRACE_WEATHER=str(weather),
               NFS4_TRACE_FULL_RACE='1', NFS4_TRACE_STOP_AFTER_CAPTURE='1', NFS4_BOOT_TRACE_SECONDS='1200',
               NFS4_TRACE_SCENE=','.join(map(str,frames)))
    env.pop('NFS4_REPLAY_TRACE', None)
    if args.finish:
        env.pop('NFS4_TRACE_STOP_AFTER_CAPTURE')
    recorded, checkpoints = {}, []
    for i, host in enumerate(hosts):
        mode='play' if i else 'record'
        if i:
            env['NFS4_REPLAY_TRACE']='1'
        env['NFS4_TRACE_FRAME']=str(work/mode)
        journal=work/(mode+'.log')
        with journal.open('w') as stream:
            result=subprocess.run([host,args.disc.resolve()],cwd=work,env=env,stdout=stream,
                                  stderr=subprocess.STDOUT,timeout=1200)
        log=journal.read_text(errors='replace')
        require(not result.returncode and 'Stopped at ' not in log, name+' '+mode+' '+log[-400:])
        if args.finish:
            checkpoints.append(race_results(name, log))
            require(checkpoints[0]==checkpoints[-1],name+' race timing changed')
        else:
            require('Host capture complete' in log,name+' missing final capture')
        require(f'Race weather {weather} night {night}' in log and
                re.search(fr'Native race scene loaded zTr{slot:02}[NSW]?\.grp',log,re.I), name+' setup')
        verify_direct(log)
        if i:
            require(log.count('Drive trace consumed at ')==1,name+' incomplete replay')
        for f in frames:
            path=work/f'{mode}-{f}.ppm'
            require(f'Host capture at frame {f}' in log and path.stat().st_size==960*544*3+15, name+' capture')
            digest=sha256(path.read_bytes()).hexdigest()
            if i:
                require(recorded[f]==digest,f'{name} mismatch at frame {f}')
            else:
                recorded[f]=digest
        require(len(set(recorded.values()))>1, name+' static scene')
    tape=(work/'drive.bin').read_bytes()
    require(len(tape)>664*30 and not len(tape)%664,name+' invalid tape')
    print(name, len(tape)//664, 'matched ticks,',len(frames),'identical images',flush=True)
    return dict(track=name,slot=slot,weather=weather,night=night,ticks=len(tape)//664,
                trace_sha256=sha256(tape).hexdigest(),frames=recorded,
                race=checkpoints[0] if checkpoints else None)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build',type=Path)
    parser.add_argument('disc',type=Path)
    parser.add_argument('--reference',type=Path)
    parser.add_argument('--reference-native',type=Path)
    parser.add_argument('--compiler',default='clang++')
    parser.add_argument('--tracks',type=int,nargs='+',choices=CASES,default=[0,7])
    parser.add_argument('--first',type=int,default=4500)
    parser.add_argument('--last',type=int,default=5200)
    parser.add_argument('--opponents',action='store_true',help='Use three AI rivals for both hosts')
    parser.add_argument('--finish',action='store_true',help='Continue both runs to 60 results frames')
    parser.add_argument('--step',type=int,default=100)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    args.output=args.output.resolve()
    require(30<args.first<args.last and args.step>0 and len(set(args.tracks))==len(args.tracks),'Invalid replay')
    with TemporaryDirectory(prefix='nfs4-replay-') as temp:
        first=Path(temp)/'reference'
        second=Path(temp)/'candidate'
        fixed_clock_host(args.build.resolve(),second,args.compiler,overrides=instrument(NATIVE,args.opponents))
        if args.reference:
            fixed_clock_host(args.reference.resolve(),first,args.compiler,
                             overrides=instrument(args.reference_native or NATIVE,args.opponents),
                             previous_sources=args.reference_native)
        else:
            first=second
        hosts=[x/'nfs4-host.exe' for x in (first,second)]
        with ThreadPoolExecutor(2) as pool:
            checks=list(pool.map(lambda slot:run(slot,hosts,args),args.tracks))
        summary=dict(opponents=args.opponents,hosts=[sha256(x.read_bytes()).hexdigest() for x in hosts],checks=checks)
        (args.output/'replay.json').write_text(json.dumps(summary,indent=2)+'\n')


if __name__=='__main__':
    main()
