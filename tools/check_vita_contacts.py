"""Drive the Windows development host into roadside scenery and check submitted poses.

Build vita/devbuild.py --host first. Only two test objects are rebuilt. No test
driver, steering override or diagnostic exit is linked into the Vita package.
"""
import argparse
from audit_track_polygons import TRACK_NAMES
from check_vita_render_pairs import host_build_flags, host_libraries
from pathlib import Path
import subprocess
import os
import re

ROOT = Path(__file__).resolve().parents[1]

DRIVER = r'''
#include "game.hpp"
#include "renderer.hpp"
#include "platform.hpp"
#include <algorithm>
#include <cmath>
namespace nfs4vita {
static void drive_contact(Memory& m,u32 car){
    const unsigned frame=graphics_scene_number();
    if(frame<30||!car||m.ReadU32(0x80110d0c)!=car||m.ReadU32(car+0x390))return;
    const int count=int(m.ReadU32(0x8013dabc)),slice=int16_t(m.ReadU16(car+8));
    const u32 table=m.ReadU32(0x8013dab4),chunks=m.ReadU32(0x8013e79c);
    if(count<10||slice<0||slice>=count||!table||!chunks)return;
    const auto coord=[&](u32 p){return int32_t(m.ReadU32(p))/65536.;};
    const auto segment=[&](int offset){return table+32*((slice+offset+count)%count);};
    const double x=coord(car+0xa0),z=coord(car+0xa8);
    double fx=coord(car+0x108),fz=coord(car+0x110);
    if(fx*fx+fz*fz<.01){fx=coord(car+0x1dc);fz=coord(car+0x1e4);}
    const int speed=std::abs(int32_t(m.ReadU32(car+0x420)))>>16;
    const auto next=segment(speed<12?2:speed<25?3:4);
    double dx=coord(next)-x,dz=coord(next+8)-z;
    // Use normal steering, accelerator and brake inputs. The game alone
    // determines whether a contact occurs and how the object moves.
    double best=46;
    if(frame>570)for(int i=-1;i<9;++i){
        const auto group=m.ReadU32(chunks+112*m.ReadU8(segment(3*i)+28)+0x40);
        if(!group)continue;
        u32 p=group+4;
        for(unsigned j=0;j<m.ReadU16(group);++j,p+=m.ReadU16(p)){
            if(m.ReadU8(p+2)!=5)continue;
            const double ox=coord(p+8)-x,oz=coord(p+16)-z,forward=ox*fx+oz*fz;
            if(forward<0||forward>best||std::abs(fz*ox-fx*oz)>10)continue;
            dx=ox;dz=oz;best=forward;
            if(dx*dx+dz*dz<9){dx=fx;dz=fz;}
        }
    }
    const double angle=std::atan2(fz*dx-fx*dz,fx*dx+fz*dz);
    const int target=26-int(std::min(std::abs(angle)*24,18.));
    if(!m.ReadU8(car+0x442))m.WriteU8(car+0x43e,2);
    m.WriteU8(car+0x43c,speed<target?248:0);
    m.WriteU8(car+0x43d,speed>target+4?192:0);
    m.WriteU32(car+0x44c,u32(int(std::clamp(angle*200,-124.,124.))));
}
}
'''

CAPTURE = r'''
    if(c.RA==0x800a7764||c.RA==0x800a7248||c.RA==0x800a72cc){
        const auto& pose=frame.objects.back();
        log_line("Contact %u %x %u %d,%d,%d %.6f,%.6f,%.6f,%.6f,%.6f,%.6f",
            graphics_scene_number(),c.RA,pose.mesh,pose.origin[0],pose.origin[1],pose.origin[2],
            pose.axes[0],pose.axes[1],pose.axes[2],pose.axes[3],pose.axes[4],pose.axes[5]);
        if(!first_contact)first_contact=graphics_scene_number();
    }
'''

def replace(source, token, replacement):
    if source.count(token)!=1:
        raise ValueError('Test hook changed '+token)
    return source.replace(token,replacement)

def build(out, clang):
    gen, host, test = out/'generated', out/'host', out/'contact'
    test.mkdir(exist_ok=True)
    hook='void nfs4_Physics_RampCarControlValues__FP8Car_tObj(Cpu& c, Memory& m) {'
    source, = [src for src in gen.glob('nfs4_*.cpp') if hook in src.read_text()]
    physics=DRIVER+replace(source.read_text(),hook,hook+'\n    drive_contact(m,c.A0);')
    scene='#include "renderer.hpp"\n#include <cstdlib>\nstatic unsigned first_contact=0;\n'
    scene+=(ROOT/'vita/race_scene.cpp').read_text()
    key='    c.V0=m.ReadU8(definition+3);'
    scene=replace(scene,key,CAPTURE+key)
    direct='#define NFS4_DIRECT_DRAWS' in (gen/'game.hpp').read_text()
    key='        draw_race_scene(view,m,cameras[view]);' if direct else '        draw_race_scene(view,m,frame);'
    scene=replace(scene,key,key+'''
        if(first_contact&&graphics_scene_number()>first_contact+90)std::exit(0);
        if(graphics_scene_number()>5000)std::exit(4);''')
    flags=['-std=gnu++17','-O2','-fwrapv','-fno-strict-aliasing','-fno-exceptions','-fno-rtti',
           '-DNFS4_PROJECTED_PRECISION','-DNFS4_HOST_NATIVE_SCENE','-I'+str(ROOT/'vita'),'-I'+str(gen)]
    if direct:flags.append('-DNFS4_DIRECT_DRAWS')
    flags.extend(host_build_flags(out))
    objects={obj.stem:obj for obj in host.glob('*.o')}
    for name,text in [(source.stem,physics),('race_scene',scene)]:
        unit=test/(name+'.cpp')
        objects[name]=test/(name+'.o')
        unit.write_text(text)
        subprocess.run([clang,*flags,'-c',unit,'-o',objects[name]],check=True)
    exe=test/'contact.exe'
    subprocess.run([clang,*objects.values(),*host_libraries(host),'-o',exe],check=True)
    return exe

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output',type=Path)
    parser.add_argument('clang',type=Path)
    parser.add_argument('image',type=Path)
    parser.add_argument('--tracks',nargs='+',type=int, choices=TRACK_NAMES,default=[2])
    parser.add_argument('--night',action='store_true')
    args=parser.parse_args()
    exe=build(args.output.resolve(),args.clang.resolve())
    for track in args.tracks:
        env=dict(os.environ,NFS4_TRACE_NATIVE_SCENE='1',NFS4_TRACE_START='1',
                 NFS4_TRACE_TRACK=str(track),NFS4_TRACE_NIGHT=str(int(args.night)),
                 NFS4_TRACE_WEATHER='0',NFS4_BOOT_TRACE_SECONDS='240')
        env.pop('NFS4_TRACE_FRAME',None)
        log=exe.parent/f'contact-{track:02}-{int(args.night)}.log'
        with log.open('w') as stream:
            subprocess.run([exe,args.image.resolve()],cwd=exe.parent,env=env,stdout=stream,
                           stderr=subprocess.STDOUT,check=True,timeout=270)
        states=re.findall(r'^Contact (\d+) (\w+) (\d+) (\S+) (\S+)',log.read_text(),re.M)
        groups={(site,mesh) for _,site,mesh,_,_ in states}
        for group in groups:
            samples=[s for s in states if s[1:3]==group]
            variation=[len({s[i] for s in samples}) for i in (0,3,4)]
            if min(variation)>20:
                print(f'Track {track}, mesh {group[1]}, distinct frames, positions and orientations {variation}',flush=True)
                break
        else:
            raise RuntimeError(f'No sustained animated contact in {log}')

if __name__=='__main__':
    main()
