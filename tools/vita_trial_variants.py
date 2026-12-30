"""Generate isolated experimental units. Unrelated build units remain unchanged."""
from pathlib import Path
import shutil

HERE=Path(__file__).resolve().parent


def edit(path,*pairs):
    code=path.read_text()
    for anchor,value in pairs:
        if code.count(anchor)!=1:raise ValueError((path,anchor,code.count(anchor)))
        code=code.replace(anchor,value)
    path.write_bytes(code.encode())


def apply(src,gen):
    (src/'trials.hpp').write_text('''#pragma once
namespace nfs4vita::trial {
inline unsigned mode=0,hits=0,waits=0,errors=0;
}
''')
    shutil.copy2(HERE/'vita_trial_projection.hpp',src/'trial_projection.hpp')
    units=['race_scene','world','renderer_gxm','car_list','pad','dispatch','disc','gxm/mesh','nfs4_033']
    for name in units+['renderer']:
        path=(gen if name.startswith('nfs4_') else src)/(name+'.cpp')
        path.write_bytes(b'#include "trials.hpp"\n'+path.read_bytes())
    key='                unsigned value=0;'
    host='    const char* value=std::getenv("NFS4_TRACE_TRACK");'
    key2='            log_line("Full race results scene %u frames %u",scene,result_frames);'
    edit(src/'pad.cpp',
         (key,key+'''
                if(std::sscanf(option,"trial=%u",&value)==1&&value<=8)trial::mode=value;'''),
         (host,host+'''
    if(const char* v=std::getenv("NFS4_TRIAL"))trial::mode=unsigned(std::atoi(v));'''),
         (key2,key2+'''
            log_line("Vita trial %u hits %u waits %u errors %u",trial::mode,trial::hits,trial::waits,trial::errors);'''))
    # A single presentation thread owns these slots. A frame is retired
    # before any of its mutable resources can be used by the next view.
    key='    const int id=frame.view;'
    edit(src/'race_scene.cpp',('#include "race_scene.hpp"','#include "race_scene.hpp"\n#include "trial_projection.hpp"'),
         (key,'    trial::submit(frame);\n'+key),
         ('void reset_race_scene_frame(){','void reset_race_scene_frame(){\n    trial::join();'))
    key='    void draw(SceneMemory& m,const RaceSceneFrame& frame,int width,int height,unsigned scene,'
    edit(src/'race_scene_render.hpp',
         ('#include "race_scene.hpp"','#include "race_scene.hpp"\n#include "trial_projection.hpp"'),
         ('size_t effects,Begin begin,unsigned material_triangles=0){',
          'size_t effects,Begin begin,unsigned material_triangles=0){\n        auto* precomputed=trial::acquire(frame,width,height);'),
         ('const auto basis=scene_geometry::clip_basis(object.transform,projection);',
          '''const auto basis=precomputed&&!precomputed->cars?
                precomputed->entries[&object-frame.objects.data()].output:scene_geometry::clip_basis(object.transform,projection);
            if(precomputed&&!precomputed->cars&&trial::hits<20000&&basis!=scene_geometry::clip_basis(object.transform,projection))
                unavailable("Trial scenery projection mismatch");'''),
         ('const auto basis=car_basis(*car.car);',
          '''const auto basis=precomputed&&precomputed->cars?
                precomputed->entries[car.car-frame.cars.data()].output:car_basis(*car.car);
            if(precomputed&&precomputed->cars&&trial::hits<20000&&basis!=car_basis(*car.car))
                unavailable("Trial car projection mismatch");'''))
    simulation(src,gen)
    # Keep current sectors in the cache before scheduling speculative IO.
    # The main thread still owns delivery and exact sector timing.
    key='    const auto first=lba&~(block_sectors-1);'
    key2='        hint_stream(lba);\n        if(ahead->get(lba,0,sector_size,data))return true;'
    edit(src/'disc.cpp',(key,key+'''
    if(trial::mode==5){
        ahead->request(first);
        if((lba-first)>=8)ahead->request(first+block_sectors);
        return;
    }'''),(key2,'''        if(trial::mode==5){
            if(ahead->get(lba,0,sector_size,data)){
                ++trial::hits;
                if((lba&(block_sectors-1))==8)hint_stream(lba);
                return true;
            }
            ++trial::waits;
            hint_stream(lba);
            // A late worker may still be reading the requested block.
            // Bound retries and retain synchronous recovery on IO error.
            for(unsigned i=0;i<64;++i){
#ifdef __vita__
                sceKernelDelayThread(60);
#else
                std::this_thread::yield();
#endif
                if(ahead->get(lba,0,sector_size,data)){++trial::hits;return true;}
            }
            ++trial::errors;
        }else{
            hint_stream(lba);
            if(ahead->get(lba,0,sector_size,data))return true;
        }'''))
    # A compact 240-bit membership set replaces repeated linear dependency
    # searches. Preserve the input order for validation on the game thread.
    f=src/'car_list.cpp'
    original=f.read_text()
    block=original[original.index('            auto read_end='):original.index('            value=input.words[k].bits;')]
    edit(f,('    const u32 car;\n','    const u32 car;\n    u32 seen[8]{};\n'),
         (block,'''            if(trial::mode==7){
                const unsigned mask=1u<<(k&31);
                auto& flags=seen[k>>5];
                if(!(flags&mask)){
                    if(result.read_count>=result.reads.size()){reject();return 0;}
                    flags|=mask;
                    result.reads[result.read_count++]=k;
                }
            }else{
'''+block+'''            }
'''),
        ('    const auto& candidate=results[object-input.cars.begin()];',
         '''    const auto& candidate=results[object-input.cars.begin()];
    if(trial::mode==7)++trial::hits;'''))
    gpu(src)
    return units

def gpu(src):
    # For constant body colours, ask GXM to fetch one word for the whole
    # indexed group. Enable only after comparing two rendered patches.
    key='    const Surface* surface=nullptr;'
    edit(src/'gxm/mesh.hpp',(key,key+'''
    bool constant=false;'''),('bool scene_lighting_available();','bool scene_lighting_available();\nbool constant_available();'))
    key='            streams[1].stride=sizeof(Surface);'
    key2='                    indexed.colors=colors;'
    edit(src/'gxm/mesh.cpp',
         ('SceGxmVertexProgram *lit_program=nullptr;', '''SceGxmVertexProgram *lit_program=nullptr;
SceGxmVertexProgram *constant_program=nullptr;
bool constant_valid=false;'''),
         ('bool scene_lighting_available(){','bool constant_available(){return constant_valid;}\nbool scene_lighting_available(){'),
         ('lit?lit_program:road_basis?', 'indexed.constant?constant_program:lit?lit_program:road_basis?'),
         (key,'''            if(trial::mode==8){
                streams[1].stride=0;
                if(sceGxmShaderPatcherCreateVertexProgram(driver->shaderPatcher,road_id,attributes,3,streams,2,&constant_program)<0)
                    constant_program=nullptr;
            }
'''+key),
         ('uint32_t reference[4]{};', 'uint32_t reference[4]{},solid[4]{};'),
         ('for(int pass=0;pass<8;++pass){','for(int pass=0;pass<(constant_program?10:8);++pass){'),
         ('pass==3||pass==4||pass==7','pass==3||pass==4||pass>=7'),
         ('if(pass==7)for(auto& point:', 'if(pass>=7)for(auto& point:'),
         ('if(pass==7)matrix=', 'if(pass>=7)matrix='),
         ('if(pass==7){\n                    auto* colors','if(pass>=7){\n                    auto* colors'),
         (key2,'''                    if(pass>=8&&colors){
                        for(unsigned i=0;i<4;++i)colors[i]=pass==8||!i?0xff509bdcu:0xff000000u;
                        indexed.constant=pass==9;
                    }
'''+key2),
         ('                    if(!pass){reference[i]=color;', '''                    if(pass==8){solid[i]=color;matched&=(color&0xffffff)!=0;continue;}
                    if(pass==9){matched&=solid[i]==color;continue;}
                    if(!pass){reference[i]=color;'''),
         ('                if(pass==6)resident_passed=matched;', '''                if(pass==8){constant_valid=matched;continue;}
                if(pass==9){constant_valid&=matched;continue;}
                if(pass==6)resident_passed=matched;'''),
         ('            if(!resident_passed)lit_program=nullptr;', '''            if(trial::mode==8)log_line("Trial GXM constant stream %u",unsigned(constant_valid));
            if(!resident_passed)lit_program=nullptr;'''))
    key='''            colors=mesh::reserve_colors(vertex_count);
            check(colors!=nullptr,"GXM car colours");
            std::fill_n(colors,vertex_count,tint);'''
    edit(src/'renderer_gxm.cpp',
         ('        u32* colors=nullptr;\n        if(!car){','        u32* colors=nullptr;\n        bool constant=false;\n        if(!car){'),
         (key,'''            constant=trial::mode==8&&mesh::constant_available();
            if(constant)++trial::hits;
            const auto words=constant?1u:vertex_count;
            colors=mesh::reserve_colors(words);
            check(colors!=nullptr,"GXM car colours");
            std::fill_n(colors,words,tint);'''),
         ('{index,vertex_count,true,vertex,car,colors,surface_data}',
          '{index,vertex_count,true,vertex,car,colors,surface_data,constant}'))



def simulation(src,gen):
    anchor='    for(unsigned i=0;i<3;++i){\n        up[i]='
    edit(src/'simulation_contacts.hpp',(anchor,(HERE/'vita_trial_contacts.inc').read_text().rstrip()+' '+anchor.lstrip()))
    # Resolve recurring schedule slots directly. Invalidate on every
    # overlay change, including re-entry into the race executable.
    key='void select_overlay(Overlay overlay){'
    edit(src/'dispatch.cpp',(key,'''static CachedEntry schedule_calls[64]{};
'''+key+'''
    std::fill_n(schedule_calls,64,CachedEntry{});'''),
         ('void Dispatcher_Call(Cpu& c,Memory& m,u32 address) {','''void trial_schedule_call(Cpu& c,Memory& m,u32 address){
    if(address>=0x80000000u&&address<0x80200000u&&!(address&3)){
        auto& cached=schedule_calls[c.S1&63u];
        if(cached.address!=address||!cached.function)cached={address,find_function(address)};
        else ++trial::hits;
        if(cached.function){cached.function(c,m);return;}
    }
    Dispatcher_Call(c,m,address);
}
void Dispatcher_Call(Cpu& c,Memory& m,u32 address) {'''))
    key='        if(c.V0)Dispatcher_Call(c,m,c.V0);'
    edit(gen/'nfs4_033.cpp',(key,'''        void trial_schedule_call(Cpu&,Memory&,u32);
        if(c.V0){
            if(trial::mode==4)trial_schedule_call(c,m,c.V0);
            else Dispatcher_Call(c,m,c.V0);
        }'''))


def combined(src,gen):
    # Keep the original renderer, read-ahead policy, car list and marker.
    # Share the same source fragments as trials 2 and 4.
    (src/'trials.hpp').write_text("""#pragma once
namespace nfs4vita::trial {
inline unsigned contacts=0,schedules=0;
}
""")
    for unit in ('world','pad','dispatch'):
        f=src/(unit+'.cpp')
        f.write_bytes(b'#include "trials.hpp"\n'+f.read_bytes())
    simulation(src,gen)
    edit(src/'simulation_contacts.hpp',('if(trial::mode==2)','if constexpr(true)'),
         ('if(trial::hits<2048)','if(trial::contacts<2048)'),('++trial::hits;','++trial::contacts;'))
    edit(src/'dispatch.cpp',('else ++trial::hits;', 'else ++trial::schedules;'))
    edit(gen/'nfs4_033.cpp',("""        if(c.V0){
            if(trial::mode==4)trial_schedule_call(c,m,c.V0);
            else Dispatcher_Call(c,m,c.V0);
        }""","""        if(c.V0)trial_schedule_call(c,m,c.V0);"""))
    hook='            log_line("Full race results scene %u frames %u",scene,result_frames);'
    edit(src/'pad.cpp',(hook,hook+"""
            log_line("Combined contacts %u schedules %u",trial::contacts,trial::schedules);"""))
    return ['world','dispatch','nfs4_033','pad']
