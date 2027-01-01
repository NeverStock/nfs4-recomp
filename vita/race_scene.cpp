#include "game.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#endif
#include "race_scene.hpp"
#include "vehicle_source.hpp"
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include "grid_detail.hpp"
#endif
#include "look_input.hpp"
#include "look_test.hpp"
#include "platform.hpp"
#include "phase.hpp"
#ifdef NFS4_DIRECT_DRAWS
#include "renderer.hpp"
#include <atomic>
#endif
#include <algorithm>
#include <cstring>

namespace nfs4vita {
// Use the player's H archive, including its detailed wheels and cabin.
void select_rival_model(Cpu& c,Memory& m){
    const u32 car=c.S4;
    if(!nfs4::graphics::race_options.max_rivals||c.S5>=28||m.ReadU32(c.GP+0xdcc)||
       (m.ReadU32(car+0x260)&4))return;
    m.WriteU8(car+0x8b2,0);
    m.WriteU16(car+0x8c0,1);
}
void CarMaterials_LoadRaceTexture(Cpu& c,Memory& m){
    const u32 car=c.A1;
    u32 donor=0;
    if(nfs4::graphics::race_options.max_rivals&&!(m.ReadU32(car+0x260)&4)&&
       m.ReadU16(car+0x8bc)<28&&m.ReadU16(car+0x8c0)==1){
        for(unsigned i=0;i<16;++i){
            const u32 other=m.ReadU32(0x80110ca0+4*i);
            if(!other||other==car)break;
            if(m.ReadU16(other+0x8c0)!=1)continue;
            donor=other;
            break;
        }
    }
    // Share only the cockpit page. An extra one per AI car would overwrite
    // track and HUD textures in the original race atlas.
    if(donor&&c.A2==0x19){
        const u32 table=m.ReadU32(c.GP+0x11c8);
        const u32 src=table+16*m.ReadU32(donor+0x844),dst=table+16*m.ReadU32(car+0x844);
        for(unsigned slot:{21,43,44,45,46,47,48,49,50})
            for(unsigned i=slot*16;i<(slot+1)*16;i+=4)m.WriteU32(dst+i,m.ReadU32(src+i));
        m.WriteU32(car+0x8c8,m.ReadU32(donor+0x8c8));
        return;
    }
    const bool compact=donor&&!(c.A2&1);
    if(compact)m.WriteU16(car+0x8c0,0);
    nfs4_CarIO_ReadInCarTextureData__FPcP8Car_tObjii(c,m);
    if(compact)m.WriteU16(car+0x8c0,1);
}
namespace {
RaceSceneFrame frame;
#ifdef NFS4_DIRECT_DRAWS
std::array<RaceSceneFrame,64> cameras;
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
// Producer only. While staging, the renderer still owns every cameras[] slot.
bool staging_camera=false;
#endif
#endif
bool collecting_objects=false;
std::vector<std::pair<u32,unsigned>> definitions;
bool fallback_reported=false;
u32 horizon_first=0,horizon_limit=0;
u32 effects_first=0,effects_limit=0;
bool fallback(){
    if(!fallback_reported)log_line("Native race scene fallback");
    fallback_reported=true;
    return false;
}
}

#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
namespace {
GridDetail grid;
void prepare_grid_detail(Memory& m){
    grid.begin();
    if(nfs4::graphics::race_options.max_rivals||frame.view!=0)return;
    const unsigned count=m.ReadU32(0x8013dae8);
    if(count<5||count>16)return;
    const auto player=m.ReadU32(0x80110d0c),second=m.ReadU32(0x80110d10);
    if(!player)return;
    for(unsigned i=0;i<count;++i){
        const auto car=m.ReadU32(0x80110ca0+4*i);
        if(!car||car==player||car==second||!m.mapped_span(car,0x8d0,false)||
           m.ReadU16(car+0x8bc)>=28||(m.ReadU32(car+0x260)&4))continue;
        const scene_geometry::Position pos={int32_t(m.ReadU32(car+0xa0)),
            int32_t(m.ReadU32(car+0xa4)),int32_t(m.ReadU32(car+0xa8))};
        const auto pivot=scene_geometry::track_transform(frame.camera,pos)[3];
        grid.observe(i,car,pivot[0],pivot[2]);
    }
    grid.finish();
}
}
#endif
void select_rival_detail(u32 car,Memory& m){
    if(!nfs4::graphics::race_options.max_rivals){
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
        if(grid.active()){
            const auto previous=m.ReadU16(car+0x8c2);
            const auto selected=grid.detail(car,previous);
            if(previous!=selected)m.WriteU16(car+0x8c2,u16(selected));
        }
#endif
        return;
    }
    const auto lod=m.ReadU16(car+0x8c2);
    if(lod>0&&lod<=3&&m.ReadU16(car+0x8bc)<28&&m.ReadU8(car+0x8b2)==0&&
       !(m.ReadU32(car+0x260)&4))m.WriteU16(car+0x8c2,0);
}
std::string race_scene_track;
bool race_scene_enabled=false;

bool prepare_race_scene(Cpu& c,Memory& m){
#ifdef NFS4_DIRECT_DRAWS
    if(race_scene_track.empty())return fallback();
#else
    if(!race_scene_enabled)return false;
    if(race_scene_track.empty()||m.ReadU32(0x8011486c)>1)return fallback();
#endif
    const auto* track=load_race_scene(race_scene_track,m);
    if(!track)return fallback();

    RaceWorkScope measure(RaceWork::World);
    const u32 view=c.A0;
    const u32 view_id=m.ReadU32(view);
    Cpu call=c;
    call.A1=(view_id==m.ReadU32(0x8013e6b0)||view_id==m.ReadU32(0x8013e6b4))?m.ReadU32(view+4):1;
    nfs4_UpdateContext__FP13DRender_tViewi(call,m);
    const u32 context=m.ReadU32(c.GP+0x248);
    if(!scene_geometry::read_track_view(m,view,context,frame.camera)||
       !frame.begin(*track,int(view_id),m.ReadU32(0x80111ee8),float(Gte_ReadControl(26)&65535),
                    float(int32_t(Gte_ReadControl(24)))/65536.f,
                    float(int32_t(Gte_ReadControl(25)))/65536.f))return fallback();

    frame.add_scenery(*track,[&](const auto& object){return scene_geometry::displaced(m,object);});
    // The game relocates the object table on track load, including restarts.
    const u32 table=m.ReadU32(0x8013e7bc);
    if(!track->objects.empty()&&(!table||!m.mapped_span(table,4*track->objects.size(),false)))return fallback();
    // Most frames keep the same object table. Check the complete address
    // list, including empty entries, before reusing its sorted lookup.
    static std::vector<u32> table_words;
    const auto bytes=track->objects.size()*sizeof(u32);
    const auto* entries=bytes?m.mapped_span(table,bytes,false):nullptr;
    if(!entries||table_words.size()!=track->objects.size()||
       std::memcmp(entries,table_words.data(),bytes)!=0){
        table_words.clear();
        if(entries){
            table_words.resize(track->objects.size());
            std::memcpy(table_words.data(),entries,bytes);
        }
        definitions.clear();
        for(unsigned i=0;i<track->objects.size();++i){
            if(const u32 definition=m.ReadU32(table+4*i))definitions.emplace_back(definition,i);
        }
        std::sort(definitions.begin(),definitions.end());
    }

    frame.view_address=view;
    // Mirror reflects the camera horizontally. Capture it with this view.
    // Reverse changes the driving direction without reflecting the camera.
    frame.reverse_winding=m.ReadU32(0x801144d0)!=0;
    frame.fog={int32_t(Gte_ReadControl(21)),int32_t(Gte_ReadControl(22)),int32_t(Gte_ReadControl(23)),
               int16_t(Gte_ReadControl(27)),int32_t(Gte_ReadControl(28)),int16_t(Gte_ReadControl(30))};
    frame.cars.clear();
#ifdef NFS4_DIRECT_DRAWS
    frame.car_variants.clear();
#endif
    effects_first=m.ReadU32(0x1f800004)&0x1fffff;
    // Publish the camera and visible-chunk state for gameplay and the
    // compatibility effects that share it with the race.
    for(unsigned column=0;column<3;++column)for(unsigned row=0;row<3;++row)
        m.WriteU32(0x80110104+12*column+4*row,u32(frame.camera.axes[column][row]));
    unsigned visible_count=0;
    for(const auto& entry:frame.chunks){
        const u32 address=0x801102b0+4*visible_count++;
        m.WriteU32(address,nfs4::graphics::visibility_word(entry));
    }
    m.WriteU32(c.GP+0x260,visible_count);
    m.WriteU32(c.GP+0x270,view);
    return true;
}

void prepare_race_scene_world(Cpu& c,Memory& m){
#ifdef NFS4_PROJECTED_PRECISION
    void build_race_world_effects(Cpu&,Memory&);
    collecting_objects=true;
    build_race_world_effects(c,m);
    collecting_objects=false;
#endif
}

bool capture_race_object(Cpu& c,Memory& m,bool transformed){
    if(!collecting_objects)return false;
    const u32 definition=transformed?c.A3:c.A2;
    const auto match=std::lower_bound(definitions.begin(),definitions.end(),std::make_pair(definition,0u));
    if(match==definitions.end()||match->first!=definition){
#ifdef NFS4_DIRECT_DRAWS
        unavailable("unregistered resident object",definition);
#else
        return false;
#endif
    }
    const u32 address=transformed?m.ReadU32(c.SP+0x10):c.A3;
    const int light=transformed?int16_t(m.ReadU16(c.SP+0x18)):-1;
    // Collision animation can pass both the position and the matrix on the
    // temporary game stack. Own their values until the frame is submitted.
    scene_geometry::Position origin{int32_t(m.ReadU32(address)),int32_t(m.ReadU32(address+4)),
                                    int32_t(m.ReadU32(address+8))};
    frame.add_object(match->second,origin,light,transformed,[&](unsigned i){
        return std::int32_t(m.ReadU32(c.A2+4*i));
    });
    c.V0=m.ReadU8(definition+3);
    return true;
}

void draw_spike_belt(Cpu& c,Memory& m){
    // With resident terrain the road builder has not populated this cache.
    if(!collecting_objects)return nfs4_func_800C7BC8(c,m);
    const u32 address=c.A0+0xfc,previous=m.ReadU32(address);
    m.WriteU32(address,0x8011f448);
    nfs4_func_800C7BC8(c,m);
    m.WriteU32(address,previous);
}

#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
static std::atomic<unsigned> traffic_panel_scene{},wheel_scene{},contact_scene{};
bool recent_player_contact(unsigned scene){
    const auto last=contact_scene.load(std::memory_order_relaxed);
    return last&&last+1>=scene&&last<=scene+1;
}
bool recent_field_wheel(unsigned scene){
    const auto last=wheel_scene.load(std::memory_order_relaxed);
    return last&&last+1>=scene&&last<=scene+1;
}
bool recent_traffic_panel(unsigned scene){
    const auto last=traffic_panel_scene.load(std::memory_order_relaxed);
    return last&&last+1>=scene&&last<=scene+1;
}
#endif
bool use_resident_car_part(Cpu& c,Memory& m,uint64_t& parts){
#ifdef NFS4_DIRECT_DRAWS
    const unsigned slot=c.S4/36;
    if(slot>=57||c.S4%36||!c.A2||!m.mapped_span(c.A2,28,false))return false;
    const auto visibility=m.ReadU8(0x80117b64+slot);
    if(visibility>=0x11)return false;
    const u32 cache=c.S2,options=m.ReadU32(c.SP+16);
    // Validate the active car cache once. Non-contiguous layouts retain
    // the regular memory reads, including the scratchpad boundary.
    const auto* fields=m.mapped_span(cache,0x400,false);
    auto word=[&](unsigned off)->u32{
        if(!fields)return m.ReadU32(cache+off);
        u32 value;std::memcpy(&value,fields+off,4);return value;
    };
    auto half=[&](unsigned off)->u16{
        if(!fields)return m.ReadU16(cache+off);
        u16 value;std::memcpy(&value,fields+off,2);return value;
    };
    auto byte=[&](unsigned off){return fields?fields[off]:m.ReadU8(cache+off);};
    const u32 materials=word(0x60);
    if(!materials||!m.mapped_span(materials,16,false))return false;
    const nfs4::graphics::VehiclePart draw{c.S3,slot,c.A0,c.A1,c.A2};
    static nfs4::graphics::VehiclePart::Pose pose;
    auto& car=frame.cars.emplace_back();
    car.part={c.A2,{},u8(slot),visibility};
    if(draw.prepare<true>(VehicleSource{m},&frame.camera,!parts,pose,car.part.transform,
                          car.depth_offset,car.depth_gradient,car.arch_clip)==
                          nfs4::graphics::VehiclePart::Result::unavailable){
        frame.cars.pop_back();
        return false;
    }
    if(look_test::capture&&frame.view==0&&c.S3==m.ReadU32(0x80110d0c)){
        auto& point=look_test::screen;
        const auto& pivot=car.part.transform[3];
        if(pivot[2]>0&&point.part!=0&&(point.part==99||slot==0||slot==41||slot==42)){
            point.x=frame.centre_x+frame.lens*pivot[0]/pivot[2];
            point.y=frame.centre_y+frame.lens*pivot[1]/pivot[2];
            point.part=slot;
            if(look_test::stationary(look::frameNumber)&&slot>=41&&slot<=42){
                const auto& v=frame.camera;
                const scene_geometry::Position center={int32_t(m.ReadU32(c.S3+0xa0)),
                    int32_t(m.ReadU32(c.S3+0xa4)),int32_t(m.ReadU32(c.S3+0xa8))};
                const auto eye=scene_geometry::track_transform(v,center)[3];
                log_line("Aim %u %d %d %d %d %d %d %d %d %d %d %d %d %d %d",look::frameNumber,
                    int(frame.lens),int(frame.centre_y*1000),int(1000*pivot[1]),int(1000*pivot[2]),
                    int(1000*eye[1]),int(1000*eye[2]),int(center[1]),int(v.camera[1]),int(v.axes[1][2]),
                    int(v.axes[1][1]),int(center[0]-v.camera[0]),int(center[2]-v.camera[2]),
                    int(v.axes[0][1]),int(v.axes[2][1]));
            }
        }
    }
    car.materials=materials;
    car.reversed=word(12)!=0;
    car.tint=word(0x8c);
    car.shift=car_has_skin_shift(options)?(0x10000u|half(0x3ee)):0;
    car.plate_offsets={byte(0x3f6),byte(0x3f7),byte(0x3fe),byte(0x3ff)};
    car.overlay=car_has_overlays(options)?c.A3:0;
#ifdef __vita__
    if(options==0x22&&traffic_capture_enabled()&&m.ReadU16(0x801207fa)){
        const auto scene=graphics_scene_number();
        const auto last=traffic_panel_scene.exchange(scene,std::memory_order_relaxed);
        if(!last||scene>last+30)
            log_line("Traffic panel scene %u shift %04x selection %04x",scene,unsigned(half(0x3ee)),unsigned(m.ReadU16(0x801207fa)));
    }
#endif
    if(car.overlay){
        // The scratch area is reused by the next vehicle. Keep one snapshot
        // for each run of identical selections, including in the mirror.
        constexpr unsigned bytes=sizeof(RaceSceneFrame::Variants);
        const auto* selected=m.mapped_span(0x801207f8,bytes,false);
        auto& variants=frame.car_variants;
        if(variants.empty()||std::memcmp(variants.back().data(),selected,bytes)!=0){
            std::memcpy(variants.emplace_back().data(),selected,bytes);
        }
        car.variants=unsigned(variants.size());
    }
    if(!parts){
        parts|=uint64_t(1)<<slot; // direct draws already own their transformed instance
        if(contact_capture_enabled()&&c.S3==m.ReadU32(0x80110d0c)){
            const unsigned scene=graphics_scene_number();
#ifdef __vita__
            if(pose.valid)contact_scene.store(scene,std::memory_order_relaxed);
#endif
            const unsigned hit=test_impact_scene();
            const unsigned crossing=curb_capture_enabled()?1220:920;
            if(scene>=800&&scene<=2200&&(scene%20==0||(scene>=crossing&&scene<=crossing+105)||(hit&&scene-hit<=(arch_sweep_enabled()?240u:60u)))){
                const auto& b=pose.before;
                const auto& a=pose.after;
                log_line("Tyre %u car %u valid %d speed %d before %d %d %d %d after %d %d %d %d hits %u up %d %d %d",
                    scene,unsigned(m.ReadU16(c.S3+0x8bc)),int(pose.valid),int32_t(m.ReadU32(c.S3+0x420))>>16,
                    int(100*b[0]),int(100*b[1]),int(100*b[2]),int(100*b[3]),
                    int(100*a[0]),int(100*a[1]),int(100*a[2]),int(100*a[3]),pose.contacts,
                    int(1000*pose.travel_axis[0]),int(1000*pose.travel_axis[1]),int(1000*pose.travel_axis[2]));
            }
        }
    }
    // Preserve the authored layering of lenses, grille and plates.
    if(!draw.controls_depth())
        car.depth_offset=float(std::clamp(int32_t(m.ReadU32(c.S3+0x868)-word(0x40)),0,64));
#ifdef __vita__
    if(draw.wheel()){
        if(arch_capture_enabled()){
            const unsigned model=m.ReadU16(c.S3+0x8bc),scene=graphics_scene_number();
            const auto& pos=car.part.transform[3];
            const bool player=c.S3==m.ReadU32(0x80110d0c);
            if(!player&&car.depth_offset!=0&&pos[2]<9000&&std::abs(pos[0])<pos[2]*.58f)
                wheel_scene.store(scene,std::memory_order_relaxed);
            static unsigned logged[50][10]{};
            if(model<50){
                auto& last=logged[model][slot-47];
                if(!last||(car.depth_offset!=0&&scene>last+90)){
                    log_line("Wheel scene %u model %u slot %u player %d depth %d bias100 %d",
                        scene,model,slot,int(player),int(pos[2]),int(100.f*car.depth_offset));
                    last=scene+1;
                }
            }
        }
    }
#endif
    if(options&1){
        for(unsigned i=0;i<2;++i){
            const u32 tex=0x64+16*i;
            if(word(tex))car.maps[i]={half(tex),half(tex+2),half(tex+6)};
            car.reflection_tint[i]=word(0x90+4*i);
        }
        car.scroll=byte(0x84);
        std::memcpy(car.rotation.data(),m.mapped_span(0x801207d8,20,false),20);
        std::memcpy(car.translation.data(),m.mapped_span(0x801207ec,12,false),12);
    }
    return true;
#else
    // The static mesh only holds base UVs. Let the material loops generate
    // the actual layers for overlays and either environment map.
    if(c.A3||m.ReadU32(c.S2+0x64)||m.ReadU32(c.S2+0x74))return false;
    const unsigned slot=c.S4/36;
    if(slot>=57||c.S4%36)return false;
    parts|=uint64_t(1)<<slot;
    return true;
#endif
}

void capture_race_car(Memory& m,u32 globals,u32 car,uint64_t slots){
    if(!car||!m.mapped_span(car,0x8d0,false)||int16_t(m.ReadU16(car+0x8c2))<0)return;
    static std::vector<scene_geometry::CarPartInstance> parts;
    const u32 pixmaps=m.ReadU32(0x8013ea04);
    parts.clear();
    if(!scene_geometry::read_car_instances(m,globals,car,parts))return;
    const u32 materials=pixmaps+16*m.ReadU32(car+0x844);
    const std::array<u8,4> offsets={m.ReadU8(car+0x8cc),m.ReadU8(car+0x8ce),
                                    m.ReadU8(car+0x8cd),m.ReadU8(car+0x8cf)};
    for(const auto& part:parts)
        if(slots&(uint64_t(1)<<part.slot))frame.cars.push_back({part,materials,offsets});
}

void prepare_race_scene_cars(Cpu& c,Memory& m){
#ifdef NFS4_PROJECTED_PRECISION
    RaceWorkScope measure(RaceWork::Cars);
    void build_race_cars_with_effects(Cpu&,Memory&);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    prepare_grid_detail(m);
#endif
    build_race_cars_with_effects(c,m);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    if(frame.view==0&&race_test_enabled()&&graphics_scene_number()%120==0)
        log_line("Vita grid detail scene %u nearby %u medium %u far %u",
                 graphics_scene_number(),grid.nearby,grid.medium,grid.far);
#endif
    effects_limit=m.ReadU32(0x1f800004)&0x1fffff;
#else
    (void)c;
    (void)m;
#endif
}

#ifdef NFS4_DIRECT_DRAWS
// The track file and palette links are available after module startup.
// Build the same resident meshes before starting the simulation clock.
void preload_race_track(Memory& m){
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    grid={};
#endif
    if(race_scene_track.empty()||!m.ReadU32(0x8013e7b4)||!m.ReadU32(0x8011f454))return;
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    if(game_disc)game_disc->release_menu();
#endif
    if(!load_race_scene(race_scene_track,m))unavailable("native track preload");
#ifdef __SWITCH__
    void switch_prepare_maps(Memory&);
    switch_prepare_maps(m);
#endif
    if(game_disc)game_disc->start_streaming();
#if defined(NFS4_INDEPENDENT_SIM) && defined(__vita__)
    if(!Display_RaceActive)pipeline::prepare();
#endif
}

#ifdef __vita__
void preview_race_lighting(Memory&,const RaceSceneFrame&);
#endif
void direct::build_world(Cpu& c,Memory& m){
    const u32 id=m.ReadU32(c.A0);
    if(id>=cameras.size())unavailable("native race view",id);
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    staging_camera=id==0&&pipeline::can_stage_camera();
    if(!staging_camera)
#endif
    {
#ifdef NFS4_INDEPENDENT_SIM
        pipeline::acquire();
#endif
        std::swap(frame,cameras[id]);
    }
    begin_car_visibility(m,c.A0);
    if(!prepare_race_scene(c,m))unavailable("native track unavailable",id);
    prepare_race_scene_world(c,m);
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    // Start lighting as soon as the previous view has released its buffers.
    if(staging_camera){
        if(pipeline::can_stage_camera())return;
        pipeline::acquire();
        staging_camera=false;
    }
#endif
#ifdef __vita__
    preview_race_lighting(m,frame);
#endif
}
#ifdef NFS4_SCENE_JOBS
bool plan_world(const RaceSceneWorld&);
bool finish_frame_job(bool*);
#endif
void direct::build_cars(Cpu& c,Memory& m){
#ifdef NFS4_SCENE_JOBS
    static u32 generation=0;
    frame.generation=++generation;
    const bool pending=plan_world(frame);
#endif
    prepare_race_scene_cars(c,m);
    if(look_test::capture&&frame.view==0){
        const auto& p=look_test::screen;
        const float scale=p.points?1000.f/p.points:0;
        if(look_test::quick){
            // Bounded telemetry for a full grid. Never bridge deliberate
            // rear-view cuts or holes in the visible shadow.
            struct Window {
                unsigned n=0,missing=0,over=0,peak_frame=0;
                float peak=0,body=0;
            };
            static Window w;
            static float y=0,dy=0,h=0,dh=0;
            static unsigned last=0,run=0;
            const unsigned f=look::frameNumber;
            if(f==1){w={};last=run=0;}
            if(!p.points||p.part==99||p.points!=p.precise||look_test::rear_test(f)){
                if(!look_test::rear_test(f))++w.missing;
                run=0;
            }else{
                const float height=p.sy/p.points-p.y;
                if(last+1!=f)run=0;
                if(run>=2){
                    const float a=std::abs(height-h-dh)*.5f;
                    w.body=std::max(w.body,std::abs(p.y-y-dy)*.5f);
                    if(a>w.peak){w.peak=a;w.peak_frame=f-1;}
                    ++w.n;
                    if(a>1)++w.over;
                }
                dy=p.y-y;y=p.y;dh=height-h;h=height;last=f;++run;
            }
            if(f%300==0){
                log_line("Shadow window %u measured %u unavailable %u over %u peak %u at %u body %u",
                         f,w.n,w.missing,w.over,unsigned(w.peak*1000),w.peak_frame,unsigned(w.body*1000));
                w={};
            }
        }else log_line("Contact %u %u %d %d %u %d %d %u",look::frameNumber,p.part,
                       int(p.x*1000),int(p.y*1000),p.points,int(p.sx*scale),int(p.sy*scale),p.precise);
        look_test::capture=false;
    }
#ifdef NFS4_SCENE_JOBS
    if(pending)finish_frame_job(nullptr);
#endif
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    if(staging_camera){
        pipeline::acquire();
        staging_camera=false;
        preview_race_lighting(m,frame);
    }
#endif
    end_car_visibility();
    const int id=frame.view;
    std::swap(frame,cameras[id]);
    frame.view=-1;
}
#endif
#ifdef NFS4_INDEPENDENT_SIM
bool pipeline::freeze_camera(unsigned id,Memory& m){
    if(id>=cameras.size()||cameras[id].view!=int(id))return false;
    return freeze_render_view(m,cameras[id]);
}
#endif
void submit_race_scene(int view,Memory& m,unsigned effects,unsigned triangles){
#ifdef NFS4_DIRECT_DRAWS
    if(view>=0&&view<int(cameras.size())&&cameras[view].view==view){
        cameras[view].direct_effects=effects;cameras[view].material_triangles=triangles;
        draw_race_scene(view,m,cameras[view]);
        cameras[view].view=-1;
    }
#else
    if(view==frame.view&&view>=0){
        effects_limit=0;
        draw_race_scene(view,m,frame);
        frame.view=-1;
    }
#endif
}

void record_race_scene_horizon(u32 first,u32 limit){
    horizon_first=first&0x1fffff;
    horizon_limit=limit&0x1fffff;
}

bool race_scene_horizon_packet(u32 address){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    // Sealed passes carry their own draw flags. Never inspect live ranges.
    if(pipeline::pending())return false;
#endif
    address&=0x1fffff;
    return frame.view>=0&&address>=horizon_first&&address<horizon_limit;
}

bool race_scene_effect_packet(u32 address){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    // Sealed passes carry their own draw flags. Never inspect live ranges.
    if(pipeline::pending())return false;
#endif
    address&=0x1fffff;
    return frame.view>=0&&address>=effects_first&&address<effects_limit&&
           !race_scene_horizon_packet(address);
}

void reset_race_scene_frame(){
#ifdef NFS4_DIRECT_DRAWS
    for(auto& camera:cameras)camera.view=-1;
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    // Retirement can also be requested by a VRAM change during collection.
    if(staging_camera)return;
#endif
#endif
    collecting_objects=false;
    frame.view=-1;
    effects_first=effects_limit=horizon_first=horizon_limit=0;
}

#if !defined(__vita__) && !defined(NFS4_HOST_NATIVE_SCENE)
void release_race_scene(){}
const scene_geometry::TrackGeometry* load_race_scene(const std::string&,Memory&){return nullptr;}
void draw_race_scene(int,Memory&,const RaceSceneFrame&){}
#endif

}
