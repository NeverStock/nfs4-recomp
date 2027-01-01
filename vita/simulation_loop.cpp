#ifdef NFS4_INDEPENDENT_SIM
#include "game.hpp"
#include "simulation_loop.hpp"
#include "vehicle_state.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include "race_scene.hpp"
#include <atomic>
#include <cstdlib>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#endif

namespace nfs4vita {
namespace pipeline {
namespace {
// Single producer, single consumer. The simulation owns Cpu, Memory and the
// input clock. The worker owns only the sealed render frame until acquire.
// Reuse of its storage is bounded to one frame, even if the consumer stalls.
Consume task=nullptr;
bool next_scene=false;
unsigned early_frames=0;
unsigned screen=0,frames=0,overlapped=0,updates=0,late=0;
std::atomic<bool> complete{true};
#ifdef __vita__
SceUID ready=-1,retired=-1,worker=-1;
u32 waited=0;
std::atomic<unsigned> submitted{0};
int render_loop(SceSize,void*){
    for(;;){
        if(sceKernelWaitSema(ready,1,nullptr)<0)return -1;
        if(complete.load(std::memory_order_acquire))return 0;
        task();
        submitted.fetch_add(1,std::memory_order_relaxed);
        complete.store(true,std::memory_order_release);
        if(sceKernelSignalSema(retired,1)<0)return -2;
    }
}
void shutdown(){
    acquire();
    sceKernelSignalSema(ready,1);
    sceKernelWaitThreadEnd(worker,nullptr,nullptr);
    sceKernelDeleteThread(worker);
    sceKernelDeleteSema(ready);
    sceKernelDeleteSema(retired);
    ready=retired=worker=-1;
}
bool ensure_worker(){
    if(worker>=0)return true;
    ready=sceKernelCreateSema("View ready",0,0,1,nullptr);
    retired=sceKernelCreateSema("View retired",0,0,1,nullptr);
    if(ready>=0&&retired>=0)
        worker=sceKernelCreateThread("NFS4 renderer",render_loop,0x10000100,192*1024,0,SCE_KERNEL_CPU_MASK_USER_ALL,nullptr);
    if(worker>=0&&sceKernelStartThread(worker,0,nullptr)>=0){
        std::atexit(shutdown);
        log_line("Independent GXM renderer started");
        return true;
    }
    if(worker>=0)sceKernelDeleteThread(worker);
    if(ready>=0)sceKernelDeleteSema(ready);
    if(retired>=0)sceKernelDeleteSema(retired);
    ready=retired=worker=-1;
    return false;
}
#endif
}
#ifdef __vita__
// Producer only. The previous consumer never reads the capture scratch.
// Do not extend ownership for menu, material or already completed work.
bool can_stage_camera(){
    return next_scene&&task&&Display_RaceActive&&!complete.load(std::memory_order_acquire);
}
void prepare(){
    // Start the consumer during track loading. Publication still retries
    // lazily if setup fails or a different entry path skips this preload.
    ensure_worker();
}
#endif
bool pending(){return task!=nullptr;}
void begin_scene(){
    // HUD capture writes into the other pass bank. The next camera can use
    // private scratch until it needs the shared renderer or camera bank.
    if(next_scene)acquire();
#ifdef __vita__
    start_probe();
#endif
    if(task){
        next_scene=true;
        if(!complete.load(std::memory_order_acquire))++early_frames;
    }else{
        reset_race_scene_frame();
        graphics_begin_scene();
    }
}
unsigned displayed(){return screen;}
void acquire(){
    if(!task)return;
#ifdef __vita__
    const bool running=!complete.load(std::memory_order_acquire);
    const u32 begin=running?u32(sceKernelGetProcessTimeWide()):0;
    if(sceKernelWaitSema(retired,1,nullptr)<0||!complete.load(std::memory_order_acquire))
        unavailable("Independent frame retirement");
    if(running){++late;waited+=u32(sceKernelGetProcessTimeWide())-begin;}
#else
    // Keep the reference GLES context on its creating thread. Deliberately
    // delay consumption until after the simulation has changed live memory.
    task();
    complete.store(true,std::memory_order_release);
#endif
    task=nullptr;
    if(next_scene){
        next_scene=false;
        reset_race_scene_frame();
        graphics_begin_scene();
    }
    if(race_test_enabled()&&(frames==1||frames%600==0)&&Display_RaceActive){
        const auto& fleet=simulation::fleet;
        log_line("Simulation pipe frames %u ticks %u concurrent %u updates %u integrated %u poses %u cars %u",
                 frames,fleet.ticks,overlapped,updates,fleet.integrations,fleet.poses,fleet.count);
#ifdef __vita__
        log_line("Renderer retired %u late %u waited us %u",submitted.load(),late,waited);
        SceKernelThreadInfo info{};
        info.size=sizeof(info);
        if(sceKernelGetThreadInfo(worker,&info)>=0)
            log_line("Renderer CPU us %llu HUD overlap %u",static_cast<unsigned long long>(info.runClocks),early_frames);
#endif
    }
}
#ifdef __vita__
// Reuse the render consumer while the producer builds the mirrored model.
// This task has no camera passes and must not advance any frame counters.
bool prepare_materials(Consume consume){
    if(task||!ensure_worker())return false;
    screen=graphics_scene_number();
    task=consume;
    complete.store(false,std::memory_order_release);
    if(sceKernelSignalSema(ready,1)<0)unavailable("Material preparation");
    return true;
}
#endif
void publish(Consume consume){
    if(task)unavailable("Frame still owned by renderer");
    screen=graphics_scene_number();
#ifdef __vita__
    if(!ensure_worker()){consume();return;}
#endif
    seal_passes();
    if(Display_RaceActive)++frames;
    task=consume;
    complete.store(false,std::memory_order_release);
#ifdef __vita__
    if(sceKernelSignalSema(ready,1)<0)unavailable("Independent frame publication");
#endif
}
void reset(){
    acquire();
    simulation::fleet={};
    frames=overlapped=updates=late=early_frames=0;
#ifdef __vita__
    submitted.store(0);waited=0;
#endif
}
}

// The timing source remains the game's input IRQ. There is no render-time
// delta, fabricated input or cap on catch-up steps. Resume the producer
// immediately after handing off the previous scene, including in replays.
void advance_simulation(Cpu& c,Memory& m,bool (*tick)(Cpu&,Memory&)){
    ++pipeline::updates;
    for(;;){
        if(pipeline::pending()&&!pipeline::complete.load(std::memory_order_acquire))
            ++pipeline::overlapped;
        const bool more=tick(c,m);
        simulation::fleet.publish(m);
        if(!more)break;
    }
}
}
#endif
