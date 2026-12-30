#pragma once
#include "platform.hpp"
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include <psp2/kernel/processmgr.h>
namespace nfs4vita::race_latency {
// All the probes below run on the game thread. These durations can nest.
enum Region { Interrupt, DiscTick, BlockRead, Dispatch, Scene, Idle, LightingJoin, AudioWait, Count };
struct Sample { u32 calls,us,max_us,over_8ms; };
inline Sample stats[Count]{};
struct Measure {
    Region region;
    bool active;
    u32 begin;
    explicit Measure(Region r):region(r),active(Display_RaceActive&&full_race_test()),
        begin(active?u32(sceKernelGetProcessTimeWide()):0){}
    ~Measure(){
        if(!active)return;
        u32 duration=u32(sceKernelGetProcessTimeWide())-begin;
        auto& s=stats[region];
        ++s.calls;s.us+=duration;
        if(s.max_us<duration)s.max_us=duration;
        if(duration>8000)++s.over_8ms;
    }
};
inline void report(){
    if(!full_race_test())return;
    static constexpr const char* labels[]={"interrupt","cd","read","dispatch","scene","idle","lighting","audio"};
    for(unsigned i=0;i<Count;++i){
        const auto s=stats[i];
        log_line("Race CPU %s calls %u us %u peak %u over8 %u",labels[i],s.calls,s.us,s.max_us,s.over_8ms);
        stats[i]={};
    }
}
}
#define NFS4_MEASURE_RACE(what) nfs4vita::race_latency::Measure latency_##what(nfs4vita::race_latency::what)
#else
#define NFS4_MEASURE_RACE(what) ((void)0)
#endif

