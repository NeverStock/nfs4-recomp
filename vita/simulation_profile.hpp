#pragma once
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include "platform.hpp"

namespace nfs4vita::simulation_profile {
// These routines execute on the main game thread. Timings are inclusive,
// e.g. physics can run inside a simulation tick. Unsigned differences also
// work across the low 32-bit process clock wrap.
enum Stage : unsigned { Scheduler, Physics, Camera, Skidmarks, Pose, Count };
inline u32 elapsed[Count]{},steps=0,scheduler_cpu=0,skid_quads=0;
inline bool clock_error=false;
inline u32 main_cpu(){
    SceKernelThreadInfo info{};
    info.size=sizeof(info);
    if(sceKernelGetThreadInfo(sceKernelGetThreadId(),&info)<0)clock_error=true;
    return u32(info.runClocks);
}
struct Scope {
    Stage stage;
    bool active;
    u32 start,cpu_start=0;
    explicit Scope(Stage s):stage(s),active(full_race_test()),start(0){
        if(active){
            if(stage==Scheduler){++steps;cpu_start=main_cpu();}
            start=u32(sceKernelGetProcessTimeWide());
        }
    }
    ~Scope(){
        if(!active)return;
        elapsed[stage]+=u32(sceKernelGetProcessTimeWide())-start;
        if(stage==Scheduler)scheduler_cpu+=main_cpu()-cpu_start;
    }
};
}
#endif
