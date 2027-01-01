#include "game.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#endif
#include "controls.hpp"
#include "look_test.hpp"
#include "driving_controls.hpp"
#include "pause_slider.hpp"
#include "../shared/graphics/ui_rules.hpp"
#include "lan.hpp"
#include "frontend_profile.hpp"
#include "feedback.hpp"
#include "draw_packet.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include "race_scene.hpp"
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <cmath>
#ifdef __SWITCH__
#include <string_view>
#endif

namespace nfs4vita {
#if !defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
bool direct_preview_active();
unsigned direct_frame_number();
#endif
static u32 ports[2]{};
static bool active=false;
static bool analog_mode=false;
static MotorBuffer motors;
void reset_rumble(){
    motors={};
    set_rumble({});
}

static int test_track=-1;
// Single Race allows seven AI drivers. Traffic slots are not racers.
static constexpr unsigned max_test_rivals=7;
static int test_rivals=-1;
#ifdef __vita__
static char test_lan[17]{};
#endif
#ifdef __vita__
static bool track_rejected=false;
#endif
static int test_weather=-1,test_night=-1,test_mirror=-1;
static bool full_race=false,test_cancelled=false,return_menu=false;
static bool capture_motion=false,capture_defects=false;
static int impact_car=-1,impact_upgrades=-1,sample_car=-1;
static bool capture_curb=false,capture_sweep=false,crop_wheels=false,save_test=false;
static bool capture_traffic=false,capture_arch=false,capture_contact=false,opposite_side=false;
static bool audio_settings_test=false;
// One-shot input for pause regressions. No synthetic buttons in normal play.
static char pause_sequence[41]{};
static unsigned pause_result=0;
static bool pause_shot=false;
static bool pause_forfeit=false;
static bool audio_compare=false,truck_test=false;
static std::atomic<unsigned> approach_scene{0};
#ifdef __vita__
static unsigned shot_at[10]{},shot_count=0,look_begin=0,look_end=0;
static bool by_slice=false,capture_replay=false;
static std::atomic<unsigned> sampled_slice{0};
unsigned capture_progress(unsigned scene){
    return by_slice?sampled_slice.load(std::memory_order_relaxed):scene;
}
unsigned requested_capture_scene(unsigned i){
    return shot_count==10&&i<10?shot_at[i]:0;
}
#endif
bool audio_comparison_enabled(){return race_test_enabled()&&audio_compare;}
bool motion_capture_enabled(){return capture_motion&&!test_cancelled;}
static unsigned result_frames=0,test_laps=2;
static u32 finish_scene=0;
bool full_race_test(){return full_race&&!test_cancelled;}
bool defect_capture_enabled(){return capture_defects&&motion_capture_enabled()&&full_race_test();}
bool truck_capture_enabled(){
    return truck_test&&test_track==3&&motion_capture_enabled()&&full_race_test()&&!capture_defects;
}
bool truck_approaching(unsigned frame){
    const auto observed=approach_scene.load(std::memory_order_relaxed);
    return observed&&frame+2>=observed&&frame<=observed+2;
}
// Before the FE registers the traffic models, select only the retail white
// box truck for this one-shot drive. Never overwrite a live car or a card.
void test_traffic_models(Memory& m,u32 stream){
    if(!truck_capture_enabled()||!stream||!m.mapped_span(stream,0x2b2,false))return;
    for(unsigned i=0;i<6;++i)m.WriteU8(stream+0x2ac+i,38);
    log_line("Truck drive: model 38 on Route Adonf");
}
bool arch_capture_enabled(){return capture_arch&&impact_car>=0&&defect_capture_enabled();}
// Exercise the same menu selections as a manual race. Do not change the
// car roster or manufacture vehicle records in the simulation.
static unsigned wheel_field=0;
bool contact_capture_enabled(){return capture_contact&&arch_capture_enabled();}
bool curb_capture_enabled(){return capture_curb&&contact_capture_enabled();}
bool wheel_crop_enabled(){return crop_wheels&&contact_capture_enabled();}
bool arch_sweep_enabled(){return capture_sweep&&contact_capture_enabled()&&!capture_curb;}
static unsigned pause_count=0,impact_scene=0;
unsigned test_pause_draws(){return pause_count;}
static unsigned slider_draw=0;
bool pause_capture_ready(){
    if(*pause_sequence)return pause_shot;
    return audio_settings_test ? slider_draw&&pause_count>=slider_draw+4 : pause_count>=3;
}
unsigned test_impact_scene(){return impact_scene;}
void observe_barrier(Memory& m,u32 owner){
    if(!contact_capture_enabled()||owner!=m.ReadU32(0x80110d0c))return;
    const unsigned scene=graphics_scene_number();
    if(!impact_scene&&scene>=800){
        impact_scene=scene;
        log_line("Barrier hit scene %u model %u speed %d",scene,unsigned(m.ReadU16(owner+0x8bc)),
                 int32_t(m.ReadU32(owner+0x420))>>16);
    }
}

// The pause animation can present several frames between calls to
// MPause_Logic. Keep a short tap through that gap. Only sliders use a
// timed horizontal repeat. Choices and action buttons use Input_Interface.
static PauseInput pause_input{};
int pause_cursor_step(int delta){return nfs4::graphics::UiRules::PauseStep(delta);}
static bool pause_active=false;
static bool scripted_pad=false;
DrivingControls DrivingControls::capture(Memory& m){
#ifdef __SWITCH__
    constexpr bool on_switch=true;
#else
    constexpr bool on_switch=false;
#endif
    // Mode 2 is replay playback. Scripted tests use classic pad recordings.
    const bool active=nfs4::graphics::driving.modern&&Display_RaceActive&&
                      !pause_active&&!scripted_pad&&m.ReadU32(0x8013e6d8)!=2;
    static u16 consumed=0;
    DrivingControls drive{active,on_switch,u16(~pad_sample(0).buttons)};
    drive.filter_chords(consumed,active&&m.ReadU32(map+45*4)!=0);
    return drive;
}
void reset_pause_input(){pause_input={};pause_active=false;}
static void sample_pause_input(u16 buttons){
    if(pause_active)pause_input.sample(~buttons&0xf0u,vblank_count());
}
u32 pause_direction(u32 decoded,bool slider){
    return pause_input.direction(decoded,slider,vblank_count());
}
u32 pause_slider_delta(u32 value,u32 maximum,bool increase){
    const u32 target=pause_input.target(value,maximum,increase);
    return increase?target-value:value-target;
}

static unsigned pause_step=0,pause_press=0;
void observe_pause_restart(){
    if(*pause_sequence&&pause_result==2)log_line("Pause test simulation restarted");
}
void observe_pause_selection(Memory& m,u32 gp,u32 result){
    if(!contact_capture_enabled()||(!pause_press&&!audio_settings_test&&!*pause_sequence))return;
    if(*pause_sequence&&result){
        pause_result=result;
        log_line("Pause result %u after %u draws",result,pause_count);
        return;
    }
    const u32 menu=m.ReadU32(gp+0x188c);
    if(!menu)return;
    const unsigned item=m.ReadU32(menu);
    if(audio_settings_test||*pause_sequence){
        if(!item||item>6)return;
        const u32 row=m.ReadU32(menu+8+item*4);
        if(!row||!m.mapped_span(row,16,false))return;
        const u32 table=m.ReadU32(row+8);
        if(!table||!m.mapped_span(table,0x38,false))return;
        const u32 draw=m.ReadU32(table+0x34);
        int value=-1;
        u32 level=0;
        if(draw==0x800a865c||draw==0x800a89bc){ // regular or per-player slider
            level=m.ReadU32(row+12);
            if(draw==0x800a89bc&&m.mapped_span(row,24,false)){
                const u32 index=m.ReadU32(row+20);
                if(index&&m.mapped_span(index,1,false))level+=4*m.ReadU8(index);
            }
            if(!slider_draw)slider_draw=pause_count;
        }else if(*pause_sequence&&draw==0x800a82e4){
            const u32 list=m.ReadU32(row+12);
            if(list&&m.mapped_span(list,8,false))level=m.ReadU32(list+4);
        }
        if(level&&m.mapped_span(level,4,false))value=int(m.ReadU32(level));
        static unsigned last_menu=0,last_item=0;
        static int last_value=-1;
        if(menu!=last_menu||item!=last_item||value!=last_value){
            if(*pause_sequence)
                log_line("Pause test menu %08x item %u label %u draw %08x value %d",
                         menu,item,m.ReadU32(row+4),draw,value);
            else log_line("Audio test menu %08x item %u draw %08x value %d",menu,item,draw,value);
            last_menu=menu;last_item=item;last_value=value;
        }
        return;
    }
    if(item!=(pause_step%2?2u:1u))return;
    log_line("Pause command %u item %u after %u fields",pause_step,item,vblank_count()-pause_press);
    pause_press=0;
}
void observe_pause_view(u32 view){
    pause_active=true;
    set_rumble({});
    if(!contact_capture_enabled())return;
    if(++pause_count==1||pause_count%30==0)
        log_line("Pause view %u draw %u scene %u",view,pause_count,graphics_scene_number());
}
// A normal Start press and release through the test pad, then Start again.
// The 3D clock stops while the pause menu owns the display.
static bool pause_test_input(PadSample& pad){
    if(!contact_capture_enabled())return false;
    static unsigned opened=0,phase=0;
    const auto scene=graphics_scene_number(),tick=vblank_count();
    if(!phase&&scene>=620){
        phase=1;opened=tick;
        log_line("Pause requested at scene %u",scene);
    }
    if(phase==1){
        if(!pause_count&&tick-opened<10)pad.buttons&=~8u;
        if(*pause_sequence){
            // One press per slot. Stop as soon as the game accepts a command,
            // so remaining buttons cannot leak into a new race or the frontend.
            if(pause_result){
                phase=3;
                return true;
            }
            if(pause_count&&tick-opened>=50){
                const unsigned t=tick-opened-50,slot=t/24;
                if(slot<std::strlen(pause_sequence)){
                    const char key=pause_sequence[slot];
                    if(key=='P')pause_shot=true;
                    if(t%24<6||key=='l'||key=='r'){
                        switch(key){
                        case 'U':pad.buttons&=~0x10u;break;
                        case 'r':case 'R':pad.buttons&=~0x20u;break;
                        case 'D':pad.buttons&=~0x40u;break;
                        case 'l':case 'L':pad.buttons&=~0x80u;break;
                        case 'X':pad.buttons&=~0x4000u;break;
                        case 'T':pad.buttons&=~0x1000u;break;
                        case 'S':pad.buttons&=~8u;break;
                        }
                    }
                }else if(slot>=std::strlen(pause_sequence)+4){
                    log_line("Pause sequence ended without a command");
                    phase=3;
                }
            }
            return true;
        }
        if(audio_settings_test){
            // Options -> Audio Settings. Exercise Mode and every volume
            // slider, moving the first one left then right before resuming.
            constexpr u16 down=0x40,accept=0x4000,left=0x80,right=0x20;
            constexpr u16 keys[]={down,down,accept,0,accept,0,down,0,left,0,right,
                                  down,down,down,down,down,0};
            if(pause_count&&tick-opened>=50){
                const unsigned t=tick-opened-50,slot=t/24;
                if(slot>=sizeof(keys)/sizeof(*keys)){
                    phase=2;opened=tick;log_line("Pause resume requested from Audio Settings");
                }else if(t%24<6)pad.buttons&=~keys[slot];
            }
            return true;
        }
        // Two down/up pairs faster than a complete retail cursor animation.
        // Return to Continue before using Start.
        if(pause_count&&tick-opened>=30&&tick-opened<70){
            const unsigned time=tick-opened-30,step=time/24*2+(time%24)/8+1;
            if(time%24<16&&time%8<4){
                if(pause_step!=step){pause_step=step;pause_press=tick;}
                pad.buttons&=~(step%2?0x40u:0x10u);
            }
        }
        if(pause_count&&tick-opened>=90){phase=2;opened=tick;pause_press=0;log_line("Pause resume requested");}
        return true;
    }
    if(phase==2){
        if(tick-opened<=8)pad.buttons&=~8u;
        if(tick-opened==80)log_line("Pause still waiting scene %u count %u",scene,pause_count);
        if(tick-opened>8&&scene>=660){phase=3;log_line("Pause resumed at scene %u after %u draws",scene,pause_count);}
        return true;
    }
    return phase==3&&*pause_sequence&&!(return_menu&&result_frames==60);
}
unsigned wheel_test_field(){return arch_capture_enabled()?wheel_field:0;}
void wheel_test_menu(Memory& m,u32 menu){
    if(wheel_field!=2||!arch_capture_enabled()||!m.mapped_span(menu,0x50,false))return;
    const u32 first=m.ReadU32(menu+0x10);
    if(!first||!m.mapped_span(first,8,false))return;
    const u32 id=m.ReadU32(first+4);
    const u32 wanted=id==97?114:id==109?110:id==162?164:0;
    if(!wanted)return;
    for(unsigned i=0;i<16;++i){
        const u32 item=m.ReadU32(menu+0x10+4*i);
        if(!item||!m.mapped_span(item,8,false))break;
        if(m.ReadU32(item+4)==wanted){
            if(m.ReadU32(menu+8)!=i)m.WriteU32(menu+8,i);
            break;
        }
    }
}
bool traffic_capture_enabled(){return capture_traffic&&defect_capture_enabled();}
unsigned full_race_results(){return result_frames;}
bool return_menu_test(){return full_race_test()&&return_menu;}
static bool pin_geometry=false;
static unsigned geometry_workers=1;
static bool serial_lists=false;
static bool serial_packets=false;
extern bool reference_road_subdivision;
bool native_road_enabled=false;
bool native_geometry_enabled=false;
static bool resident_indices=false;
// The four-bit setup field is sparse. Validate the requested slot on the
// mounted disc before writing GameSetup. Missing textures otherwise leave
// loadshapeadr waiting indefinitely, e.g. ZTR01 on SLUS-00826.
static bool select_test_track(Disc& disc,int slot){
    if(slot<0||slot>15){
        log_line("Invalid test track slot %d",slot);
        return false;
    }
    for(const char* suffix:{".GRP","0.PSH"}){
        char file[24];
        std::snprintf(file,sizeof(file),"ZTR%02d%s",slot,suffix);
        DiscFile entry{};
        if(!disc.find(file,entry)||!entry.bytes){
            log_line("Test track slot %d unavailable: missing or empty %s",slot,file);
            return false;
        }
    }
    test_track=slot;
    return true;
}
#ifdef __SWITCH__
// Accept only the documented keys, once each, with a mandatory disc slot.
// Do not commit any run options until the complete file has been consumed.
static void switch_race_test(Disc& disc){
    constexpr char path[]="sdmc:/switch/nfs4hs/race-test.cfg";
    auto* file=std::fopen(path,"rb");
    if(!file)return;
    char bytes[128];
    const size_t count=std::fread(bytes,1,sizeof(bytes),file);
    const bool complete=std::feof(file)&&!std::ferror(file);
    const bool closed=std::fclose(file)==0;
    int track=-1,rivals=-1,night=-1,weather=-1,look=-1;
    auto parse=[&](){
        std::string_view rest(bytes,count);
        while(!rest.empty()){
            const auto end=rest.find('\n');
            auto line=rest.substr(0,end);
            rest.remove_prefix(end==rest.npos?rest.size():end+1);
            if(!line.empty()&&line.back()=='\r')line.remove_suffix(1);
            const auto eq=line.find('=');
            if(eq==line.npos)return false;
            const auto key=line.substr(0,eq),digits=line.substr(eq+1);
            if(digits.empty()||digits.size()>2)return false;
            int value=0;
            for(char c:digits){
                if(c<'0'||c>'9')return false;
                value=value*10+(c-'0');
            }
            if(key=="track"&&track<0&&value<=15)track=value;
            else if(key=="rivals"&&rivals<0&&value<=int(max_test_rivals))rivals=value;
            else if(key=="night"&&night<0&&value<=1)night=value;
            else if(key=="weather"&&weather<0&&value<=1)weather=value;
            else if(key=="look_test"&&look<0&&value<=4)look=value;
            else return false;
        }
        return track>=0;
    };
    if(!closed||!complete||!parse()||!select_test_track(disc,track)){
        log_line("Rejected race-test.cfg, continuing in manual mode");
        return;
    }
    if(std::remove(path)!=0){
        test_track=-1;
        log_line("Cannot consume race-test.cfg, continuing in manual mode");
        return;
    }
    test_rivals=std::max(0,rivals);
    test_night=std::max(0,night);
    test_weather=std::max(0,weather);
    look_test::enabled=look>0;
    look_test::live=look==2||look==3;
    look_test::quick=look==4;
    look_test::parked=look==3;
    test_laps=1;
    full_race=true;
    log_line("Switch automatic race track %d rivals %u night %d weather %d laps %u, isolated cards",
             test_track,unsigned(test_rivals),test_night,test_weather,test_laps);
}
#endif
bool check_trace_track(Disc& disc){
#ifdef __SWITCH__
    switch_race_test(disc);
    return true;
#elif defined(__vita__)
    // GXM reads worker options from the one-shot marker before the disc
    // is mounted. Validate here, before any game input or race setup.
    if(race_test_enabled()&&test_track!=-1&&!select_test_track(disc,test_track)){
        track_rejected=true;
        test_cancelled=true;
        full_race=false;
        test_track=-1;
        log_line("Rejected test track, continuing in manual mode");
    }
    return true;
#else
    const char* value=std::getenv("NFS4_TRACE_TRACK");
    if(!value||!std::getenv("NFS4_TRACE_START"))return true;
    char* end=nullptr;
    const long slot=std::strtol(value,&end,10);
    if(end==value||*end||slot<0||slot>15){
        log_line("Invalid NFS4_TRACE_TRACK value: %s",value);
        return false;
    }
    return select_test_track(disc,int(slot));
#endif
}
bool race_test_enabled(){
#ifdef __SWITCH__
    return full_race;
#elif defined(__vita__)
    static const bool enabled=[](){
        const char *path="ux0:data/nfs4hs/test-drive.once";
        FILE *marker=std::fopen(path,"rb");
        if(!marker){
#ifdef NFS4_PROJECTED_PRECISION
            race_scene_enabled=true;
#ifndef NFS4_DIRECT_DRAWS
            if(auto* config=std::fopen("ux0:data/nfs4hs/native-race-scene","rb")){
                race_scene_enabled=std::fgetc(config)=='1';
                std::fclose(config);
            }
#endif
            if(race_scene_enabled)log_line("Native race scene enabled for manual play");
#endif
            return false;
        }
        int track=-1;
        if(std::fscanf(marker,"track=%d",&track)==1){
            test_track=track;
            char option[64];
            while(std::fgets(option,sizeof(option),marker)){
                unsigned value=0;
                if(std::sscanf(option,"lan=%16s",test_lan)==1)continue;
                if(std::sscanf(option,"save_test=%u",&value)==1)save_test=value==1;
                if(std::sscanf(option,"audio_compare=%u",&value)==1)audio_compare=value==1;
                if(std::sscanf(option,"pin_geometry=%u",&value)==1)pin_geometry=value==1;
                if(std::sscanf(option,"geometry_workers=%u",&value)==1&&value>=1&&value<=2)
                    geometry_workers=value;
                if(std::sscanf(option,"serial_lists=%u",&value)==1)serial_lists=value==1;
                if(std::sscanf(option,"serial_packets=%u",&value)==1)serial_packets=value==1;
                if(std::sscanf(option,"reference_subdivision=%u",&value)==1)reference_road_subdivision=value==1;
                if(std::sscanf(option,"resident_indices=%u",&value)==1)resident_indices=value==1;
                if(std::sscanf(option,"weather=%u",&value)==1&&value<=1)test_weather=int(value);
                if(std::sscanf(option,"night=%u",&value)==1&&value<=1)test_night=int(value);
                if(std::sscanf(option,"rivals=%u",&value)==1&&value<=max_test_rivals)test_rivals=int(value);
                if(std::sscanf(option,"look_test=%u",&value)==1){
                    look_test::enabled=value==1||value==3||value==4;
                    look_test::quick=value==4;
                    look_test::parked=value==3;
                }
                if(std::sscanf(option,"mirror=%u",&value)==1&&value<=1)test_mirror=int(value);
#ifdef NFS4_DIRECT_DRAWS
                if(std::sscanf(option,"frontend=%u",&value)==1&&value<=5)front_profile::mode=value;
                if(std::sscanf(option,"issue_test=%u",&value)==1)issues::self_test=value==1;
#endif
                if(std::sscanf(option,"wheel_field=%u",&value)==1&&value<=2)wheel_field=value;
                if(std::sscanf(option,"arch_capture=%u",&value)==1)capture_arch=value==1;
                if(std::sscanf(option,"curb_capture=%u",&value)==1)capture_curb=value==1;
                if(std::sscanf(option,"wheel_crop=%u",&value)==1)crop_wheels=value==1;
                if(std::sscanf(option,"arch_sweep=%u",&value)==1)capture_sweep=value==1;
                if(std::sscanf(option,"contact_capture=%u",&value)==1)capture_contact=value==1;
                if(std::sscanf(option,"audio_settings_test=%u",&value)==1)audio_settings_test=value==1;
                std::sscanf(option,"pause_sequence=%40[UDLRlrXTSP-]",pause_sequence);
                if(std::sscanf(option,"pause_forfeit=%u",&value)==1)pause_forfeit=value==1;
                if(std::sscanf(option,"opposite_side=%u",&value)==1)opposite_side=value==1;
                if(std::sscanf(option,"truck_capture=%u",&value)==1)truck_test=value==1;
                if(std::sscanf(option,"traffic_capture=%u",&value)==1)capture_traffic=value==1;
                if(std::sscanf(option,"impact_car=%u",&value)==1&&value<18)impact_car=int(value);
                if(std::sscanf(option,"sample_car=%u",&value)==1&&value<18)sample_car=int(value);
                if(std::sscanf(option,"by_slice=%u",&value)==1)by_slice=value==1;
                if(std::sscanf(option,"capture_replay=%u",&value)==1)capture_replay=value==1;
                if(std::sscanf(option,"impact_upgrades=%u",&value)==1&&value<8)impact_upgrades=int(value);
                if(std::sscanf(option,"defect_capture=%u",&value)==1)capture_defects=value==1;
                if(std::sscanf(option,"motion_capture=%u",&value)==1)capture_motion=value==1;
                if(std::sscanf(option,"shot_at=%u",&value)==1&&shot_count<10&&value>0&&
                   (!shot_count||value>shot_at[shot_count-1]))shot_at[shot_count++]=value;
                if(std::sscanf(option,"look_begin=%u",&value)==1)look_begin=value;
                if(std::sscanf(option,"look_end=%u",&value)==1)look_end=value;
                if(std::sscanf(option,"full_race=%u",&value)==1)full_race=value==1;
                if(std::sscanf(option,"return_menu=%u",&value)==1)return_menu=value==1;
                if(std::sscanf(option,"laps=%u",&value)==1&&(value==1||value==2))test_laps=value;
#ifdef NFS4_PROJECTED_PRECISION
                if(std::sscanf(option,"native_road=%u",&value)==1)native_road_enabled=value==1;
                if(std::sscanf(option,"native_geometry=%u",&value)==1)native_geometry_enabled=value==1;
                if(std::sscanf(option,"native_scene=%u",&value)==1)race_scene_enabled=value==1;
#endif
            }
        }
        std::fclose(marker);
        if(std::remove(path)!=0){full_race=false;return false;}
        log_line("One-shot device driving test enabled");
        log_line("Road subdivision %s",reference_road_subdivision?"reference":"native");
        if(native_road_enabled)log_line("Native road command path enabled");
        if(native_geometry_enabled)log_line("Native road and car geometry enabled");
#ifdef NFS4_DIRECT_DRAWS
        race_scene_enabled=true;
#endif
        if(race_scene_enabled)log_line("Native race scene enabled");
        if(resident_indices)log_line("Resident mesh indices enabled");
        return true;
    }();
    return enabled&&!track_rejected;
#else
#ifdef NFS4_PROJECTED_PRECISION
    native_road_enabled=std::getenv("NFS4_TRACE_NATIVE_ROAD")!=nullptr;
    native_geometry_enabled=std::getenv("NFS4_TRACE_NATIVE_GEOMETRY")!=nullptr;
#endif
    const auto toggle=[](const char* key){
        const auto* v=std::getenv(key);
        return v&&(v[0]=='0'||v[0]=='1')&&!v[1]?v[0]-'0':-1;
    };
    save_test=toggle("NFS4_TRACE_SAVE_TEST")==1;
    test_weather=toggle("NFS4_TRACE_WEATHER");
    test_night=toggle("NFS4_TRACE_NIGHT");
    test_mirror=toggle("NFS4_TRACE_MIRROR");
    full_race=toggle("NFS4_TRACE_FULL_RACE")==1&&std::getenv("NFS4_TRACE_START");
    return_menu=toggle("NFS4_TRACE_RETURN_MENU")==1;
    truck_test=toggle("NFS4_TRACE_TRUCK_CAPTURE")==1;
    if(truck_test)capture_motion=true;
    capture_traffic=toggle("NFS4_TRACE_TRAFFIC_CAPTURE")==1;
    capture_arch=toggle("NFS4_TRACE_ARCH_CAPTURE")==1;
    capture_curb=toggle("NFS4_TRACE_CURB_CAPTURE")==1;
    capture_sweep=toggle("NFS4_TRACE_ARCH_SWEEP")==1;
    capture_contact=toggle("NFS4_TRACE_CONTACT_CAPTURE")==1;
    audio_settings_test=toggle("NFS4_TRACE_AUDIO_SETTINGS_TEST")==1;
    pause_forfeit=toggle("NFS4_TRACE_PAUSE_FORFEIT")==1;
    if(const char* keys=std::getenv("NFS4_TRACE_PAUSE_SEQUENCE"))
        std::sscanf(keys,"%40[UDLRlrXTSP-]",pause_sequence);
    opposite_side=toggle("NFS4_TRACE_OPPOSITE_SIDE")==1;
    if(const auto* field=std::getenv("NFS4_TRACE_WHEEL_FIELD");field&&(*field=='1'||*field=='2')&&!field[1])
        wheel_field=*field-'0';
    if(const auto* mask=std::getenv("NFS4_TRACE_IMPACT_UPGRADES");mask&&*mask>='0'&&*mask<='7'&&!mask[1])
        impact_upgrades=*mask-'0';
    if(const char* index=std::getenv("NFS4_TRACE_IMPACT_CAR");index&&*index){
        char* end=nullptr;
        const long value=std::strtol(index,&end,10);
        if(end!=index&&!*end&&value>=0&&value<18){
            impact_car=int(value);
            capture_motion=capture_defects=true;
        }
    }
    if(const char *laps=std::getenv("NFS4_TRACE_LAPS");laps&&std::atoi(laps)==1)test_laps=1;
    return std::getenv("NFS4_TRACE_START")!=nullptr;
#endif
}
bool save_test_enabled(){return race_test_enabled()&&save_test;}
bool pause_test_enabled(){return race_test_enabled()&&(*pause_sequence||audio_settings_test);}
bool race_test_pin_geometry(){return race_test_enabled()&&pin_geometry;}
unsigned race_test_geometry_workers(){
    if(!race_test_enabled())return 1;
    return pin_geometry?2:geometry_workers;
}
bool race_test_serial_lists(){return race_test_enabled()&&serial_lists;}
bool race_test_serial_packets(){return race_test_enabled()&&serial_packets;}
bool race_test_resident_indices(){
#ifdef __vita__
    return resident_indices;
#else
    static const bool enabled=std::getenv("NFS4_TRACE_RESIDENT_INDICES")!=nullptr;
    return enabled;
#endif
}
static constexpr u32 race_setup=0x801144a4,player_car=0x80110d0c;
// Select a stock entry while the game constructs the temporary car record.
// Restore the user's menu selection before the rest of the stream is built.
void impact_test_selection(Memory& m,bool begin){
    constexpr u32 selection=0x801158b8+0x5c;
    static int saved=-1;
    const int stock=defect_capture_enabled()?impact_car:
        (motion_capture_enabled()&&full_race_test()?sample_car:-1);
    if(begin&&race_test_enabled()&&stock>=0){
        saved=m.ReadU8(selection);
        m.WriteU8(selection,u8(stock));
        log_line("%s test stock index %d",defect_capture_enabled()?"Impact":"Motion",stock);
    }else if(!begin&&saved>=0){
        m.WriteU8(selection,u8(saved));
        saved=-1;
    }
}
// Only touch the transient FE stream after the game has copied the stock car.
// Do not change the garage, the selected car or the memory card.
void impact_test_upgrades(Memory& m,u32 stream){
    if(impact_upgrades<0||impact_car<0||!race_test_enabled()||!defect_capture_enabled()||
       !stream||!m.mapped_span(stream,0x1b6,false))return;
    m.WriteU8(stream+0x1b5,u8(impact_upgrades));
    log_line("Impact test model %u upgrades %u",unsigned(m.ReadU8(stream+9)),unsigned(m.ReadU8(stream+0x1b5)));
}
void configure_full_race(Memory& m){
    if(!race_test_enabled()||!full_race_test())return;
#if defined(__SWITCH__) || defined(__vita__)
    if(test_rivals>=0){
    // Use the loaded player model for every grid slot. The regular game AI
    // takes over the other cars. Only the player's controls are scripted.
    constexpr u32 first=race_setup+0x3d4;
    m.WriteU32(race_setup+0x18,0);
    m.WriteU32(race_setup+0xbc,1);
    m.WriteU32(race_setup+0x3cc,test_rivals);
    m.WriteU32(race_setup+0x3c4,test_rivals+1);
    m.WriteU32(first+0x54,test_rivals+1);
    for(unsigned i=1;i<=unsigned(test_rivals);++i){
        const u32 dest=first+i*0xb4;
        for(unsigned j=0;j<0xb4;j+=4)m.WriteU32(dest+j,m.ReadU32(first+j));
        m.WriteU32(dest+4,2);
        m.WriteU32(dest+0x54,i);
    }
#ifdef __SWITCH__
    constexpr auto platform="Switch";
#else
    constexpr auto platform="Vita";
#endif
    log_line("%s test grid %u cars, player model %u field %u",platform,unsigned(test_rivals+1),m.ReadU32(first),vblank_count());
    }
#endif
    // Mode 6 exposes Forfeit Race in place of Quit Race. Test cards are
    // selected before automatic loading, independently of the input script.
    if(*pause_sequence&&pause_forfeit&&contact_capture_enabled())m.WriteU32(race_setup,6);
    m.WriteU32(race_setup+4,test_laps);
    if(test_track>=0)m.WriteU32(race_setup+0x3c,(m.ReadU32(race_setup+0x3c)&~15u)|test_track);
    if(test_mirror>=0)m.WriteU32(race_setup+0x2c,test_mirror);
    if(test_weather>=0)m.WriteU32(race_setup+0x48,test_weather);
    if(test_night>=0)m.WriteU32(race_setup+0x54,test_night);
}
void prepare_test_track(Memory& m) {
    if(!race_test_enabled())return;
    // The race overlay reads this selection to initialise both the world and race rules.
    constexpr u32 selection=0x801144a4+0x3c;
    const u32 selected=m.ReadU32(selection);
    if(test_track>=0)m.WriteU32(selection,(selected&~15u)|u32(test_track));
    if(test_mirror>=0)m.WriteU32(race_setup+0x2c,u32(test_mirror));
    log_line("Race mirror %u",m.ReadU32(race_setup+0x2c));
    if(test_weather>=0)m.WriteU32(0x801144a4+0x48,u32(test_weather));
    if(test_night>=0)m.WriteU32(0x801144a4+0x54,u32(test_night));
    log_line("Race weather %u night %u",m.ReadU32(0x801144a4+0x48),m.ReadU32(0x801144a4+0x54));
    log_line("Race track slot %u",m.ReadU32(selection)&15u);
    if(full_race_test())log_line("Full race begin slot %u laps %u mode %u reverse %u",
        m.ReadU32(selection)&15u,m.ReadU32(race_setup+4),m.ReadU32(race_setup),m.ReadU32(race_setup+0x30));
}
#ifdef NFS4_DIRECT_DRAWS
// Follow the track centreline through the same controls as the desktop
// endurance test. Physics, contacts, timers and lap validation stay in-game.
void full_race_driver(Memory& m,u32 car){
    if(!full_race_test()||!car||finish_scene||!Display_RaceActive||car!=m.ReadU32(player_car)||
       m.ReadU32(car+0x390)||m.ReadU32(0x8013e6d8)==2)return;
    const unsigned frame=graphics_scene_number();
    if(frame<30)return;
    const int count=int(m.ReadU32(0x8013dabc)),slice=int16_t(m.ReadU16(car+8));
    const u32 table=m.ReadU32(0x8013dab4);
    if(count<10||count>65535||slice<0||slice>=count||table<0x80010000||!m.mapped_span(table,32u*count,false))return;
#ifdef __vita__
    // Cars can reach the same corner at very different frame counts.
    // Ignore the last slices of the previous lap on the starting grid.
    if(by_slice&&(sampled_slice.load(std::memory_order_relaxed)||slice<count/2))
        sampled_slice.store(unsigned(slice),std::memory_order_relaxed);
#endif
    const int speed=int(std::abs(int64_t(int32_t(m.ReadU32(car+0x420))))>>16);
    const int reach=speed<12?2:speed<25?3:4;
    const int direction=m.ReadU32(race_setup+0x30)?-1:1;
    const u32 next=table+32*((slice+direction*reach+count)%count);
    auto coord=[&](u32 a){return double(int32_t(m.ReadU32(a)))/65536.;};
    double dx=coord(next)-coord(car+0xa0),dz=coord(next+8)-coord(car+0xa8);
    double fx=coord(car+0x108),fz=coord(car+0x110);
    if(fx*fx+fz*fz<.01){fx=coord(car+0x1dc);fz=coord(car+0x1e4);}
    if(truck_capture_enabled()&&frame>720){
        // Pick an oncoming target on the same road, not a preset time.
        for(u32 i=0;i<std::min<u32>(16,m.ReadU32(0x8013dae8));++i){
            const u32 other=m.ReadU32(0x80110ca0+4*i);
            if(!other||other==car||!m.mapped_span(other,0x1e8,false))continue;
            const double x=coord(other+0xa0)-coord(car+0xa0),z=coord(other+0xa8)-coord(car+0xa8);
            const double distance=std::sqrt(x*x+z*z);
            if(distance<3||distance>13||x*fx+z*fz<.78*distance||
               std::abs(coord(other+0xa4)-coord(car+0xa4))>4)continue;
            double ox=coord(other+0x108),oz=coord(other+0x110);
            if(ox*ox+oz*oz<.01){ox=coord(other+0x1dc);oz=coord(other+0x1e4);}
            if(ox*fx+oz*fz>-.45)continue;
            const auto prev=approach_scene.exchange(frame,std::memory_order_relaxed);
            if(frame>prev+12)log_line("Truck approaching scene %u range cm %d",frame,int(distance*100));
            break;
        }
    }
    // Steer toward visible traffic using normal driving inputs only.
    if(traffic_capture_enabled()&&frame>1200){
        double closest=49.;
        for(u32 i=0;i<std::min<u32>(16,m.ReadU32(0x8013dae8));++i){
            const u32 other=m.ReadU32(0x80110ca0+4*i);
            if(!other||other==car||!m.mapped_span(other,0xac,false))continue;
            const double x=coord(other+0xa0)-coord(car+0xa0),z=coord(other+0xa8)-coord(car+0xa8);
            const double distance=std::sqrt(x*x+z*z);
            if(distance>3&&distance<closest&&x*fx+z*fz>.89*distance&&
               std::abs(coord(other+0xa4)-coord(car+0xa4))<4){
                closest=distance;dx=x;dz=z;
            }
        }
    }
    const double angle=std::atan2(fz*dx-fx*dz,fx*dx+fz*dz);
    const int turn=int(std::clamp(angle*200.,-124.,124.));
    const int cruise=test_track==10&&slice>=422&&slice<=517?17:34;
    int target=std::max(7,cruise-int(std::min(std::abs(angle)*24.,18.)));
    static int previous=-1;
    static unsigned last_move=0,reverse_until=0,recover_until=0,attempts=0;
    if(look_test::enabled&&look_test::parked&&frame<=look_test::stationaryEnd){
        last_move=frame;
        m.WriteU8(car+0x43c,0);m.WriteU8(car+0x43d,0);
        m.WriteU32(car+0x44c,0);
        return;
    }
    if(slice!=previous||speed>5){previous=slice;last_move=frame;}
    if(frame>750&&frame>=recover_until&&frame>last_move+125){
        ++attempts;
        reverse_until=frame+std::min(220u,75+35*attempts);
        recover_until=reverse_until+200;
        log_line("Full race recovery scene %u slice %d attempt %u",frame,slice,attempts);
    }
    const bool reversing=m.ReadU8(car+0x442)==0;
    auto input=[&](int throttle,int brake,int steering){
        m.WriteU8(car+0x43c,u8(throttle));m.WriteU8(car+0x43d,u8(brake));
        m.WriteU32(car+0x44c,u32(steering));
    };
    if(contact_capture_enabled()&&capture_curb){
        // Approach the first town on Route Adonf, then cross a kerb
        // under braking with both rear lamp assemblies in view.
        if(frame>=1220&&frame<1390){
            const bool braking=frame>=1244&&frame<1304;
            input(braking?0:240,braking?235:0,opposite_side?-112:112);
            return;
        }
    }else if(contact_capture_enabled()&&frame>=850&&frame<2200){
        input(240,0,frame<920?0:opposite_side?-124:124);
        return;
    }
    if(arch_capture_enabled()&&!curb_capture_enabled()&&wheel_field!=2){
        if(frame>=1050&&frame<1140){input(180,0,124);return;}
        if(frame>=1160&&frame<1250){input(160,0,-124);return;}
    }
    // Deliberate guardrail contact, only in an explicitly requested capture.
    if(defect_capture_enabled()&&!capture_traffic&&!wheel_field&&impact_car>=0&&frame>=2150&&frame<2650){
        input(248,0,frame<2270?60:0);
        return;
    }
    if(frame<reverse_until){
        if(attempts%3==0){
            m.WriteU8(car+0x43e,2);
            input(reversing?0:190,reversing?255:0,attempts%2?-112:112);
        }else{
            m.WriteU8(car+0x43e,0);
            input(reversing?192:0,reversing?0:255,(turn?(turn>0?80:-80):-60)*(attempts%2?1:-1));
        }
        return;
    }
    if(frame<recover_until)target=std::min(target,14);
    if(reversing)m.WriteU8(car+0x43e,2);
    input(speed<target?248:0,speed>target+4?192:0,turn);
}
static bool stats_rendered=false;
void full_race_stats(){if(full_race_test())stats_rendered=true;}
#ifdef __vita__
static unsigned replay_press=0;
#endif
void full_race_frame(Memory& m){
    if(!full_race_test())return;
#ifdef __vita__
    if(replay_press){
        static unsigned saved=0;
        const auto elapsed=vblank_count()-replay_press;
        if(saved<2&&elapsed>=(saved?300u:160u)){
            void capture_transition(const char*);
            capture_transition(saved?"replay-selected":"replay");
            log_line("Replay capture %u after %u fields",++saved,elapsed);
        }
    }
#endif
    const bool stats=stats_rendered;stats_rendered=false;
    if(return_menu&&result_frames==60&&!Display_RaceActive){
        static unsigned menu_frames=0;
        if(++menu_frames==120){
#ifdef NFS4_INDEPENDENT_SIM
            pipeline::acquire();
#endif
            direct::report();
#ifdef __vita__
            void capture_transition(const char*);
            capture_transition("menu");
#endif
            log_line("Full race returned to menu frames %u",menu_frames);
#ifndef __vita__
            std::fflush(nullptr);std::exit(0);
#endif
        }
        return;
    }
    const u32 car=m.ReadU32(player_car),scene=graphics_scene_number();
    if(!car||!scene||!m.mapped_span(car,0x400,false))return;
    const u32 lap=m.ReadU32(car+0x264),state=m.ReadU32(car+0x390);
    static u32 previous_lap=~0u,previous_scene=0;
    if(scene==previous_scene)return;
    previous_scene=scene;
    if(test_rivals>=0&&(scene==120||scene==600||scene==1800)){
        const u32 count=m.ReadU32(0x8013daec);
        unsigned others=0,moving=0;
        for(unsigned i=0;i<count&&i<9;++i){
            const u32 p=m.ReadU32(0x80110cc4+4*i);
            if(!p||p==car||!m.mapped_span(p,0x424,false))continue;
            bool duplicate=false;
            for(unsigned k=0;k<i;++k)if(m.ReadU32(0x80110cc4+4*k)==p)duplicate=true;
            if(duplicate)continue;
            ++others;
            if(m.ReadU32(p+0x420))++moving;
        }
        log_line("Grid check scene %u racers %u opponents %u moving %u",scene,count,others,moving);
    }
    if(lap!=previous_lap||scene%300==0){
        log_line("Full race progress scene %u lap %u slice %u/%u state %u",scene,lap,
                 unsigned(m.ReadU16(car+8)),m.ReadU32(0x8013dabc),state);
        previous_lap=lap;
    }
    if(!finish_scene&&state==2&&scene>30){
        finish_scene=scene;
        log_line("Full race finish scene %u laps %u/%u state %u",scene,lap,m.ReadU32(race_setup+4),state);
    }
    // A deliberate DNF reaches Race Statistics without completing the lap.
    const bool pause_exit=*pause_sequence&&(pause_result==4||pause_result==5);
    if((finish_scene||pause_exit)&&stats&&result_frames<60){
        ++result_frames;
        if(result_frames==1||result_frames==60){
#ifdef NFS4_INDEPENDENT_SIM
            pipeline::acquire();
#endif
            direct::report();
            log_line("Full race results scene %u frames %u",scene,result_frames);
#ifdef __vita__
            if(pause_exit&&result_frames==60){
                void capture_transition(const char*);
                capture_transition("pause-results");
            }
#endif
        }
#ifndef __vita__
        if(!return_menu&&result_frames==60){
#ifdef __SWITCH__
            void stop_audio_output();
            stop_audio_output();
#endif
            std::fflush(nullptr);std::exit(0);
        }
#endif
    }
}
#endif
// The KIL loader also formats the dry GRP name, even for a wet race.
// Only the track loader knows which object and material tables are active.
void select_track_file(Memory& m,u32 address){
    char path[96]{};
    for(unsigned i=0;i<sizeof(path)-1;++i){path[i]=char(m.ReadU8(address+i));if(!path[i])break;}
    race_scene_track=path;
}
void trace_track_path(Memory& m,u32 address) {
    char path[96]{};
    for(unsigned i=0;i<sizeof(path)-1;++i){path[i]=char(m.ReadU8(address+i));if(!path[i])break;}
#ifndef NFS4_DIRECT_DRAWS
    if(const auto* suffix=std::strrchr(path,'.');suffix&&
        (std::strcmp(suffix,".grp")==0||std::strcmp(suffix,".GRP")==0))race_scene_track=path;
#endif
    if(!race_test_enabled())return;
    static char previous[96]{};
    if(std::strcmp(previous,path)!=0){log_line("Race track asset %s",path);std::memcpy(previous,path,sizeof(path));}
}
void refresh_pad(Memory& m) {
#if !defined(__vita__) && !defined(__SWITCH__)
    static const bool net=[](){
        if(const char* s=std::getenv("NFS4_LAN");s&&*s)
            nfs4lan::start(!std::strcmp(s,"host")?nfs4lan::Role::Host:nfs4lan::Role::Join,
                (!std::strcmp(s,"join")||!std::strcmp(s,"host"))?nullptr:s);
        return true;
    }();
    (void)net;
#endif
#ifdef __vita__
    // Defer the one-shot option until normal input polling, after video,
    // logging and the platform services are available.
    if(test_lan[0]){
        nfs4lan::start(!std::strcmp(test_lan,"host")?nfs4lan::Role::Host:nfs4lan::Role::Join,
                       (!std::strcmp(test_lan,"join")||!std::strcmp(test_lan,"host"))?nullptr:test_lan);
        test_lan[0]=0;
    }
#endif
    if(!Display_RaceActive)nfs4lan::step(nfs4lan::Hook::Menu,m);
#if defined(__vita__) || defined(__SWITCH__)
#ifdef __vita__
    poll_vita_pad();
    constexpr char unlock_file[]="ux0:data/nfs4hs/unlock-all";
#else
    poll_switch_pad(!Display_RaceActive||pause_active);
    constexpr char unlock_file[]="sdmc:/switch/nfs4hs/unlock-all";
#endif
    // Hold both shoulders and tap Select in the front end to toggle the roster.
    // The presence of this title-local marker leaves career progression intact.
    static bool loaded=false,held=false;
    if(!loaded){
        auto *file=std::fopen(unlock_file,"rb");
        HighStakesSettings_UnlockAll=file!=nullptr;
        if(file)std::fclose(file);
        loaded=true;
    }
    auto physical=pad_sample(0);
    auto moved=[](u8 axis){return axis<100||axis>155;};
#ifdef __SWITCH__
    // poll_switch_pad still handles Plus + Minus. Keep residual launch
    // input and analog drift out of the one-shot drive and roster shortcut.
    if(full_race_test()){
        physical={};
        set_pad_sample(0,physical);
    }
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    // An explicitly requested, one-shot front-end benchmark must not
    // skip a movie or abandon its scripted menu walk on analog drift.
    if(race_test_enabled()&&(front_profile::mode||save_test)){
        static bool reported=false;
        if(!reported && (physical.buttons!=0xffff || moved(physical.lx) || moved(physical.ly) ||
                        moved(physical.rx) || moved(physical.ry))){
            log_line("Front-end test ignoring physical input");
            reported=true;
        }
        physical={};
        set_pad_sample(0,physical);
    }
#endif
    constexpr u16 chord=(1u<<0)|(1u<<10)|(1u<<11);
    const bool pressed=(physical.buttons&chord)==0;
    if(pressed&&!Display_RaceActive){
        if(!held){
            if(HighStakesSettings_UnlockAll){
                if(std::remove(unlock_file)==0)HighStakesSettings_UnlockAll=false;
            }else if(auto *file=std::fopen(unlock_file,"wb")){
                HighStakesSettings_UnlockAll=std::fclose(file)==0;
            }
            log_line("Unlock all cars and tracks %s",HighStakesSettings_UnlockAll?"on":"off");
        }
        physical.buttons|=chord;
        set_pad_sample(0,physical);
    }
    held=pressed;
    static bool cancelled=false;
    if(pressed||physical.buttons!=0xffff||moved(physical.lx)||moved(physical.ly)||
       moved(physical.rx)||moved(physical.ry))cancelled=true;
    if(cancelled&&full_race&&!test_cancelled){test_cancelled=true;look_test::enabled=false;log_line("Full race cancelled by physical input");}
#else
    constexpr bool cancelled=false;
#endif
    scripted_pad=!cancelled&&race_test_enabled();
    if(scripted_pad){
        PadSample pad;
#ifdef NFS4_DIRECT_DRAWS
        // The first menu can already accept Start on a blank card.
        // Skip movies only until the first rendered menu frame.
        if(save_test&&direct_frame_number()){
            // Drive the actual Options -> Memory Card -> Save menu on
            // isolated cards, including icon loading and overwrite prompt.
            const unsigned frame=direct_frame_number();
            struct Press {unsigned start;u16 mask;};
            constexpr Press presses[]={{80,0x40},{100,0x4000},{195,0x40},{220,0x40},
                {245,0x40},{265,0x4000},{610,0x4000},{806,0x80},{840,0x4000}};
            for(auto p:presses)if(frame-p.start<4&&(p.start<=610||save_test_confirming()))pad.buttons&=~p.mask;
        }
        else
#endif
        if(pause_test_input(pad)){}
#ifdef __vita__
        else if(full_race_test()&&capture_replay&&result_frames==60){
            if(!replay_press)replay_press=vblank_count();
            const auto elapsed=vblank_count()-replay_press;
            if(elapsed>=60&&elapsed<70)pad.buttons&=~0x8000u;
            if(elapsed>=236&&elapsed<247)pad.buttons&=~0x80u;
        }
#endif
        else if(full_race_test()&&return_menu&&result_frames==60){
            if(Display_RaceActive&&vblank_count()%90<10)pad.buttons&=~(1u<<14);
        }
        else if(Display_RaceActive){
            const unsigned scene=graphics_scene_number();
            if(!finish_scene&&(!look_test::parked||scene>look_test::stationaryEnd))pad.buttons&=~(1u<<14);
            if(scene>=210&&scene<225)pad.lx=88;
            if(scene>=235&&scene<250)pad.lx=168;
            // Camera_NextMode ignores input during the opening shot (14).
            // Its length varies with frame rate. Only press Triangle when
            // player zero is actually in a driving view without a body.
            if(scene>=365&&scene<540&&m.ReadU16(0x80110570+0x70)<2&&
               (scene-365)%20<6)
                pad.buttons&=~(1u<<12);
            if(scene>=400&&scene<440)pad.ry=255;
#ifdef __vita__
            if(motion_capture_enabled()&&requested_capture_scene(0)&&scene>=look_begin&&scene<look_end)
                pad.rx=255;
#endif
            if(defect_capture_enabled()){
                if(contact_capture_enabled()&&scene>=820&&scene<2250){
                    pad.rx=capture_curb?128:opposite_side?0:255;
                    pad.ry=capture_curb?128:opposite_side?153:126;
                    if(arch_sweep_enabled()){
                        // Repeat the oblique view as the suspension loads up.
                        const int phase=scene<920?int(scene)-880:int((scene-920)%70)-35;
                        pad.ry=u8(std::clamp(128+3*phase,0,255));
                    }
                }
                else if(arch_capture_enabled()&&scene>=980&&scene<1300){pad.rx=255;pad.ry=136;}
                else if(scene>=1000&&scene<1170)pad.rx=245;
                if(scene>=1810&&scene<1990){pad.rx=184;pad.ry=255;}
            }
        }
#if !defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
        else if(std::getenv("NFS4_TRACE_HOLD_PREVIEW")&&direct_preview_active()){}
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
        else if(front_profile::mode){
            // Allow the opening movies to run in mode 1. Modes 2 to 5 skip
            // directly to the same menu walk for timing comparisons.
            const unsigned frame=direct_frame_number(),tick=vblank_count();
            if(!frame){
                if(front_profile::mode>=2&&tick%120<8)pad.buttons&=~8u;
            }else if(front_profile::mode==5){
                // Reproduce the low-workload music case without hosting a game.
                if(frame>=120&&frame<129)pad.buttons&=~0x10u;
                if(frame>=161&&frame<169)pad.buttons&=~0x4000u;
            }else{
                if(!front_profile::first_press)front_profile::first_press=tick+210;
                // Spend at least ten seconds on the first 3D turntable.
                static unsigned preview_tick=0;
                if(front_profile::wall && !preview_tick){
                    preview_tick=tick;
                    // A long test covers a full 4096-unit rotation and both
                    // expensive ends of the turn at the normal angular rate.
                    front_profile::first_press=tick+(front_profile::mode>=3?3600:600);
                }
                const int elapsed=int(tick-front_profile::first_press);
                if(elapsed>=0&&elapsed%210<8){
                    // Repeat the route in reverse before entering the race.
                    const bool back=front_profile::mode==4&&preview_tick&&elapsed<420;
                    pad.buttons&=~(back?0x1000u:8u);
                }
            }
        }
#endif
        else if(vblank_count()%120<8)pad.buttons&=~8u;
        set_pad_sample(0,pad);
    }
    if (!active) return;
    set_rumble(pause_active?Rumble{}:motors.read(m));
    for (unsigned i=0; i<2; ++i) {
        const u32 p=ports[i];
        if (!p) continue;
        const auto pad=pad_sample(i);
        if(!i)sample_pause_input(pad.buttons);
        m.WriteU8(p,i?0xff:0);
        m.WriteU8(p+1,i?0xff:(analog_mode?0x73:0x41));
        m.WriteU16(p+2,pad.buttons);
        m.WriteU8(p+4,pad.rx); m.WriteU8(p+5,pad.ry);
        m.WriteU8(p+6,pad.lx); m.WriteU8(p+7,pad.ly);
    }
}
void LibPad_PadInitDirect(Cpu& c,Memory&){reset_rumble();analog_mode=false;ports[0]=c.A0; ports[1]=c.A1; c.V0=0;}
void LibPad_PadStartCom(Cpu& c,Memory& m){active=true; refresh_pad(m); c.V0=0;}
void LibPad_PadStopCom(Cpu& c,Memory&){active=false; reset_rumble(); c.V0=0;}
void LibPad_PadGetState(Cpu& c,Memory&){c.V0=(c.A0&0x10)?0:6;}
void LibPad_PadInfoAct(Cpu& c,Memory&){c.V0=static_cast<int32_t>(c.A2)<0?2:1;}
void LibPad_PadInfoMode(Cpu& c,Memory&){
    // SetPads requests the number of modes, then their controller IDs.
    c.V0=0;
    if(c.A0||c.A1!=4)return;
    if(c.A2==~0u)c.V0=2;
    else if(c.A2<2)c.V0=c.A2?7:4;
}
void LibPad_PadSetMainMode(Cpu& c,Memory&){
    c.V0=c.A0==0&&c.A1<2;
    if(c.V0)analog_mode=c.A1==1;
}
void LibPad_PadSetAct(Cpu& c,Memory&){
    c.V0=c.A0==0&&motors.bind(c.A1,c.A2);
    if(!c.A0)set_rumble({});
}
void LibPad_PadSetActAlign(Cpu& c,Memory& m){
    c.V0=c.A0==0&&motors.align(m,c.A1);
    if(!c.A0)set_rumble({});
}
}
