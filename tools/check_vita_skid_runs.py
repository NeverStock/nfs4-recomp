"""Compare tyre-strip exits, submitted geometry and pixels using two temporary hosts."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from check_vita_render_pairs import NATIVE, fixed_clock_host

STRIPS = r'''
#include <cstdio>
#include "precision.hpp"
namespace nfs4vita {
static unsigned batched=0, segments=0;
static void observe_strip(Cpu& c,Memory& m,int corner){
    static FILE* log=std::fopen("exit.bin","wb");
    auto word=[&](u32 x){std::fwrite(&x,4,1,log);};
    word(graphics_scene_number());word(poll_countdown);word(corner);
    std::fwrite(&c,sizeof(c),1,log);
    word(projection_tags::regs.general);word(projection_tags::regs.special);
    for(unsigned i=0;i<64;++i){
        word(m.ReadU32(0x1f800000+4*i));
        word(projection_tags::word(0x1f800000+4*i));
    }
    for(int r:{0,1,7,8,9,10,11,12,13,14,15,16,17,18,19,24,25,26,27})word(Gte_Read(r));
    word(Gte_ReadControl(31));
    for(int i=0;i<3;++i){
        const auto& p=PgxpGte::screen(i);
        std::fwrite(&p.X,sizeof(float),5,log);
        word(p.DepthOwner);word(p.SurfaceDecal);word(p.Value);word(p.ProjectedWord);
        word(p.Flags);word(p.Count);word(p.Transform);
    }
    static unsigned samples=0;
    if(++samples%256==0)std::printf("Skid audit %u %u %u\n",samples,segments,batched);
}
}
'''
DRAWS = r'''
static void trace_geometry(const Vertex* pts,int count,const Style& s,u32 id,bool sprite){
    // Exclude structure padding and addresses from the trace.
    if(Display_RaceActive){
        static FILE* log=std::fopen("geometry.bin","wb");
        u32 meta[]={graphics_scene_number(),u32(count),id,sprite,s.page,s.clut,
                    s.tex,s.raw,s.semi,s.set,s.check,s.horizon,u32(s.anchor)};
        std::fwrite(meta,sizeof(meta),1,log);
        for(int i=0;i<count;++i)std::fwrite(pts+i,offsetof(Vertex,decal)+1,1,log);
    }
}
'''


def replace(text, pattern, replacement):
    if text.count(pattern) != 1:
        raise ValueError('Changed test site: '+pattern)
    return text.replace(pattern, replacement)


def instrument_draws(source):
    # Both producer paths must write to the same stream in actual draw order.
    code = '#include <cstdio>\n#include <cstddef>\n' + source.read_text()
    anchor = 'void submit(const Draw& d){'
    code = replace(code, anchor, DRAWS + anchor)
    submit = '    if(!graphics_draw(pts,d.count,s,d.identity,d.sprite))'
    code = replace(code, submit, '    trace_geometry(pts,d.count,s,d.identity,d.sprite);\n' + submit)
    if 'void submit_tyre(' in code:
        # Include fully clipped segments in the logical stream when comparing
        # against an older host. Keep the actual reject active for pixel checks.
        reject = '    if(!hud_view&&Display_RaceActive&&outside_ground(q.point,s))return;\n'
        code = replace(code, reject, '')
        tyre = '    if(!graphics_draw(pts,4,s,0,false))'
        code = replace(code, tyre, '    trace_geometry(pts,4,s,0,false);\n' + reject + tyre)
    return code


def run(args, build, draw, work):
    code = (build/'generated/nfs4_039.cpp').read_text()
    pos = code.index('namespace nfs4vita {')
    code = code[:pos]+STRIPS+code[pos:]
    for label in ('L800C9ED4: ;','L800CA350: ;'):
        code = replace(code,label,label+'\n        observe_strip(c,m,corner);')
    call = 'int visible=project_skid_quad(c,m,corner,worldScale,skidStart,tyre);'
    code = replace(code,call,'unsigned before=c.T7; '+call+
                   ' batched+=c.T7-before;segments+=1+c.T7-before;')
    renderer = instrument_draws(draw)
    overrides=[('nfs4_039',code),('direct_draw',renderer)]
    if (args.ready or args.no_preview) and build==args.candidate.resolve():
        # Test-only scheduling. Exercise full prepared strips even on a host
        # that processes a strip before the background thread wakes up.
        cpp=(build/'generated/geometry.cpp').read_text()
        track=(NATIVE/'track_projection.hpp').read_text()
        preview=(NATIVE/'road_list_preview.hpp').read_text()
        if args.no_preview:
            # Force the consumer to compute every pair from live RAM.
            entry='void preview_skid_strip(Memory& m,const Cpu& c,RoadTransform pose){'
            preview=replace(preview,entry,entry+'return;')
        else:
            preview=replace(preview,'void preview_skid_strip(', 'static void run_skid_preview();\nvoid preview_skid_strip(')
            preview=replace(preview,'    signal_list_worker();\n}\nstatic void run_skid_preview()',
                            '    run_skid_preview();\n}\nstatic void run_skid_preview()')
        track=replace(track,'#include "road_list_preview.hpp"',preview)
        overrides.append(('geometry',replace(cpp,'#include "track_projection.hpp"',track)))
    fixed_clock_host(build, work/'host', args.compiler, overrides=overrides,
                     previous_sources=args.reference_native if build==args.reference.resolve() else None)
    env = {k:v for k,v in os.environ.items() if not k.startswith('NFS4_')}
    env.update(NFS4_TRACE_START='1',NFS4_TRACE_FULL_RACE='1',NFS4_TRACE_NATIVE_SCENE='1',
               NFS4_TRACE_GLES='1',NFS4_TRACE_TRACK='7',NFS4_TRACE_NIGHT='1',NFS4_TRACE_WEATHER='0',
               NFS4_TRACE_FRAME=str(work/'scene'),NFS4_TRACE_STOP_AFTER_CAPTURE='1',
               NFS4_TRACE_SCENE=','.join(map(str,args.frames)))
    with (work/'test.log').open('w') as out:
        result=subprocess.run([work/'host/nfs4-host.exe',args.disc.resolve()],env=env,cwd=work,
                              stdout=out,stderr=subprocess.STDOUT,timeout=1000)
    log=(work/'test.log').read_text(errors='replace')
    if result.returncode or 'Host capture complete' not in log:
        raise RuntimeError(log[-600:])
    counts=[line for line in log.splitlines() if line.startswith('Skid audit ')]
    if not counts:
        raise RuntimeError('No measured strips')
    samples,segments,batched=map(int,counts[-1].split()[2:])
    stats=dict(build=build.name,strip_exits_at_least=samples,segments_at_least=segments,
               batched_at_least=batched)
    print(stats,flush=True)
    return stats


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reference',type=Path)
    parser.add_argument('candidate',type=Path)
    parser.add_argument('disc',type=Path)
    parser.add_argument('--reference-draw',type=Path,required=True)
    parser.add_argument('--reference-native',type=Path,help='Archived native headers and sources for the reference host')
    parser.add_argument('--frames',nargs='+',type=int,default=[500,1080,2100,3800,4200,4600,4800])
    timing=parser.add_mutually_exclusive_group()
    timing.add_argument('--no-preview',action='store_true',help='withhold all worker projections in the temporary host')
    timing.add_argument('--ready',action='store_true',help='prepare each candidate strip synchronously in the temporary host')
    parser.add_argument('--compiler',default='clang++')
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    if len(args.frames)<2 or args.frames!=sorted(set(args.frames)):
        parser.error('At least two increasing scene numbers required')
    with TemporaryDirectory(prefix='nfs4-strips-') as temp:
        root=Path(temp)
        with ThreadPoolExecutor(2) as pool:
            futures=[pool.submit(run,args,build.resolve(),draw,root/name)
                     for build,draw,name in [(args.reference,args.reference_draw,'base'),
                                            (args.candidate,NATIVE/'direct_draw.cpp','new')]]
            reference,candidate=[f.result() for f in futures]
        checks={}
        for name in ['exit.bin','geometry.bin',*(f'scene-{i}.ppm' for i in args.frames)]:
            digest=hashlib.sha256()
            with (root/'base'/name).open('rb') as a,(root/'new'/name).open('rb') as b:
                while True:
                    offset=a.tell()
                    x,y=a.read(65536),b.read(65536)
                    if x!=y:
                        pos=next((k for k,(i,j) in enumerate(zip(x,y)) if i!=j),min(len(x),len(y)))
                        raise ValueError(f'{name} differs at {offset+pos}')
                    if not x:
                        break
                    digest.update(x)
                if not offset:
                    raise ValueError('Empty comparison')
                checks[name]=dict(bytes=offset,sha256=digest.hexdigest())
        if (args.ready or args.no_preview) and candidate['batched_at_least']*3<candidate['segments_at_least']:
            raise ValueError('Insufficient full-strip coverage')
        if not candidate['batched_at_least']:
            raise ValueError('No batched segments exercised')
        args.output.write_text(json.dumps(dict(reference=reference,candidate=candidate,matched=checks),
                                          indent=2)+'\n', encoding='utf8')
        print('Identical strip states, submitted race geometry and captures')


if __name__=='__main__':
    main()
