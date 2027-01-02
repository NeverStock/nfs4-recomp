#include "platform.hpp"
#include "feedback.hpp"
#include "devices.hpp"
#include "game.hpp"
#include "precision.hpp"
#include "projection.hpp"
#include <array>
#ifdef NFS4_PROJECTED_PRECISION
#include "projected_cpu.hpp"
#endif
#include "renderer.hpp"
#include "ground_effects.hpp"
#include <string>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <vector>
#ifdef __vita__
#include "../shared/graphics/display_options.inc"
#include <psp2/display.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/cpu.h>
#include <psp2/power.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#include <atomic>
#include <memory>
#include <cstring>
#include "debugScreen.h"
#if defined(NFS4_VITA_RELEASE)
#include "../../shared/update/menu.hpp"
namespace vita_update { void startup(); const char* check_disc(const char*); void disc_help(const char*); }
namespace nfs4_update_ui { unsigned query(int action,char* version); }
#endif
extern "C" { unsigned int _newlib_heap_size_user=64*1024*1024; unsigned int sceLibcHeapSize=16*1024*1024; }
#else
#include <chrono>
#include <thread>
#endif

namespace nfs4vita {
#ifdef __SWITCH__
void switch_log(const char* self);
bool switch_register_workers();
void switch_log_line(const char*);
void switch_log_flush();
const char* switch_check_disc(const char*);
void switch_disc_error(const char*);
void switch_poll();
void switch_wait();
u32 switch_fields();
#endif
#ifdef NFS4_DIRECT_DRAWS
unsigned direct_frame_number();
void FixedMultiplyReference(Cpu&,Memory&);
void LightMatrixReference(Cpu&,Memory&);
void VectorProductsReference(Cpu&,Memory&);
bool scalar_fixed_product(Cpu&);
bool scalar_vector_products(Cpu&,Memory&);
bool scalar_light_matrix(Cpu&,Memory&);
void MatrixFrameReference(Cpu&,Memory&);
void VectorFrameReference(Cpu&,Memory&);
bool compose_matrices(Cpu&,Memory&);
bool transform_vector(Cpu&,Memory&);
unsigned available_model_iterations(unsigned);
#endif
Cpu *game_cpu=nullptr;
Disc *game_disc=nullptr;
#ifndef __SWITCH__
static FILE *report=nullptr;
#endif
static bool video_ready=false;
#ifdef __vita__
#ifdef NFS4_SYSTEM_CLOCKS
static void configure_game_clocks(){
    log_line("Using system clock profile");
    log_line("Game clocks MHz: CPU %d GPU %d bus %d crossbar %d",scePowerGetArmClockFrequency(),
             scePowerGetGpuClockFrequency(),scePowerGetBusClockFrequency(),scePowerGetGpuXbarClockFrequency());
}
#else
struct ClockRequest {
    int (*get)();int (*set)(int);int requested,original=0;bool changed=false;
};
static ClockRequest clocks[]={
    {scePowerGetArmClockFrequency,scePowerSetArmClockFrequency,444},
    {scePowerGetGpuClockFrequency,scePowerSetGpuClockFrequency,222},
    {scePowerGetBusClockFrequency,scePowerSetBusClockFrequency,222},
    {scePowerGetGpuXbarClockFrequency,scePowerSetGpuXbarClockFrequency,166}
};
static void configure_game_clocks(){
    std::atexit([](){for(auto &c:clocks)if(c.changed&&c.get()==c.requested)c.set(c.original);});
    for(auto &c:clocks){
        c.original=c.get();
        if(c.original>0&&c.original<c.requested)c.changed=c.set(c.requested)>=0;
    }
    log_line("Game clocks MHz: CPU %d GPU %d bus %d crossbar %d",clocks[0].get(),clocks[1].get(),clocks[2].get(),clocks[3].get());
}
#endif
// Storage latency varies widely between Vita memory cards. Keep diagnostics
// and frame timing on separate threads without losing any audit records.
namespace journal {
constexpr unsigned slots=128;
static char lines[slots][256];
static std::atomic<unsigned> head{},tail{};
static std::atomic_flag lock=ATOMIC_FLAG_INIT;
static std::atomic<bool> closing{};
static SceUID thread=-1;
static int write_log(SceSize,void*){
    for(;;){
        const bool done=closing.load(std::memory_order_acquire);
        unsigned pos=tail.load(std::memory_order_relaxed);
        const unsigned end=head.load(std::memory_order_acquire);
        if(pos==end){
            if(done)break;
            sceKernelDelayThread(50000);
            continue;
        }
        while(pos!=end){
            std::fprintf(report,"%s\n",lines[pos%slots]);
            ++pos;
        }
        std::fflush(report);
        tail.store(pos,std::memory_order_release);
    }
    return 0;
}
static void close(){
    if(thread<0)return;
    closing.store(true,std::memory_order_release);
    sceKernelWaitThreadEnd(thread,nullptr,nullptr);
    sceKernelDeleteThread(thread);
    thread=-1;
}
static void start(){
    if(!report)return;
    thread=sceKernelCreateThread("NFS4 journal",write_log,0x10000100,0x8000,0,SCE_KERNEL_CPU_MASK_USER_ALL,nullptr);
    if(thread<0)return;
    if(sceKernelStartThread(thread,0,nullptr)<0){sceKernelDeleteThread(thread);thread=-1;return;}
    std::atexit(close);
}
static void append(const char *line){
    while(lock.test_and_set(std::memory_order_acquire))sceKernelDelayThread(100);
    const unsigned pos=head.load(std::memory_order_relaxed);
    while(pos-tail.load(std::memory_order_acquire)>=slots)sceKernelDelayThread(1000);
    std::memcpy(lines[pos%slots],line,std::strlen(line)+1);
    head.store(pos+1,std::memory_order_release);
    lock.clear(std::memory_order_release);
}
}
#endif
void log_line(const char *fmt, ...) {
    char line[256];
    va_list args;
    va_start(args,fmt);
    std::vsnprintf(line,sizeof(line),fmt,args);
    va_end(args);
#ifdef __vita__
    if(video_ready)psvDebugScreenPrintf("%s\n",line);
    if(journal::thread>=0){journal::append(line);return;}
#endif
#ifdef __SWITCH__
    switch_log_line(line);
#else
    std::puts(line);
    std::fflush(stdout);
    if(report){std::fprintf(report,"%s\n",line);std::fflush(report);}
#endif
}
[[noreturn]] void unavailable(const char *service,u32 detail) {
    // Capture the guest context before the stop line. Tests stop reading
    // the journal as soon as that line appears. Do not touch guest memory.
    if(game_cpu){
        const auto& g=*game_cpu;
        log_line("Guest SP %08x GP %08x V0 V1 %08x %08x A0-A3 %08x %08x %08x %08x",
                 g.SP,g.GP,g.V0,g.V1,g.A0,g.A1,g.A2,g.A3);
        log_line("Guest S0-S7 %08x %08x %08x %08x %08x %08x %08x %08x",
                 g.S0,g.S1,g.S2,g.S3,g.S4,g.S5,g.S6,g.S7);
    }
    log_line("Stopped at %s (%08x), RA %08x",service,unsigned(detail),
             unsigned(game_cpu?game_cpu->RA:0));
#ifdef __SWITCH__
    switch_log_flush();
#endif
#ifdef __vita__
    log_line("Press Circle to close.");
    for(;;) {
        SceCtrlData pad{};
        sceCtrlPeekBufferPositive(0,&pad,1);
        if(pad.buttons&SCE_CTRL_CIRCLE)break;
        sceDisplayWaitVblankStart();
    }
#endif
    std::exit(3);
}
u32 vblank_count() {
#ifdef __SWITCH__
    return switch_fields();
#elif defined(__vita__)
#ifdef NFS4_DIRECT_DRAWS
    return sceDisplayGetVcount()-issues::paused_fields;
#else
    return sceDisplayGetVcount();
#endif
#else
    using namespace std::chrono;
    static auto start=steady_clock::now();
    static const int limit=[](){auto v=std::getenv("NFS4_BOOT_TRACE_SECONDS");return v?std::atoi(v):0;}();
    const auto us=duration_cast<microseconds>(steady_clock::now()-start).count();
    if(limit>0 && us/1000000>=limit)unavailable("host trace time limit");
    return us*60/1000000;
#endif
}
void wait_vblank(){
#ifdef __SWITCH__
    switch_poll();
    switch_wait();
#elif defined(__vita__)
    sceDisplayWaitVblankStart();
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(17));
#endif
}
#ifdef __vita__
struct RaceCapture {
    unsigned index=~0u; // synchronous loading screens have no worker slot
    bool results=false,motion=false,crop=false;
    const char* transition=nullptr;
    std::vector<u32> pixels;
};
constexpr unsigned max_shots=10;
std::atomic<int> capture_result[max_shots]{};
static int save_race_capture(SceSize,void *args){
    std::unique_ptr<RaceCapture> shot(*static_cast<RaceCapture**>(args));
    // For adjacent wheel shots shorten storage stalls without changing
    // the viewport, the simulation or the pixel scale of the readback.
    const unsigned step=shot->results?3:1;
    const unsigned width=shot->crop?560:960/step,height=shot->crop?240:544/step;
    const unsigned start=shot->crop?288*960+200:0;
    const std::string header=shot->crop?"P6\n560 240\n255\n":
        shot->results?"P6\n320 181\n255\n":"P6\n960 544\n255\n";
    std::vector<u8> ppm(header.size()+width*height*3);
    std::memcpy(ppm.data(),header.data(),header.size());
    u8 *out=ppm.data()+header.size();
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
        const u32 pixel=shot->pixels[start+(y*step+step/2)*960+x*step+step/2];
        *out++=u8(pixel);*out++=u8(pixel>>8);*out++=u8(pixel>>16);
    }
    const char *path=shot->results?"ux0:data/nfs4hs/race-results.ppm":
                     shot->index?"ux0:data/nfs4hs/race-b.ppm":"ux0:data/nfs4hs/race-a.ppm";
    char motion_path[64];
    if(shot->transition){
        std::snprintf(motion_path,sizeof(motion_path),"ux0:data/nfs4hs/test-%s.ppm",shot->transition);
        path=motion_path;
    }else if(shot->motion){
        std::snprintf(motion_path,sizeof(motion_path),"ux0:data/nfs4hs/motion-%02u.ppm",shot->index);
        path=motion_path;
    }
    int fd=sceIoOpen(path,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);
    size_t written=0;
    int error=fd<0?fd:-1;
    if(fd>=0){
        while(written<ppm.size()){
            int n=sceIoWrite(fd,ppm.data()+written,ppm.size()-written);
            if(n<=0){error=n<0?n:-1;break;}
            written+=n;
        }
        int closed=sceIoClose(fd);
        if(closed<0){error=closed;written=0;}
    }
    if(shot->transition)log_line("Transition %s readback %u/%u",shot->transition,unsigned(written),unsigned(ppm.size()));
    // Named card screenshots also use a worker. Always retire its slot
    // so the confirmation and result frames can follow the menu frame.
    if(shot->index<max_shots)
        capture_result[shot->index].store(written==ppm.size()?1:error,std::memory_order_release);
    return 0;
}
#endif
#ifdef NFS4_DIRECT_DRAWS
#ifdef __vita__
// The return-to-menu regression run records the actual displayed surfaces.
// It deliberately includes readback and is not a timing benchmark.
void capture_transition(const char* name){
    auto shot=std::make_unique<RaceCapture>();
    shot->transition=name;shot->results=true;
    shot->pixels.resize(960*544);
    if(!graphics_present(shot->pixels.data()))unavailable("transition readback");
    auto* raw=shot.release();
    save_race_capture(sizeof(raw),&raw);
}
#endif
bool return_menu_test();
void present_loading_screen(u32 stage){
#ifdef __SWITCH__
    log_line("Loading stage %u tick %u",stage,vblank_count());
#endif
    if(return_menu_test()){
        log_line("Loading stage %u tick %u",stage,vblank_count());
#ifdef __vita__
        if(stage==1||stage==10){
            capture_transition(stage==1?"loading-start":"loading-end");
            return;
        }
#endif
    }
    present_boot_image();
}
#endif
void read_boot_frame(u32 *,unsigned,unsigned,unsigned);
void present_boot_image(){
#ifdef __SWITCH__
    switch_poll();
    graphics_present();
    static bool first_present=true;
    if(first_present){
        first_present=false;
        switch_log_flush();
    }
#elif defined(__vita__)
    static unsigned screenshots=0,reported=0;
    static SceUID workers[max_shots]{};
    while(reported<screenshots){
        int result=capture_result[reported].load(std::memory_order_acquire);
        if(!result)break;
        if(workers[reported]>=0){
            sceKernelWaitThreadEnd(workers[reported],nullptr,nullptr);
            sceKernelDeleteThread(workers[reported]);
        }
        if(result>0)log_line("Race capture %u, native GPU surface",reported+1);
        else log_line("Race capture %u, file write error %08x",reported+1,unsigned(result));
        ++reported;
    }
    bool motion=false,wanted=false;
#ifdef NFS4_DIRECT_DRAWS
    motion=motion_capture_enabled();
    const char* card_frame=nullptr;
    if(!motion&&screenshots<3&&reported==screenshots&&save_test_enabled()){
        constexpr unsigned at[]={565,780,920};
        constexpr const char* stages[]={"card-menu","save-prompt","save-result"};
        if(direct_frame_number()>=at[screenshots]){
            card_frame=stages[screenshots];
            log_line("Capturing %s",card_frame);
            wanted=true;
        }
    }
    if(motion&&screenshots<max_shots){
        // This opt-in run deliberately synchronizes readback. Never use
        // its frame timings as a performance benchmark.
        static constexpr unsigned menu[]={32,75,130,202};
        static constexpr unsigned drive[]={240,420,760,761,762,763};
        if(full_race_test()){
            static unsigned previous=0;
            const unsigned current=graphics_scene_number();
            const bool near=graphics_traffic_visible(current);
            // Pair adjacent displayed scenes. Leave time for both writers
            // before beginning a new pair, including on traffic-free tracks.
            if(truck_capture_enabled()){
                wanted=(screenshots&1)?current>=previous+5:
                       (reported==screenshots&&current>previous+35&&truck_approaching(current));
            }else if(const unsigned target=requested_capture_scene(screenshots)){
                wanted=capture_progress(current)>=target;
            }else if(contact_capture_enabled()){
                const unsigned hit=test_impact_scene();
                if(!screenshots)wanted=pause_capture_ready();
                else if(screenshots==1)wanted=current>=720;
                else if(screenshots%2)wanted=current>previous;
                else if(arch_sweep_enabled()){
                    // Cars reach the rail at different times. Sample the
                    // steering load, then compression and rebound relative
                    // to the actual hit, including on slower vehicles.
                    if(screenshots==2)wanted=current>=940;
                    else if(screenshots==4)wanted=current>=980;
                    else if(screenshots==6)wanted=hit ? current>=hit+3 : current>=2000;
                    // After a rollover wait for the car to return to the
                    // road. Retain a timeout for unrecoverable crashes.
                    else wanted=current>=previous+32&&
                        (recent_player_contact(current)||current>=previous+220);
                }
                else if(curb_capture_enabled()){
                    constexpr unsigned crossing[]={1190,1271,1305,1360};
                    wanted=current>=crossing[(screenshots-2)/2];
                }
                else if(screenshots==2)wanted=current>=940;
                else if(screenshots==4)wanted=hit?current>=hit+3:current>=2000;
                else wanted=current>=previous+24;
                if(!(screenshots%2))wanted&=reported==screenshots;
            }
            else if(screenshots%2)wanted=current>previous;
            else if(arch_capture_enabled()){
                constexpr unsigned frames[]={760,1040,1100,1150,1210};
                static_assert(max_shots==2*sizeof(frames)/sizeof(*frames));
                const unsigned field=wheel_test_field();
                wanted=reported==screenshots&&current>=frames[screenshots/2];
                if(field&&screenshots>=6){
                    const unsigned start=field==2?1900:1400;
                    wanted=reported==screenshots&&current>=start&&current>=previous+12&&
                        (recent_field_wheel(current)||current>=start+2400);
                }
            }
            else if(defect_capture_enabled()){
                // Match the stick movements in pad.cpp. Prefer an actual
                // contact effect to a timed sample for the final pair.
                constexpr unsigned frames[]={760,1100,1580,1940,2150};
                static_assert(max_shots==2*sizeof(frames)/sizeof(*frames));
                wanted=reported==screenshots&&current>=frames[screenshots/2];
                if(screenshots==4)wanted&=near||current>=1700;
                if(screenshots==8){
                    const bool event=traffic_capture_enabled()?recent_traffic_panel(current):recent_spark(current);
                    wanted&=event||current>=6000;
                }
            }
            else if(reported==screenshots&&current>=760)
                wanted=!screenshots||current>=previous+(near?90u:1600u);
            if(wanted){
                log_line("Drive sample scene %u, multiple car materials %u",current,unsigned(near));
                if(defect_capture_enabled())log_line("Contact effect nearby %u",unsigned(recent_spark(current)));
                if(traffic_capture_enabled())log_line("Traffic panel nearby %u",unsigned(recent_traffic_panel(current)));
                previous=current;
            }
        }else if(!Display_RaceActive&&screenshots<4){
            wanted=direct_frame_number()>=menu[screenshots];
        }else if(Display_RaceActive&&screenshots>=4){
            wanted=graphics_scene_number()>=drive[screenshots-4];
        }
        // Bound peak memory even if the storage device is slower than the GPU.
        wanted&=screenshots-reported<2;
    }
#endif
    if(!motion&&Display_RaceActive&&race_test_enabled())
        wanted=full_race_test()?screenshots==0&&graphics_results_ready():
                                 screenshots<2&&graphics_scene_number()>=(screenshots?420u:140u);
    if(wanted){
        auto shot=std::make_unique<RaceCapture>();
        shot->motion=motion;
#ifdef NFS4_DIRECT_DRAWS
        shot->transition=card_frame;
#endif
        workers[screenshots]=-1;
        if(motion)log_line("Visual frame %u: menu %u scene %u",screenshots,
#ifdef NFS4_DIRECT_DRAWS
                           direct_frame_number(),
#else
                           0u,
#endif
                           graphics_scene_number());
        shot->results=full_race_test()&&!motion;
#ifdef NFS4_DIRECT_DRAWS
        shot->crop=motion&&screenshots>=2&&wheel_crop_enabled();
#endif
        shot->index=screenshots;shot->pixels.resize(960*544);
        if(graphics_present(shot->pixels.data())){
            RaceCapture *raw=shot.release();
            int thread=sceKernelCreateThread("NFS4 capture writer",save_race_capture,0x10000100,0x8000,0,SCE_KERNEL_CPU_MASK_USER_ALL,nullptr);
            if(thread>=0&&sceKernelStartThread(thread,sizeof(raw),&raw)>=0)workers[screenshots]=thread;
            else{
                if(thread>=0)sceKernelDeleteThread(thread);
                save_race_capture(sizeof(raw),&raw);
            }
            ++screenshots;
            return;
        }
    }
    if(graphics_present())return;
    static bool initialized=false;
    if(!initialized){if(psvDebugScreenInit()<0)unavailable("guest display allocation");initialized=true;}
    SceDisplayFrameBuf fb{}; fb.size=sizeof(fb);
    if(sceDisplayGetFrameBuf(&fb,SCE_DISPLAY_SETBUF_NEXTFRAME)<0 || !fb.base ||
       fb.pixelformat!=SCE_DISPLAY_PIXELFORMAT_A8B8G8R8)unavailable("display framebuffer");
    read_boot_frame(static_cast<u32*>(fb.base),fb.pitch,fb.width,fb.height);
#else
    static const char *capture=std::getenv("NFS4_TRACE_FRAME");
    static u32 next=0;
    static const char *selected=std::getenv("NFS4_TRACE_SCENE");
    static const bool series=selected&&std::strchr(selected,',');
    static char* end=nullptr;
    static unsigned wanted=selected?unsigned(std::strtoul(selected,&end,10)):0;
    static bool captured=false;
    unsigned frame=graphics_scene_number();
#ifdef NFS4_DIRECT_DRAWS
    if(std::getenv("NFS4_TRACE_MENU_FRAME")){
        frame=direct_frame_number();
    }
#endif
    if(!capture || (wanted?(captured||frame!=wanted):vblank_count()<next)){
        graphics_present();return;
    }
    next=vblank_count()+120;captured=true;
    if(wanted)log_line("Host capture at frame %u",wanted);
    static std::vector<u32> pixels(960*544);
    static std::vector<unsigned char> rgb(pixels.size()*3);
    if(!graphics_present(pixels.data()))read_boot_frame(pixels.data(),960,960,544);
    for(size_t i=0;i<pixels.size();++i)for(unsigned c=0;c<3;++c)rgb[3*i+c]=u8(pixels[i]>>(8*c));
    std::string path=capture;
    if(series)path+="-"+std::to_string(wanted)+".ppm";
    auto *f=std::fopen(path.c_str(),"wb");
    if(!f)unavailable("opening host capture");
    std::fprintf(f,"P6\n960 544\n255\n");
    const bool complete=std::fwrite(rgb.data(),1,rgb.size(),f)==rgb.size();
    if(std::fclose(f)||!complete)unavailable("writing host capture");
    if(wanted&&end&&*end==','){
        const auto following=unsigned(std::strtoul(end+1,&end,10));
        if(following<=wanted)unavailable("host scene list must increase");
        wanted=following;
        captured=false;
    }else if(wanted&&std::getenv("NFS4_TRACE_STOP_AFTER_CAPTURE")){
#ifdef NFS4_DIRECT_DRAWS
        direct::report();
#endif
        log_line("Host capture complete");
        std::exit(0);
    }
#endif
}
#ifdef NFS4_PROJECTED_PRECISION
namespace PgxpMemory { void Store(u32,const PgxpValue&,u32); bool integer_half(u32,int16_t); }
bool shade_road(Cpu&,Memory&);
void RoadShadingReference(Cpu&,Memory&);
namespace PgxpGte { PgxpValue& Data(int); }
static bool check_scene_depth(Memory& m){
    constexpr u32 address=0x801f1780;
    const u32 xy=PgxpGte::PackXy(42,75);
    for(float z:{100.f,1000.f}){
        PgxpGte::PushVertex(42.25f,75.5f,z,xy,12,0);
        store_ground_projection(14,address,xy);
        PgxpValue p{};
        if(!PgxpMemory::TryProjected(address,xy,p)||!p.SurfaceDecal||p.DepthOwner||
           p.WorldDepthScale!=1.f||p.WorldDepthBias!=(z==100?4.f:16.f))return false;
        store_ground_projection(14,address,xy+1);
        if(PgxpMemory::TryProjected(address,xy,p))return false;
    }
    Vertex quad[4]{};
    for(unsigned i=0;i<4;++i){
        quad[i].x=float(i&1);quad[i].y=float(i>>1);
        quad[i].decal=true;quad[i].inv_depth=quad[i].q=i<2?.01f:.02f;
    }
    adjust_ground_depth(quad,4);
    if(std::abs(quad[0].inv_depth-.0102f)>1.e-7f||ground_slope(quad[0],quad[0],quad[2])!=0)return false;
    const auto before=quad[0].inv_depth;
    quad[2].decal=false;
    adjust_ground_depth(quad,4);
    return quad[0].inv_depth==before;
}
static bool check_screen_fifo(){
    u32 words[3]={};
    for(int i=0;i<15;++i){
        words[0]=words[1];words[1]=words[2];words[2]=PgxpGte::PackXy(7*i,25-i);
        PgxpGte::PushVertex(7*i+.125f,25-i+.75f,100.f+i,words[2],i+1,1.f);
        if(i<2)continue;
        for(unsigned k=0;k<3;++k){
            const auto& screen=PgxpGte::screen(k);
            if(screen.Value!=words[k]||screen.Transform!=int(i+k-1)||
               screen.X!=7.f*(i+int(k)-2)+.125f||screen.Z!=100.f+i+int(k)-2)return false;
            if(PgxpGte::Data(12+k).Value!=words[k])return false;
        }
        auto& alias=PgxpGte::Data(15);
        if(alias.Value!=words[2])return false;
        alias.Value^=1;
        if(PgxpGte::screen(2).Value!=words[2]||PgxpGte::Data(14).Value!=words[2])return false;
    }
    return true;
}
bool emit_road_face(Cpu&,Memory&,bool);
void RoadFace3Reference(Cpu&,Memory&);
void RoadFace4Reference(Cpu&,Memory&);
static bool check_face_export(Memory& m){
    constexpr u32 base=0x801f4000,stack=base,state=base+64,source=state+320,packet=source+64;
    for(unsigned n=0;n<16;++n){
        const bool quad=n&1;
        struct Result{Cpu cpu{};u32 general=0;std::array<u32,13> words{};std::array<u8,13> tags{};};
        auto run=[&](bool fast,Result& result){
            for(unsigned i=0;i<512;i+=4){m.WriteU32(base+i,0x81928713u+i*971u+n);projection_tags::word(base+i)=0;}
            m.WriteU32(stack+16,quad?source+48:state);m.WriteU32(stack+20,state);
            for(unsigned i=0;i<4;++i){
                u32 a=source+16*i,xy=(100+17*i)|((145-23*i)<<16);
                m.WriteU32(a+8,xy);
                PgxpValue v{};v.Value=v.ProjectedWord=xy;v.X=100.f+17*i+.375f;v.Y=145.f-23*i+.25f;
                v.Z=255+i;v.Flags=0x1010101;v.Transform=3+i;v.WorldDepthScale=.25f;v.Count=115+i;
                if((n>>1)&(1u<<(i%3)))PgxpMemory::Store(a+8,v,xy);
            }
            projection_tags::regs={};
            Cpu& c=result.cpu;c.SP=stack;c.A0=packet;c.A1=source;c.A2=source+16;c.A3=source+32;
            if(fast){if(!emit_road_face(c,m,quad))return false;}
            else (quad?RoadFace4Reference:RoadFace3Reference)(c,m);
            result.general=projection_tags::regs.general;
            for(unsigned i=0;i<13;++i){
                u32 address=packet+4*i;
                result.words[i]=m.ReadU32(address);result.tags[i]=projection_tags::word(address);
                if(result.tags[i]){
                    PgxpValue v{};
                    if(!PgxpMemory::TryProjected(address,result.words[i],v)||
                       v.X!=int16_t(result.words[i])+.375f||v.Y!=int16_t(result.words[i]>>16)+.25f||
                       v.Z!=255+v.Transform-3||v.Count!=115u+v.Transform-3)return false;
                }
            }
            return true;
        };
        Result a{},b{};
        if(!run(false,a)||!run(true,b)||std::memcmp(&a.cpu,&b.cpu,sizeof(Cpu))||a.general!=b.general||
           a.words!=b.words||a.tags!=b.tags)return false;
    }
    Cpu alias{};alias.SP=stack;alias.A0=alias.A1=source;alias.A2=source+16;alias.A3=source+32;
    if(emit_road_face(alias,m,false))return false;
    projection_tags::regs={};
    return true;
}
static bool check_fifo_export(Memory& m){
    constexpr u32 dest=0x801f4450;
    for(unsigned stride:{4u,8u,12u}){
        u32 words[3];
        for(unsigned i=0;i<3;++i){
            words[i]=PgxpGte::PackXy(-27+int(i)*6,65-int(i)*11);
            PgxpGte::PushVertex(-27.f+6*i+.125f,65.f-11*i+.375f,40.f+i,words[i],2+i,.25f);
        }
        for(unsigned i=0;i<3;++i)Gte_Write(12+i,words[i]);
        for(unsigned i=0;i<7;++i){m.WriteU32(dest+4*i,0x55555555);projection_tags::word(dest+4*i)=0;}
        if(!store_fifo_triangle(m,dest,stride))return false;
        for(unsigned i=0;i<7;++i){
            u32 address=dest+4*i,word=m.ReadU32(address),index=4*i/stride;
            if((4*i)%stride||index>=3){if(word!=0x55555555||projection_tags::word(address))return false;continue;}
            PgxpValue v{};
            if(word!=words[index]||!PgxpMemory::TryProjected(address,word,v)||v.Z!=40.f+index||
               v.Transform!=int(2+index)||v.X!=-27.f+6*index+.125f||v.WorldDepthScale!=.25f)return false;
        }
        Gte_Write(13,words[1]^1u);
        if(store_fifo_triangle(m,dest,stride))return false;
        Gte_Write(13,words[1]);PgxpGte::Data(13).Value^=1u;
        if(store_fifo_triangle(m,dest,stride))return false;
    }
    return true;
}
bool select_road_material(Cpu&,Memory&);
bool write_road_texture(Cpu&,Memory&);
void RoadMaterialOrderReference(Cpu&,Memory&);
void RoadTextureReference(Cpu&,Memory&);
static bool check_road_material(Memory& m){
    constexpr u32 state=0x801f3b80,quad=state+0x130,record=quad+8,material=record+16,packet=material+16,far_table=0x8013eaa4u;
    constexpr u32 palette_row=0x8012236cu+32;
    const auto saved_far=m.ReadU32(far_table);
    std::array<u16,16> saved_palette{};
    for(unsigned i=0;i<saved_palette.size();++i){
        saved_palette[i]=m.ReadU16(palette_row+2*i);
        m.WriteU16(palette_row+2*i,u16(0x200u+3*i));
    }
    bool ok=true;
    for(unsigned n=0;n<32;++n){
        auto run=[&](bool fast,Cpu& c,auto& result){
            for(unsigned i=0;i<0x1a0;i+=4){m.WriteU32(state+i,0x672bbf21u+i*n);projection_tags::word(state+i)=0;}
            m.WriteU32(far_table,37);m.WriteU32(state+0x94,n&1?0xfeaed271:730);
            m.WriteU32(state+0xec,n&2?37:0x81u);m.WriteU32(state+0xfc,record);
            m.WriteU16(state+0xdc,n&4?20:950);m.WriteU8(state+0x10e,n&8?1:0);
            m.WriteU16(state+0xde,u16(n&3));
            m.WriteU16(quad+2,0xffe1);m.WriteU8(quad+1,3);m.WriteU32(record+12,material);
            projection_tags::regs={};c={};c.S0=state;c.A2=quad;c.S4=n&1?0:8;
            if(fast){if(!select_road_material(c,m))return false;}
            else RoadMaterialOrderReference(c,m);
            result[0]=c.S2;result[1]=c.S3;result[2]=c.V0;
            c.V0=12;c.S1=packet;c.S2=material;
            if(n&16){
                m.WriteU32(material,0xffff1234);
                m.WriteU16(material+10,1);
            }
            if(fast){if(!write_road_texture(c,m))return false;}
            else RoadTextureReference(c,m);
            for(unsigned i=0;i<0x1a0;i+=4)result[3+i/4]=m.ReadU32(state+i);
            return true;
        };
        Cpu a{},b{};std::array<u32,107> x{},y{};
        ok&=run(false,a,x)&&run(true,b,y)&&x==y&&!std::memcmp(&a,&b,sizeof(Cpu));
    }
    m.WriteU32(material,0xffff1234);Cpu c{};c.S0=state;c.S1=packet;c.S2=material;
    projection_tags::word(state+0xdc)=1;
    ok&=!write_road_texture(c,m);
    projection_tags::word(state+0xdc)=0;
    c.S1=material;ok&=!write_road_texture(c,m);
    for(unsigned i=0;i<0x1a0;i+=4)m.WriteU32(state+i,0);
    m.WriteU32(far_table,saved_far);
    for(unsigned i=0;i<saved_palette.size();++i)m.WriteU16(palette_row+2*i,saved_palette[i]);
    return ok;
}
void ModelNormalsReference(Cpu&,Memory&);
void ModelPositionsReference(Cpu&,Memory&);
static bool check_model_vertices(Memory& m){
    constexpr unsigned count=13;
    constexpr u32 cache=0x801f3900,src=0x801f3b02,out=cache+0xd0;
    for(unsigned i=0;i<3*count;++i)m.WriteU16(src+2*i,u16(0x8131u+0xf257u*i));
    Cpu seed{};
    seed.S1=cache;seed.A3=src;seed.A1=src+4;seed.T3=seed.T1=UINT32_MAX;
    for(int i=0;i<8;++i)Gte_WriteControl(i,0x81b34825u+0x2ab36e17u*i);
    for(bool normals:{false,true}){
        seed.T2=count;seed.T0=normals?cache+0x9c:out;
        seed.T1=normals?cache+0xac:UINT32_MAX;seed.A2=out+(normals?7:4);
        auto run=[&](bool fast,Cpu& c,auto& result){
            c=seed;projection_tags::regs={};
            for(unsigned i=0;i<0x140;i+=4){m.WriteU32(cache+i,0x87346109u-i);projection_tags::word(cache+i)=0;}
            if(fast){
                geometry::model_vertices(c,m,c.T2,normals?c.T3:c.T1,10,normals);
                if(c.T2>=count)return false;
            }
            if(normals)ModelNormalsReference(c,m);else ModelPositionsReference(c,m);
            unsigned j=0;
            for(unsigned i=0;i<0x140;i+=4)result[j++]=m.ReadU32(cache+i);
            for(int i=0;i<32;++i)result[j++]=Gte_Read(i);
            result[j]=Gte_ReadControl(31);
            return true;
        };
        Cpu original{},native{};std::array<u32,113> a{},b{};
        if(!run(false,original,a)||!run(true,native,b)||a!=b||std::memcmp(&original,&native,sizeof(Cpu)))return false;
        // Force an aliased destination or tagged input. Both must decline unchanged.
        for(bool alias:{false,true}){
            Cpu c=seed;
            if(alias){c.A3=out;c.A1=out+4;}else projection_tags::word(src)=1;
            const Cpu before=c;
            geometry::model_vertices(c,m,c.T2,normals?c.T3:c.T1,10,normals);
            projection_tags::word(src)=0;
            if(std::memcmp(&c,&before,sizeof(Cpu)))return false;
        }
    }
    for(unsigned i=0;i<0x140;i+=4)m.WriteU32(cache+i,0);
    for(unsigned i=0;i<3*count;++i)m.WriteU16(src+2*i,0);
    return true;
}
static bool check_car_triangle(Memory& m){
    constexpr u32 base=0x801f31c0;
    const unsigned vertices[]={2,0,1};
    for(unsigned i=0;i<6;++i)m.WriteU32(base+i*4,0x95a72a41u*i+0xf1112043u);
    struct Result {
        std::array<u32,32> registers{};
        std::array<PgxpValue,6> inputs{};
        std::array<float,9> screen{};
        u32 flags{};
    };
    constexpr u32 cache=0x1f800000,table=cache+0xd0,model=base+32,record=base+64;
    const u32 saved_cursor=m.ReadU32(cache+4),saved_limit=m.ReadU32(cache+8);
    std::array<u32,6> saved_vertices{};
    m.WriteU32(cache+4,1234);m.WriteU32(cache+8,2468);m.WriteU32(model+24,record-36);
    for(unsigned i=0;i<6;++i){saved_vertices[i]=m.ReadU32(table+4*i);m.WriteU32(table+4*i,m.ReadU32(base+4*i));}
    for(unsigned i=0;i<3;++i)m.WriteU8(record+3+i,vertices[i]);
    auto run=[&](unsigned native,Result& out){
        for(int i=0;i<4;++i){Gte_Write(0,0);Gte_Write(1,200);Gte_Rtps(12,false,.25f);}
        if(native==2 || native==3){
            geometry::ModelFace face;
            const bool projected=native==3 ? geometry::project_menu_face(m,model,36,face)
                                           : geometry::project_model_face(m,model,36,face);
            if(!projected||face.record!=record||face.limit!=2468)return false;
            for(unsigned i=0;i<3;++i)if(face.vertex[i]!=cache+8*vertices[i])return false;
        }else if(native==1){
            if(!geometry::load_car_triangle(m,base+16,base,base+8))return false;
        }else{
            for(unsigned i=0;i<6;++i){
                u32 address=base+8*vertices[i/2]+4*(i&1);
                u32 value=m.ReadU32(address);
                Gte_Write(i,value);projection_tags::clear_coprocessor(i,value);
            }
            Gte_Rtpt(12,false,native==4?0.f:.25f);
        }
        for(unsigned i=0;i<32;++i)out.registers[i]=Gte_Read(i);
        for(unsigned i=0;i<6;++i)out.inputs[i]=PgxpGte::Data(i);
        unsigned n=0;
        for(const auto* v:{&PgxpGte::screen(0),&PgxpGte::screen(1),&PgxpGte::screen(2)}){
            out.screen[n++]=v->X;out.screen[n++]=v->Y;out.screen[n++]=v->Z;
        }
        out.flags=Gte_ReadControl(31);return true;
    };
    Result original{},fast{},indexed{},again{};
    bool ok=run(0,original)&&run(1,fast)&&run(2,indexed)&&run(2,again);
    for(const auto* result:{&indexed,&again})ok &= result->flags==original.flags&&result->registers==original.registers&&result->screen==original.screen;
    ok &= original.flags==fast.flags&&original.registers==fast.registers&&original.screen==fast.screen;
    for(unsigned i=0;i<6;++i){
        const auto& a=original.inputs[i];const auto& b=fast.inputs[i];
        const u32 word=m.ReadU32(base+8*vertices[i/2]+4*(i&1));
        ok &= a.Value==word&&b.Value==word&&b.X==float(int16_t(word))&&b.Y==float(int16_t(word>>16))&&
              a.Flags==b.Flags&&b.Flags==0x101&&b.Z==0&&b.Transform==0;
        const auto& v=indexed.inputs[i];
        ok &= v.Value==b.Value&&v.Flags==b.Flags&&v.X==b.X&&v.Y==b.Y&&v.Z==b.Z&&v.Transform==b.Transform;
    }
    // Compare the turntable against the zero-scale RTPT on both the
    // first projection and the cached replay of the same face.
    ok &= run(4,original)&&run(3,indexed)&&run(3,again);
    for(const auto* result:{&indexed,&again})
        ok &= result->flags==original.flags && result->registers==original.registers &&
              result->screen==original.screen;
    geometry::ModelFace face;
    m.WriteU32(cache+4,2468);ok&=!geometry::project_model_face(m,model,36,face);
    ok&=!geometry::project_menu_face(m,model,36,face);
    m.WriteU32(cache+4,1234);projection_tags::word(table+20)=1;
    ok&=!geometry::project_model_face(m,model,36,face);
    ok&=!geometry::project_menu_face(m,model,36,face);projection_tags::word(table+20)=0;
    for(unsigned i=0;i<6;++i)m.WriteU32(table+4*i,saved_vertices[i]);
    m.WriteU32(cache+4,saved_cursor);m.WriteU32(cache+8,saved_limit);
    projection_tags::word(base+20)=1;
    ok &= !geometry::load_car_triangle(m,base+16,base,base+8);
    projection_tags::word(base+20)=0;
    for(unsigned i=0;i<6;++i)m.WriteU32(base+4*i,0);
    return ok;
}
bool interpolate_road_vertex(Cpu&,Memory&);
void RoadVertexMidpointReference(Cpu&,Memory&);
static bool check_order_packets(Memory& m){
    constexpr u32 start=0x801f3580,cursor=start,index=start+4,base=start+8;
    bool ok=true;
    for(u32 packet:{start,start+16,start+32})for(u32 bucket:{start,start+16,start+32})for(u32 size:{32u,52u}){
        const u32 tag=((size/4)-1)<<24;
        auto run=[&](bool native,u32& p,u32& t,u32& h){
            for(unsigned i=0;i<48;i+=4)m.WriteU32(start+i,0xa255ffffu+31*i);
            m.WriteU32(cursor,packet);m.WriteU32(index,3);m.WriteU32(base,bucket-12);
            if(native)ok&=build_order_packet(m,cursor,index,base,size,tag,p,t,h);
            else{
                p=m.ReadU32(cursor);t=m.ReadU32(base)+(m.ReadU32(index)<<2);
                m.WriteU32(cursor,p+size);h=(m.ReadWordLeft(p+size,t+2)>>8)|tag;
                m.WriteU32(p,h);m.WriteWordLeft(t+2,p<<8);
            }
            std::array<u32,12> out{};
            for(unsigned i=0;i<out.size();++i)out[i]=m.ReadU32(start+4*i);
            return out;
        };
        u32 a,b,c,x,y,z;
        auto expected=run(false,a,b,c);auto actual=run(true,x,y,z);
        ok&=expected==actual&&a==x&&b==y&&c==z;
    }
    for(unsigned i=0;i<48;i+=4)m.WriteU32(start+i,0);
    return ok;
}
static bool check_midpoint(Memory& m){
    constexpr u32 base=0x801f3500;
    const u32 dests[]={base,base+4,base+16,base+32};
    bool ok=true;
    for(u32 dest:dests)for(unsigned pattern:{0u,1u,127u,255u}){
        auto run=[&](bool native,Cpu& c){
            for(unsigned i=0;i<48;++i)m.WriteU8(base+i,u8(i*43+pattern));
            for(unsigned i=0;i<48;i+=4)projection_tags::word(base+i)=0;
            c={};c.A0=dest;c.A1=base;c.A2=base+16;
            if(native)ok&=interpolate_road_vertex(c,m);else RoadVertexMidpointReference(c,m);
            std::array<u8,48> bytes{};
            for(unsigned i=0;i<48;++i)bytes[i]=m.ReadU8(base+i);
            return bytes;
        };
        Cpu a{},b{};auto expected=run(false,a);auto actual=run(true,b);
        ok&=expected==actual&&!std::memcmp(&a,&b,sizeof(a));
    }
    for(unsigned i=0;i<48;i+=4)m.WriteU32(base+i,0);
    return ok;
}
static bool check_road_shading(Memory& m){
    constexpr u32 cache=0x801f3200,sp=cache+0x180,packet=cache+0x220,table=cache+0x2c0,ptr=0x8013db0c;
    const u32 previous_table=m.ReadU32(ptr);
    m.WriteU32(ptr,table);
    for(unsigned i=0;i<16;++i)m.WriteU32(table+4*i,0x94423701u*i+0x8154b793u);
    bool ok=true;
    for(int index:{-1,3,8}){
        m.WriteU16(cache+0xd8,u16(index));
        unsigned n=0;for(int off:{0x1e,0x26,0x36,0x2e})m.WriteU16(sp+off,++n);
        auto run=[&](bool fast,Cpu& c){
            CpuPrecisionGuard restore;
            projection_tags::regs={};
            c={};c.S0=cache;c.S1=packet;c.SP=sp;c.A1=0x12345;c.A2=0x98765;
            for(int i=0;i<3;++i){Gte_WriteControl(21+i,11+i*27);Gte_Write(20+i,0);projection_tags::clear_coprocessor(20+i,0);}
            m.WriteU32(sp+0x54,1250);
            for(unsigned i=0;i<4;++i){m.WriteU32(sp+0x58+4*i,0xaabbccdd);m.WriteU32(packet+4+12*i,0xaabbccdd);}
            if(fast)ok&=shade_road(c,m);else RoadShadingReference(c,m);
            std::array<u32,41> out{};unsigned j=0;
            for(unsigned i=0;i<4;++i){out[j++]=m.ReadU32(sp+0x58+4*i);out[j++]=m.ReadU32(packet+4+12*i);}
            for(unsigned i=0;i<32;++i)out[j++]=Gte_Read(i);
            out[j]=Gte_ReadControl(31);return out;
        };
        Cpu reference{},native{};auto a=run(false,reference),b=run(true,native);
        ok&=a==b&&!std::memcmp(&reference,&native,sizeof(Cpu));
    }
    m.WriteU32(ptr,previous_table);
    for(unsigned i=0;i<0x300;i+=4){m.WriteU32(cache+i,0);projection_tags::word(cache+i)=0;}
    return ok;
}
static bool check_midpoint_projection(){
    constexpr unsigned controls[]={0,1,2,3,4,5,6,7,24,25,26,27,28};
    std::array<u32,13> saved{};
    for(unsigned i=0;i<saved.size();++i)saved[i]=Gte_ReadControl(controls[i]);
    struct Result {std::array<u32,33> words;float x,y,z;double camera_y;};
    auto evaluate=[&](unsigned i,bool native){
        const int x[]={-32768,32767,-7,456},y[]={93,-32768,32767,0},z[]={-32768,0,1,128,32767,1025};
        Gte_WriteControl(0,4096);Gte_WriteControl(1,0);Gte_WriteControl(2,4096);
        Gte_WriteControl(3,0);Gte_WriteControl(4,4096);
        for(int r=5;r<=7;++r)Gte_WriteControl(r,r==7&&(i&16)?37:0);
        Gte_WriteControl(24,(i&1)?0x7fffff00u:0x21332u);Gte_WriteControl(25,(i&1)?0x80000000u:0x7031au);
        Gte_WriteControl(26,(i&4)?0:119+(i&3));Gte_WriteControl(27,(i&2)?0x8000:44);Gte_WriteControl(28,0xb0040711u);
        for(unsigned j=0;j<4;++j){Gte_Write(0,j);Gte_Write(1,20+j);Gte_Rtps(12,false);}
        Gte_Write(0,PgxpGte::PackXy(x[i%4],y[i%4]));Gte_Write(1,u16(z[i%6]));
#ifdef NFS4_INDEPENDENT_SIM
        if(i>=64){
            // Shared Z and H across pairs, differing offsets, rotations,
            // depth saturation, near clipping and non-planar fallbacks.
            const u32 depths[]={0,12,127,32767,65536,0x7fffffff,0x80000000,0xffffffff};
            Gte_WriteControl(0,0x08000dbbu);Gte_WriteControl(1,0xf8000000u);
            Gte_WriteControl(2,0x00000dbbu);Gte_WriteControl(3,(i&128)?2:0);
            Gte_WriteControl(5,(i&8)?0x7fffffff:37);
            Gte_WriteControl(6,(i&8)?0x80000000u:91);
            Gte_WriteControl(7,depths[(i>>1)&7]);
            Gte_WriteControl(26,(i&32)?0:155);
            Gte_Write(1,(i&16)?31:0);
            if(native)geometry::project_lamp_vertex();else Gte_Rtps(12,false);
        }else
#endif
        if(native)geometry::project_subdivision_midpoint();else Gte_Rtps(12,false);
        Result r{};for(unsigned j=0;j<32;++j)r.words[j]=Gte_Read(j);
        const auto& v=PgxpGte::screen(2);
        r.words[32]=Gte_ReadControl(31);r.x=v.X;r.y=v.Y;r.z=v.Z;r.camera_y=geometry::ProjectedCameraY;
        return r;
    };
    bool ok=true;
#ifdef NFS4_INDEPENDENT_SIM
    constexpr unsigned cases=192;
#else
    constexpr unsigned cases=64;
#endif
    for(unsigned i=0;i<cases;++i){
        const auto a=evaluate(i,false),b=evaluate(i,true);
        ok&=a.words==b.words&&a.x==b.x&&a.y==b.y&&a.z==b.z&&a.camera_y==b.camera_y;
    }
    for(unsigned i=0;i<saved.size();++i)Gte_WriteControl(controls[i],saved[i]);
    return ok;
}
bool road_quad_rejected(Cpu&,Memory&);
bool RoadQuadCullReference(Cpu&,Memory&);
static bool check_road_quad(Memory& m){
    constexpr u32 area=0x801f2000, cache=area+0x100, quad=area+0x240, base=area+0x280, sp=area+0x400;
    Cpu seed{};seed.SP=sp;seed.S0=cache;seed.T4=quad;
    m.WriteU32(cache+0xe0,base);m.WriteU32(cache+0xf4,0x001dfffau);m.WriteU32(cache+0xf8,0xffffffd9u);
    m.WriteU32(quad+2,0x02000103);
#ifdef NFS4_WIDE_MESH_PROJECTION
    constexpr u32 position=area+0x450,camera=area+0x460;
    const int origin[]={-6,29,-39};
    for(unsigned i=0;i<3;++i){
        m.WriteU32(position+4*i,u32(origin[i]));
        m.WriteU32(camera+4*i,0);
    }
    TrackGeometry_SetMeshOrigin(m,position,camera,0);
    // This fixture compares the 16-bit path only where both inputs fit.
    constexpr int first_y=32000;
#else
    constexpr int first_y=32758;
#endif
    for(unsigned i=0;i<4;++i){
        m.WriteU32(base+8*i,PgxpGte::PackXy(-13+int(i)*17,first_y-int(i)*22000));
        m.WriteU32(base+8*i+4,0xa7320000u+3+i*223);
    }
    auto run=[&](bool native,Cpu& c,auto& result,PgxpValue& screen){
        for(int i=0;i<4;++i){Gte_Write(0,0);Gte_Write(1,256);Gte_Rtps(12,false,4);}
        for(int i=0;i<4;++i){
            for(int k=0;k<3;++k)m.WriteU32(cache+0x98+16*i+4*k,0xdeadbeef);
            m.WriteU32(sp+0x18+8*i,0xdeadbeef);m.WriteU32(sp+0x1c+8*i,0xdeadbeef);
        }
        m.WriteU32(sp+0x40,0xdeadbeef);
        c=seed;int corner=0;
        if(native){if(!ProjectRoadQuad(c,m,corner,4))return false;}
        else ProjectRoadQuadReference(c,m,corner,4);
        unsigned j=0;
        for(int i=0;i<4;++i){
            for(int k=0;k<3;++k)result[j++]=m.ReadU32(cache+0x98+16*i+4*k);
            result[j++]=m.ReadU32(sp+0x18+8*i);result[j++]=m.ReadU32(sp+0x1c+8*i);
        }
        for(int i=0;i<32;++i)result[j++]=Gte_Read(i);
        result[j++]=Gte_ReadControl(31);
        return corner==4&&PgxpMemory::TryProjected(sp+0x40,m.ReadU32(sp+0x40),screen);
    };
    Cpu reference{},native{};std::array<u32,53> a{},b{};PgxpValue pa{},pb{};
    // Reproduce a mixed track-offset word: dZ is integral and its adjacent
    // half still holds a fractional value from an older projection.
    PgxpValue shadow{};shadow.X=-39;shadow.Y=-1.125f;shadow.Z=95;
    shadow.Flags=0x01000101;shadow.Value=m.ReadU32(cache+0xf8);
    PgxpMemory::Store(cache+0xf8,shadow,shadow.Value);
    projection_tags::word(cache+0xf8)=1;
    bool ok=PgxpMemory::integer_half(cache+0xf8,-39)&&!PgxpMemory::integer_half(cache+0xfa,-1);
    ok=ok&&run(false,reference,a,pa)&&run(true,native,b,pb);
    shadow.X-=.25f;
    PgxpMemory::Store(cache+0xf8,shadow,shadow.Value);
    projection_tags::word(cache+0xf8)=1;
    int corner=0;
    ok=ok&&!ProjectRoadQuad(seed,m,corner,4)&&corner==0;
    projection_tags::word(cache+0xf8)=0;
    // Compare each exit of the original frustum test, including signed wrap
    // when negating the most-negative X and the register values on return.
    u32 random=7257;
    for(unsigned n=0;n<128;++n){
        for(unsigned i=0;i<4;++i){
            random=random*1664525u+1013904223u;
            u32 x=n==0?0x80000000u:random;
            random=random*1664525u+1013904223u;
            m.WriteU32(cache+0x98+16*i,x);m.WriteU32(cache+0xa0+16*i,random);
        }
        Cpu original=seed,fast=seed;
        const bool culled=RoadQuadCullReference(original,m);
        ok=ok&&road_quad_rejected(fast,m)==culled&&fast.V0==original.V0&&fast.V1==original.V1;
    }
#ifdef NFS4_WIDE_MESH_PROJECTION
    TrackGeometry_ClearMeshOrigin();
#endif
    for(unsigned off=0;off<0x480;off+=4)m.WriteU32(area+off,0);
    return ok&&std::memcmp(&reference,&native,sizeof(Cpu))==0&&a==b&&
           pa.X==pb.X&&pa.Y==pb.Y&&pa.Z==pb.Z&&pa.WorldDepthScale==pb.WorldDepthScale;
}
#endif
namespace geometry { void Rtpt(int,bool,float); void Dpcs(int,bool); void Dpct(int,bool); }
static bool self_check(Cpu& c, Memory& m) {
    const int operands[]={0,65536,-65536,32768,INT32_MIN,INT32_MAX,1234567};
    for(int a:operands)for(int b:operands){
        c.A0=a;c.A1=b;nfs4_fixedmult(c,m);
        if(c.V0!=u32((int64_t(a)*b+32768)>>16))return false;
    }
    Gte_WriteControl(0,4096); Gte_WriteControl(2,4096); Gte_WriteControl(4,4096);
    Gte_WriteControl(26,128);
    Gte_Write(0,PgxpGte::PackXy(5,7)); Gte_Write(1,256);
    Gte_Rtps(12,false,1);
    const auto& pv=PgxpGte::screen(2);
    if(pv.X!=2.5f||pv.Y!=3.5f||pv.Z!=256||pv.Value!=Gte_Read(14))return false;
    PgxpCpu_Swc2(14,0x1f800010,pv.Value);
    PgxpValue copy{};
    bool passed=PgxpMemory::TryProjected(0x1f800010,pv.Value,copy) && copy.X==pv.X && copy.Transform==pv.Transform;
    // A projected word can pass through GPRs and a mirrored RAM address. A
    // later scalar write with identical integer bits must still discard it.
    PgxpCpu_Lw(8,0x1f800010,pv.Value);
    PgxpCpu_Move(9,8,pv.Value);
    PgxpCpu_Sw(9,0x80000440,pv.Value);
    passed &= PgxpMemory::TryProjected(0xa0000440,pv.Value,copy) &&
              copy.X==pv.X && copy.Y==pv.Y && copy.Z==pv.Z;
    PgxpCpu_Const(9,pv.Value);
    PgxpCpu_Sw(9,0x80000440,pv.Value);
    passed &= !PgxpMemory::TryProjected(0xa0000440,pv.Value,copy);
#ifdef NFS4_PROJECTED_PRECISION
    PgxpCpu_Invalidate(10);
    {
        CpuPrecisionGuard restore;
        PgxpCpu_Move(10,8,pv.Value);
        PgxpCpu_Const(8,pv.Value);
        passed &= !projection_tags::regs.has(8)&&projection_tags::regs.has(10);
    }
    PgxpCpu_Sw(8,0x80000440,pv.Value);
    passed &= projection_tags::regs.has(8)&&!projection_tags::regs.has(10)&&
              PgxpMemory::TryProjected(0x80000440,pv.Value,copy)&&copy.X==pv.X&&copy.Y==pv.Y;
#endif
    PgxpCpu_Invalidate(8);PgxpCpu_Invalidate(9);
    // Compare an interleaved road-vertex sequence, including FIFO history,
    // saturation, depth cue and subpixel outputs, against full RTPS.
    struct Outputs {
        std::array<u32,17> words;
        float x,y,z;
    };
    auto sequence=[&](bool cached){
        std::array<Outputs,6> results{};
        for(int k=0;k<4;++k){Gte_Write(0,0);Gte_Write(1,256);Gte_Rtps(12,false,1);}
        const int coords[][3]={{3,7,200},{-97,42,250},{3,7,200},{32000,-32000,1},{-97,42,250},{3,7,200}};
        for(int i=0;i<6;++i){
            Gte_WriteControl(27,i>=4?83:77);Gte_WriteControl(28,0x1234);
            Gte_Write(0,PgxpGte::PackXy(coords[i][0],coords[i][1]));Gte_Write(1,coords[i][2]);
            if(cached)geometry::TrackRtps(1);else Gte_Rtps(12,false,1);
            auto& r=results[i];unsigned j=0;
            for(int reg:{8,9,10,11,12,13,14,15,16,17,18,19,24,25,26,27})r.words[j++]=Gte_Read(reg);
            r.words[j]=Gte_ReadControl(31);
            r.x=PgxpGte::screen(2).X;r.y=PgxpGte::screen(2).Y;r.z=PgxpGte::screen(2).Z;
        }
        return results;
    };
    // Repeated car vertices can occupy any of the three RTPT slots. Include
    // clipped vertices and changing depth cues.
    auto triplets=[&](bool cached) {
        std::array<Outputs,12> result{};
        for(int t=0;t<4;++t){Gte_Write(0,0);Gte_Write(1,256);Gte_Rtps(12,false,1);}
        for(unsigned i=0;i<result.size();++i){
            const int x[]={32767,-400,17,-7},y[]={-32768,92,-41,76},z[]={1,400,220,330};
            for(unsigned j=0;j<3;++j){
                const auto n=(i+j)&3;
                Gte_Write(2*j,PgxpGte::PackXy(x[n],y[n]));Gte_Write(2*j+1,z[n]);
            }
            if(i==3||i==6)Gte_WriteControl(0,Gte_ReadControl(0));
            Gte_WriteControl(27,i<7?75:i<10?151:0x8000u);
            Gte_WriteControl(28,i&1?0x7fffffffu:0x80000000u);
            if(cached)Gte_Rtpt(12,false,.25f);else geometry::Rtpt(12,false,.25f);
            auto& r=result[i];unsigned j=0;
            for(int reg:{8,9,10,11,12,13,14,15,16,17,18,19,24,25,26,27})r.words[j++]=Gte_Read(reg);
            r.words[j]=Gte_ReadControl(31);
            r.x=PgxpGte::screen(0).X;r.y=PgxpGte::screen(1).Y;r.z=PgxpGte::screen(2).Z;
        }
        return result;
    };
    const auto reference_tri=triplets(false),native_tri=triplets(true);
    for(unsigned i=0;i<native_tri.size();++i)passed &= native_tri[i].words==reference_tri[i].words&&
        native_tri[i].x==reference_tri[i].x&&native_tri[i].y==reference_tri[i].y&&native_tri[i].z==reference_tri[i].z;
    const auto full=sequence(false),cached=sequence(true);
    for(unsigned i=0;i<full.size();++i)passed &= full[i].words==cached[i].words&&
        full[i].x==cached[i].x&&full[i].y==cached[i].y&&full[i].z==cached[i].z;
#ifdef NFS4_PROJECTED_PRECISION
    passed &= check_road_quad(m);
    passed &= check_midpoint_projection();
#ifndef NFS4_DIRECT_DRAWS
    passed &= check_road_shading(m);
    passed &= check_car_triangle(m);
    passed &= check_order_packets(m);
    passed &= check_road_material(m);
    passed &= check_face_export(m)&&check_fifo_export(m);
#endif
    passed &= check_midpoint(m);
    passed &= check_screen_fifo();
    passed &= check_scene_depth(m);
    passed &= check_model_vertices(m);
#ifdef NFS4_DIRECT_DRAWS
    {
        constexpr u32 base=0x801f2500;
        CpuPrecisionGuard preserve;
        auto& tags=projection_tags::regs;
        bool exact=true;
        u32 seed=0x7fffffffu;
        auto random_word=[&](){return seed=seed*1664525u+1013904223u;};
        for(unsigned pass=0;pass<128;++pass){
            Cpu ref{};
            ref.A0=random_word();ref.A1=random_word();
            if(!pass){ref.A0=0x80000000u;ref.A1=0xffffffffu;}
            Cpu fast=ref;
            tags={};FixedMultiplyReference(ref,m);
            tags={};exact&=scalar_fixed_product(fast)&&!std::memcmp(&fast,&ref,sizeof(ref));
            for(unsigned i=0;i<24;++i){
                m.WriteU32(base+i*4,random_word());projection_tags::word(base+i*4)=0;
            }
            ref.S2=base;ref.S3=base+12;ref.SP=base+48;ref.A2=base;
            auto compare=[&](auto original,auto optimized){
                fast=ref;
                u32 save[12],expected[12];
                auto* stack=m.mapped_span(ref.SP,48,true);
                std::memcpy(save,stack,sizeof(save));
                tags={};original(ref,m);
                std::memcpy(expected,stack,sizeof(expected));
                std::memcpy(stack,save,sizeof(save));
                tags={};exact&=optimized(fast,m)&&!std::memcmp(&fast,&ref,sizeof(ref))&&
                              !std::memcmp(expected,stack,sizeof(expected));
            };
            compare(VectorProductsReference,scalar_vector_products);
            ref.A0=base+12;
            compare(LightMatrixReference,scalar_light_matrix);
        }
        for(unsigned i=0;i<24;++i)m.WriteU32(base+i*4,0);
        // Check full call frames as well as the inner products. Include
        // in-place transforms and the temporary stack visible to the caller.
        {
            std::array<u32,44> before{},expected{};
            auto* block=m.mapped_span(base,sizeof(before),true);
            auto* marks=&projection_tags::word(base);
            unsigned matrices=0;
            for(unsigned i=0;i<48;++i){
                for(auto& x:before)x=random_word();
                before[i%9]=i&1?0x80000000u:0x7fffffffu;
                for(bool matrix:{false,true}){
                    if(matrix&&available_model_iterations(24)<24)continue;
                    Cpu ref{};
                    ref.A0=base;ref.A1=base+36;ref.A2=base+(i%3)*36;
                    ref.SP=base+sizeof(before);ref.RA=random_word();
                    ref.S0=random_word();ref.S1=random_word();ref.S2=random_word();
                    ref.S3=random_word();ref.S4=random_word();
                    Cpu fast=ref;
                    auto reset=[&](){
                        std::memcpy(block,before.data(),sizeof(before));
                        std::memset(marks,0,before.size());tags={};
                    };
                    reset();
                    (matrix?MatrixFrameReference:VectorFrameReference)(ref,m);
                    std::memcpy(expected.data(),block,sizeof(expected));
                    const auto ref_tags=tags;
                    reset();
                    const bool ran=(matrix?compose_matrices:transform_vector)(fast,m);
                    exact&=ran&&!std::memcmp(&ref,&fast,sizeof(ref))&&
                           !std::memcmp(expected.data(),block,sizeof(expected))&&
                           ref_tags.general==tags.general&&ref_tags.special==tags.special;
                    if(matrix)++matrices;
                }
            }
            std::memset(block,0,sizeof(before));
            std::memset(marks,0,before.size());
            exact&=matrices>0;
            log_line("CPU complete transforms: %u matrices, 48 vectors, %s",matrices,exact?"matched":"FAILED");
        }
        log_line("CPU fixed point, transform and lighting checks %s",exact?"passed":"FAILED");
        passed&=exact;
    }
#endif
    {
        constexpr u32 base=0x801f2500;
        Cpu ref{};
        ref.T7=base;ref.T2=base+4;ref.S0=base+8;ref.A1=base;ref.T3=12;ref.A2=base+16;ref.T4=20;
        for(unsigned i=0;i<6;++i)m.WriteU32(base+i*4,0x7fffffffu+i*0x31fdef4bu);
        Cpu fast=ref;
        PgxpCpu_Const(5,ref.A1);PgxpCpu_Const(11,ref.T3);PgxpCpu_Const(12,ref.T4);
        MatrixProductsReference(ref,m);
        passed &= TryMatrixProducts(fast,m)&&std::memcmp(&fast,&ref,sizeof(ref))==0;
        for(unsigned i=0;i<6;++i)m.WriteU32(base+i*4,0);
    }
    for(u32 denom:{0u,3u,0x7fffffffu,0xffffffffu})for(u32 hi:{1u,0x80000000u,0xffffffffu}){
        Cpu ref{};ref.A0=0xb0551123u;ref.A1=hi;ref.A2=denom;
        Cpu fast=ref;
        PgxpCpu_Const(4,ref.A0);PgxpCpu_Const(5,ref.A1);PgxpCpu_Const(6,ref.A2);
        DivideReference(ref,m);
        passed &= TryScalarDivide(fast,m)&&std::memcmp(&fast,&ref,sizeof(ref))==0;
    }
#endif
    for(u32 fog:{0u,123u,4096u,0x8000u,0x7fffu}){
        for(u32 far:{0u,0x1234u,0x80000000u,0x7fffffffu}){
            for(int variant=0;variant<4;++variant){
                auto colours=[&](bool native){
                    Gte_Write(6,0x8ec23809);Gte_Write(8,fog);
                    for(int i=0;i<3;++i){Gte_WriteControl(21+i,far+i*1021);Gte_Write(20+i,0x12437891u*i+0x291b8efdu);}
                    const bool limit=(variant&1)!=0;
                    if(variant&2){if(native)Gte_Dpct(12,limit);else geometry::Dpct(12,limit);}
                    else{if(native)Gte_Dpcs(12,limit);else geometry::Dpcs(12,limit);}
                    std::array<u32,10> out{};unsigned j=0;
                    for(int reg:{9,10,11,20,21,22,25,26,27})out[j++]=Gte_Read(reg);
                    out.back()=Gte_ReadControl(31);return out;
                };
                passed &= colours(false)==colours(true);
            }
        }
    }
    for(int i=0;i<3;++i){Gte_WriteControl(21+i,0);Gte_Write(20+i,0);}
    Gte_Write(6,0);
    // Leave the boot ROM the same machine state as a fresh process.
    for(int reg:{0,1,8,9,10,11,12,13,14,16,17,18,19,24,25,26,27})Gte_Write(reg,0);
    for(int reg:{0,2,4,26,27,28,31})Gte_WriteControl(reg,0);
    PgxpGpu::Reset();
    PgxpMemory::Init(0x200000);
    PgxpGte::screen(0)=PgxpGte::screen(1)=PgxpGte::screen(2)={};
    c={};
    return passed;
}
}

int main(int argc,char **argv){
    using namespace nfs4vita;
#ifdef __SWITCH__
    switch_log(argc>0?argv[0]:nullptr);
    const char *image="sdmc:/switch/nfs4hs/disc.bin";
    static Disc disc;
    DiscFile boot{};
    const char* problem=switch_check_disc(image);
    if(problem||!disc.open(image)||!disc.find("SLUS_008.26",boot)){
        if(!problem)problem="Cannot read the US boot file.";
        log_line("%s %s",problem,image);
        switch_log_flush();
        switch_disc_error(problem);
        return 2;
    }
#elif defined(__vita__)
    sceIoMkdir("ux0:data/nfs4hs",0777);
#ifdef NFS4_VITA_RELEASE
    vita_update::startup();
    nfs4_set_update_provider(&nfs4_update_ui::query);
#endif
    report=std::fopen("ux0:data/nfs4hs/startup.log","w");
    nfs4::graphics::load_graphics("ux0:data/nfs4hs/graphics.cfg");
    const auto& opts=nfs4::graphics::display;
    log_line("Vita graphics rev 9 ui=%d menu=%d hud=%d movies=%d stretch=%d linear=%d",
             opts.smooth_ui,opts.stretch_menu,opts.wide_hud,opts.smooth_movies,
             opts.stretch_movies,opts.linear_3d);
    const auto& race=nfs4::graphics::race_options;
    log_line("Vita race settings: HD %d AA %u draw %u fog %u max rivals %d",
             opts.hd_ui,opts.aa,race.draw,race.fog,race.max_rivals);
    const char *image="ux0:data/nfs4hs/disc.bin";
#ifdef NFS4_VITA_RELEASE
    static Disc disc;
    DiscFile boot{};
    const char* problem=vita_update::check_disc(image);
    if(problem||!disc.open(image)||!disc.find("SLUS_008.26",boot)){
        if(!problem)problem="Cannot read the US boot file.";
        log_line("%s %s",problem,image);
        vita_update::disc_help(problem);
        return 2;
    }
#endif
#else
    if(argc!=2)return 2;
    const char *image=argv[1];
#endif
    log_line("Starting video");
#ifdef __SWITCH__
    switch_log_flush();
#endif
    graphics_init();
#ifdef __SWITCH__
    if(!switch_register_workers())unavailable("Switch worker cleanup registration");
    switch_log_flush();
#endif
#ifdef __vita__
    configure_game_clocks();
    journal::start();
#endif
    log_line("Need for Speed 4: High Stakes - native port");
    static Devices bus;
    static Memory memory(bus);
    bus.connect(memory);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    issues::init(memory);
#endif
#if !defined(__SWITCH__) && !defined(NFS4_VITA_RELEASE)
    static Disc disc;
#endif
    Cpu cpu{};
    game_cpu=&cpu; game_disc=&disc;
    PgxpMemory::Init(0x200000);
    if(!self_check(cpu,memory))unavailable("native arithmetic / PGXP self-check");
    log_line("Race arithmetic and subpixel geometry checks passed.");
#if defined(__SWITCH__) || defined(NFS4_VITA_RELEASE)
    if(!disc.load_boot(memory,cpu))unavailable("reading US game image");
#else
    if(!disc.open(image)||!disc.load_boot(memory,cpu))unavailable("reading US game image");
#endif
    if(!check_trace_track(disc))return 2;
    log_line("Starting recompiled SLUS_008.26 at 801D0404");
#ifdef __SWITCH__
    switch_log_flush();
#endif
    Dispatcher_Call(cpu,memory,0x801d0404);
    unavailable("return from game entry");
}
