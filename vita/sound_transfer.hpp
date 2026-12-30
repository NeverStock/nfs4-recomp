#pragma once
#include "runtime.hpp"
#include <algorithm>
#include <cstring>

namespace nfs4vita::audio {
// The Vita device still receives 320 frames at 48 kHz. Release the SPU
// lock between short runs of input samples so a game register access does
// not have to wait for a whole 294-frame mix. Keep interleaved stereo pairs.
template<class Render>
inline void render_slices(int16_t* dst,int frames,Render render){
    constexpr int quantum=21; // 14 equal slices at 44.1 kHz
    while(frames>0){
        const int n=std::min(frames,quantum);
        render(dst,n);
        dst+=2*n;
        frames-=n;
    }
}

// The SPU address wraps every 512 KiB. Keep the externally visible cursor
// unmasked, as in programmed I/O. The DMA caller checks interrupts once
// before entering the copy and signals completion after it returns.
inline bool copy_dma(Memory& m,u32 address,u32 words,u8* sound,u32& cursor,bool upload){
    if(!words||words>0x200000u/4)return false;
    u32 left=words*4;
    auto* ram=m.mapped_span(address,left,!upload);
    if(!ram)return false;
    constexpr u32 size=512*1024;
    do{
        const u32 offset=cursor&(size-1);
        const u32 n=std::min(left,size-offset);
        if(upload)std::memcpy(sound+offset,ram,n);
        else std::memcpy(ram,sound+offset,n);
        cursor+=n;
        ram+=n;
        left-=n;
    }while(left);
    return true;
}

// The sample difference is at most 65535, and phase is in [0,44099].
// Divide a positive 32-bit magnitude and restore truncation towards zero.
inline int16_t interpolate(int16_t a,int16_t b,unsigned phase){
    const int delta=int(b)-int(a);
    const unsigned magnitude=unsigned(delta<0?-delta:delta);
    const int step=int((magnitude*phase)/44100u);
    return int16_t(a+(delta<0?-step:step));
}
}
