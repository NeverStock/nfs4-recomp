#pragma once
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include <psp2/kernel/processmgr.h>
namespace nfs4vita { unsigned direct_frame_number(); }
namespace nfs4vita::front_profile {
// One-shot measurement requested in test-drive.once. Only the game
// thread updates these counters. Times are in process microseconds.
inline unsigned mode=0;
inline unsigned groups=0,decoded=0,decode_us=0,blit_us=0,wall=0;
inline unsigned first_press=0,model_us=0,view_us=0,submit_us=0;
inline unsigned now(){return unsigned(sceKernelGetProcessTimeWide());}
struct Timer {
    unsigned& total;
    unsigned begin;
    explicit Timer(unsigned& out):total(out),begin(mode?now():0){}
    ~Timer(){if(mode)total+=now()-begin;}
};
}
#endif
