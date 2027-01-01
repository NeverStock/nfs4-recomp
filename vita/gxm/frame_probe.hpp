#pragma once
// Included by renderer_gxm.cpp only. The static SDL GXM driver owns the
// context, display queue and flip callback. Trace those exact operations.
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include "simulation_profile.hpp"

extern "C" {
int __real_sceGxmInitialize(const SceGxmInitializeParams*);
int __real_sceGxmEndScene(SceGxmContext*,const SceGxmNotification*,const SceGxmNotification*);
int __real_sceGxmDisplayQueueAddEntry(SceGxmSyncObject*,SceGxmSyncObject*,const void*);
}

namespace nfs4vita::frame_probe {
// All times are in microseconds on the process clock. Differences between
// successive 32-bit readings are unsigned. No file I/O during measurement.
struct Fence {u32 submit,vertex,fragment;};
struct Row {
    u32 scene,begin,render;
    Fence mesh,screen;
    u32 enqueue,returned,present_tick,callback,flipped,flip_tick;
    u32 cpu,world,cars,commands;
    u32 stages[simulation_profile::Count],steps,scheduler_cpu,skid_quads;
};
static_assert(sizeof(Row)==27*4);
constexpr unsigned chunk=512,limit=65536,slots=32;
static Row* blocks[limit/chunk]{};
static SceGxmDisplayQueueCallback* original=nullptr;
struct FrontRow {
    unsigned seq,frame,kind,begin,returned,tick,flipped,groups,decoded,decode,blit,wall;
    std::atomic<bool> ready{false};
};
static FrontRow front_rows[32];
static FrontRow* current_front=nullptr;
static unsigned front_head=0,front_tail=0;
static void front_begin(unsigned frame,unsigned kind){
    using namespace front_profile;
    if(front_head-front_tail>=32)return;
    auto& r=front_rows[front_head%32];
    r.seq=++front_head;r.frame=frame;r.kind=kind;
    r.groups=groups;r.decoded=decoded;r.decode=decode_us;r.blit=blit_us;r.wall=wall;
    decode_us=blit_us=0;
    current_front=&r;r.begin=front_profile::now();
}
static void front_done(){
    if(current_front)current_front->returned=front_profile::now();
    current_front=nullptr;
    while(front_tail!=front_head){
        auto& r=front_rows[front_tail%32];
        if(!r.ready.load(std::memory_order_acquire))break;
        log_line("Front %u %u %u %u %u %u %u %u %u %u %u %u",
                 r.seq,r.frame,r.kind,r.begin,r.returned,r.tick,r.flipped,r.groups,r.decoded,r.decode,r.blit,r.wall);
        r.ready.store(false,std::memory_order_relaxed);
        ++front_tail;
    }
}
struct Flip {
    alignas(4) u8 bytes[8]; // VITA_GXM_DisplayData from SDL 2.32
    Row* row;
    FrontRow* front;
};
struct Job {
    Fence* result;
    SceGxmNotification vertex,fragment;
};
static Job jobs[slots];
static SDL_sem* ready=nullptr;
static std::atomic<unsigned> retired{0},callbacks{0},faults{0};
static unsigned produced=0;
static volatile unsigned* region=nullptr;
static Fence* next=nullptr;
static Row* sending=nullptr;
static bool stopped=false;
static u32 now(){return u32(sceKernelGetProcessTimeWide());}

static void flip(const void* payload){
    auto* call=static_cast<const Flip*>(payload);
    Row* row=call->row;
    if(row)row->callback=now();
    original(call->bytes);
    if(auto* r=call->front){
        r->flipped=now();r->tick=sceDisplayGetVcount();
        r->ready.store(true,std::memory_order_release);
    }
    if(row){
        row->flipped=now();
        row->flip_tick=sceDisplayGetVcount();
        ++callbacks;
    }
}

// No sceGxmFinish or notification wait on the producer. The observer
// records when each vertex and fragment fence becomes visible to the CPU.
static int observe(void*){
    for(unsigned seq=0;;++seq){
        if(SDL_SemWait(ready)!=0){++faults;return 1;}
        const auto& job=jobs[seq%slots];
        if(!job.result)return 0;
        if(sceGxmNotificationWait(&job.vertex)<0)++faults;
        job.result->vertex=now();
        if(sceGxmNotificationWait(&job.fragment)<0)++faults;
        job.result->fragment=now();
        retired.store(seq+1,std::memory_order_release);
    }
}
static SDL_Thread* observer=nullptr;
static Row* row(unsigned id){
    if(stopped||!id||id>limit)return nullptr;
    auto& block=blocks[(id-1)/chunk];
    if(!block)block=static_cast<Row*>(std::calloc(chunk,sizeof(Row)));
    return block?block+(id-1)%chunk:nullptr;
}
static void begin(unsigned id){
    if(stopped||!full_race_test())return;
    if(id==1){
        region=sceGxmGetNotificationRegion();
        ready=SDL_CreateSemaphore(0);
        if(ready&&region)observer=SDL_CreateThreadWithStackSize(observe,"NFS4 GPU fences",32768,nullptr);
        log_line("Frame probe observer %u callback %u",unsigned(observer!=nullptr),unsigned(original!=nullptr));
        if(!observer||!original)++faults;
    }
    if(auto* r=row(id)){r->scene=id;r->begin=now();}
}
static void mark_mesh(unsigned id){
    if(full_race_test())if(auto* r=row(id))if(!r->mesh.submit)next=&r->mesh;
}
static void screen(unsigned id){
    sending=row(id);
    if(sending){sending->render=now();next=&sending->screen;}
}
static void snapshot_work(Row& r){
    SceKernelThreadInfo info{};
    info.size=sizeof(info);
    if(sceKernelGetThreadInfo(sceKernelGetThreadId(),&info)<0)++faults;
    r.cpu=u32(info.runClocks);
    uint64_t work[3];race_work_snapshot(sceKernelGetProcessTimeWide(),work);
    r.world=u32(work[0]);r.cars=u32(work[1]);r.commands=u32(work[2]);
    std::copy_n(simulation_profile::elapsed,simulation_profile::Count,r.stages);
    r.steps=simulation_profile::steps;
    r.scheduler_cpu=simulation_profile::scheduler_cpu;
    r.skid_quads=simulation_profile::skid_quads;
}
static Row* staged=nullptr;
static void stage(unsigned id){
    if(full_race_test()&&(staged=row(id)))snapshot_work(*staged);
}
static void complete(u32 time,unsigned tick){
    if(!sending)return;
    sending->returned=time;sending->present_tick=tick;
    if(sending==staged)staged=nullptr;
    else snapshot_work(*sending);
    sending=nullptr;next=nullptr;
}
static void finish(unsigned count){
    if(stopped)return;
    stopped=true;
    sceGxmDisplayQueueFinish();
    for(int i=0;i<2000&&retired.load(std::memory_order_acquire)!=produced;i++)SDL_Delay(1);
    if(observer&&retired.load(std::memory_order_acquire)==produced){
        jobs[produced%slots].result=nullptr;
        SDL_SemPost(ready);SDL_WaitThread(observer,nullptr);SDL_DestroySemaphore(ready);
    }else if(observer){
        log_line("Frame trace aborted, retired %u of %u",retired.load(),produced);
        return;
    }else ++faults;
    if(count>limit||callbacks.load()!=count||simulation_profile::clock_error)++faults;
    unsigned written=0;
    int fd=sceIoOpen("ux0:data/nfs4hs/frame-times.bin",SCE_O_TRUNC|SCE_O_WRONLY|SCE_O_CREAT,0666);
    if(fd>=0){
        for(unsigned i=0;i<count&&i<limit&&blocks[i/chunk];i+=chunk){
            const auto bytes=std::min(chunk,count-i)*sizeof(Row);
            if(sceIoWrite(fd,blocks[i/chunk],bytes)!=int(bytes)){++faults;break;}
            written+=bytes;
        }
        if(sceIoClose(fd)<0)++faults;
    }else ++faults;
    log_line("Frame trace rows %u bytes %u fences %u callbacks %u errors %u",
             count,written,produced,callbacks.load(),faults.load());
}
}

extern "C" int __wrap_sceGxmInitialize(const SceGxmInitializeParams* params){
    using namespace nfs4vita::frame_probe;
    if(!params||(!nfs4vita::full_race_test()&&!nfs4vita::front_profile::mode)||!params->displayQueueCallback||
       params->displayQueueCallbackDataSize!=sizeof(Flip::bytes))return __real_sceGxmInitialize(params);
    auto copy=*params;
    original=copy.displayQueueCallback;
    copy.displayQueueCallback=flip;
    copy.displayQueueCallbackDataSize=sizeof(Flip);
    return __real_sceGxmInitialize(&copy);
}

#ifdef NFS4_INDEPENDENT_SIM
namespace nfs4vita::frame_probe {
// Keep SDL's normal queue through loads, camera cuts and the starting grid.
// Once the producer has stayed inside its budget for five seconds, retire
// the previous flip before enqueuing another. No sleep or extra submission.
// Fall back immediately on a long frame or sustained pressure.
struct DisplayPacing {
    u32 returned=0;
    unsigned steady=0;
    bool tight=false;
    bool retire(u32 time){
        constexpr u32 budget=1000000/60;
        constexpr unsigned settle=5*60;
        const auto cost=time-returned;
        if(!returned||cost>budget+budget/3||(tight&&cost>budget)){
            steady=0;
        }else if(steady<settle){
            steady=cost<=budget?steady+1:0;
        }
        tight=cost>budget;
        return steady==settle;
    }
};
static DisplayPacing pacing;
}
#endif

extern "C" int __wrap_sceGxmDisplayQueueAddEntry(SceGxmSyncObject* old,SceGxmSyncObject* image,const void* data){
    using namespace nfs4vita::frame_probe;
    Flip entry{};
    if(original){
        std::memcpy(entry.bytes,data,sizeof(entry.bytes));
        entry.row=sending;entry.front=current_front;
        data=&entry;
        if(sending)sending->enqueue=now();
    }
#ifdef NFS4_INDEPENDENT_SIM
    // Count retirement in queue time for both normal play and hardware tests.
    const bool race=nfs4vita::Display_RaceActive;
    if(!race)pacing={};
    else if(pacing.retire(now())&&sceGxmDisplayQueueFinish()<0)pacing={};
#endif
    const int rc=__real_sceGxmDisplayQueueAddEntry(old,image,data);
#ifdef NFS4_INDEPENDENT_SIM
    if(race&&rc>=0)pacing.returned=now();
    else pacing={};
#endif
    if(rc<0&&sending)++faults;
    return rc;
}

extern "C" int __wrap_sceGxmEndScene(SceGxmContext* ctx,const SceGxmNotification* v,const SceGxmNotification* f){
    using namespace nfs4vita::frame_probe;
    auto* pending=next;
    next=nullptr;
    if(!pending)return __real_sceGxmEndScene(ctx,v,f);
    if(v||f||!observer||produced-retired.load(std::memory_order_acquire)>=slots){
        ++faults;return __real_sceGxmEndScene(ctx,v,f);
    }
    const unsigned i=produced%slots;
    auto& job=jobs[i];
    job={pending,{region+2*i,produced+1},{region+2*i+1,produced+1}};
    pending->submit=now();
    const int rc=__real_sceGxmEndScene(ctx,&job.vertex,&job.fragment);
    if(rc>=0){++produced;SDL_SemPost(ready);}else ++faults;
    return rc;
}
