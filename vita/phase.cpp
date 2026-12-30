#include "phase.hpp"
#ifdef NFS4_PROFILE_FUNCTIONS
#include "platform.hpp"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/cpu.h>
#else
#include <thread>
#include <chrono>
#endif
namespace nfs4vita {
std::atomic<unsigned> current_phase{unsigned(Phase::Game)};
#ifdef NFS4_PROFILE_FUNCTIONS
std::atomic<unsigned> current_function{0};
static std::atomic<unsigned> guest_samples[4096]{};
#endif
namespace {
std::atomic<unsigned> samples[unsigned(Phase::Count)]{};
bool active=false;
void sample_loop(){
    for(;;){
        unsigned index=current_phase.load(std::memory_order_relaxed);
        samples[index].fetch_add(1,std::memory_order_relaxed);
#ifdef NFS4_PROFILE_FUNCTIONS
        if(index==unsigned(Phase::Game)){
            unsigned id=current_function.load(std::memory_order_relaxed);
            if(id<4096)guest_samples[id].fetch_add(1,std::memory_order_relaxed);
        }
#endif
#ifdef __vita__
        sceKernelDelayThread(1501);
#else
        std::this_thread::sleep_for(std::chrono::microseconds(1501));
#endif
    }
}
}
#ifdef __vita__
static int sample(SceSize,void*){sample_loop();return 0;}
#endif
void start_race_profile(){
    if(active||!race_test_enabled())return;
#ifdef __vita__
    int thread=sceKernelCreateThread("NFS4 frame sampling",sample,0x10000100,0x4000,0,SCE_KERNEL_CPU_MASK_USER_ALL,nullptr);
    if(thread>=0)active=sceKernelStartThread(thread,0,nullptr)>=0;
#else
    active=true;std::thread(sample_loop).detach();
#endif
}
void report_race_profile(){
    if(!active)return;
    unsigned values[unsigned(Phase::Count)],total=0;
    for(unsigned i=0;i<unsigned(Phase::Count);++i){values[i]=samples[i].exchange(0);total+=values[i];}
    if(!total)return;
    for(auto& value:values)value=(value*100+total/2)/total;
    log_line("Sampled time %% game %u packets %u material %u submit %u present %u sound %u disc %u wait %u road %u geometry %u",
             values[0],values[1],values[2],values[3],values[4],values[5],values[6],values[7],values[8],values[9]);
    log_line("Race preparation %% atlas %u vertices %u opacity %u target %u guest image %u invalidation %u",
             values[10],values[11],values[12],values[13],values[14],values[15]);
#ifdef NFS4_PROFILE_FUNCTIONS
    extern void report_world_profile();report_world_profile();
    struct Rank {unsigned count,id;};
    Rank hot[5]{};
    for(unsigned id=0;id<4096;++id){
        Rank entry{guest_samples[id].exchange(0),id};
        for(auto& place:hot)if(entry.count>place.count){auto old=place;place=entry;entry=old;}
    }
    log_line("Hot guest id/samples %u/%u %u/%u %u/%u %u/%u %u/%u",hot[0].id,hot[0].count,
             hot[1].id,hot[1].count,hot[2].id,hot[2].count,hot[3].id,hot[3].count,hot[4].id,hot[4].count);
#endif
}
}
#endif

#ifdef __vita__
#include "platform.hpp"
#include <psp2/kernel/processmgr.h>
namespace nfs4vita {
namespace {
#ifdef NFS4_INDEPENDENT_SIM
// Published views are not nested in the producer's world/car scopes.
// Only the render worker adds to this timer. Read it after retirement.
std::uint64_t view_time=0;
#endif
int active_work=-1;
std::uint64_t work_totals[3]{},work_since=0;
int switch_work(int next){
    const auto now=sceKernelGetProcessTimeWide();
    int previous=active_work;
    if(previous>=0)work_totals[previous]+=now-work_since;
    active_work=next;work_since=now;
    return previous;
}
}
#ifdef NFS4_INDEPENDENT_SIM
RaceWorkScope::RaceWorkScope(RaceWork work,bool sealed):previous(-2){
    if(!race_test_enabled())return;
    if(sealed){
        previous=-3;
        view_since=u32(sceKernelGetProcessTimeWide());
    }else previous=switch_work(int(work));
}
RaceWorkScope::~RaceWorkScope(){
    if(previous==-3)view_time+=u32(sceKernelGetProcessTimeWide())-view_since;
    else if(previous!=-2)switch_work(previous);
}
#else
RaceWorkScope::RaceWorkScope(RaceWork work):previous(race_test_enabled()?switch_work(int(work)):-2){}
RaceWorkScope::~RaceWorkScope(){if(previous!=-2)switch_work(previous);}
#endif
void race_work_snapshot(std::uint64_t now,std::uint64_t (&out)[3]){
    for(unsigned i=0;i<3;++i)out[i]=work_totals[i];
    if(active_work>=0)out[active_work]+=now-work_since;
#ifdef NFS4_INDEPENDENT_SIM
    out[int(RaceWork::CommandList)]+=view_time;
#endif
}
}
#endif
