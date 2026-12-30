#include "stream.hpp"
#include "frontend_profile.hpp"
#include "game.hpp"
#include "platform.hpp"
#include <algorithm>
#include <cstring>
#include <chrono>
#include <thread>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#endif

namespace nfs4vita {
namespace {
struct MovieStream {
    u32 header_base=0, data_base=0, slots=0, next_slot=0;
    int lba=-1, origin=-1;
    u32 due=0;
    bool clocked=false,waiting=false;
    bool active=false,reading=false;
    std::chrono::steady_clock::time_point clock;
} movie;
unsigned read16(const u8 *p){return unsigned(p[0])+(unsigned(p[1])<<8);}
void clear(Memory& m){
    movie.next_slot=0;
    for(unsigned i=0;i<movie.slots;++i)m.WriteU16(movie.header_base+i*32,0);
}
void get_frame(Cpu& c,Memory& m){
    c.V0=1;
    if(!movie.active || !movie.reading || movie.lba<0 || !movie.slots)return;
    if(movie.waiting && int32_t(vblank_count()-movie.due)<0)return;
    movie.waiting=false;
    u8 raw[2352];
    unsigned collected=0, count=0,start=0;
    for(unsigned scan=0;scan<movie.slots*4+64;++scan){
        if(!game_disc->raw_sector(movie.lba,raw))unavailable("movie disc sector",movie.lba);
        if(raw[18]&4){
            xa_sector(raw,cd_muted());
            ++movie.lba;continue;
        }
        // XA padding sectors on the game disc repeat the previous STR header.
        // Only a sector marked as video carries the next chunk of the frame.
        if(!(raw[18]&0x02) || read16(raw+24)!=0x0160){++movie.lba;continue;}
        unsigned index=read16(raw+28);
        if(!collected){
            if(index){++movie.lba;continue;}
            count=read16(raw+30);
            if(!count||count>movie.slots){++movie.lba;continue;}
            // The NTSC 256x240 streams average ten sectors per picture,
            // but XA interleaving makes individual sector gaps uneven.
            // Keep a fixed four-field cadence without rereading this header
            // at each empty poll. Rebase on seek or after a long suspend.
            if(count==8 && read16(raw+40)==256 && read16(raw+42)==240 && cd_sector_rate()==150){
                const u32 now=vblank_count();
                if(!movie.clocked || int32_t(now-movie.due)>=4)movie.due=now;
                movie.clocked=true;
                if(int32_t(now-movie.due)<0){movie.waiting=true;return;}
                movie.due+=4;
            }else{
                movie.clocked=false;
                const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-movie.clock).count();
                if(movie.lba-movie.origin>elapsed*cd_sector_rate())return;
            }
            start=movie.next_slot+count<=movie.slots?movie.next_slot:0;
        }
        if(index!=collected || read16(raw+30)!=count)unavailable("discontinuous STR frame",movie.lba);
        u32 hdr=movie.header_base+(start+collected)*32;
        u32 data=movie.data_base+(start+collected)*2016;
        for(unsigned j=0;j<32;++j)m.WriteU8(hdr+j,raw[24+j]);
        if(auto* dst=m.mapped_span(data,2016,true))std::memcpy(dst,raw+56,2016);
        else for(unsigned j=0;j<2016;++j)m.WriteU8(data+j,raw[56+j]);
        ++movie.lba;
        if(++collected==count){
            if(movie.next_slot==0 && start==0)log_line("Decoded STR sector group at %d (%u sectors)",movie.lba-int(count),count);
            m.WriteU32(c.A0,movie.data_base+start*2016);
            m.WriteU32(c.A1,movie.header_base+start*32);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
            if(front_profile::mode)++front_profile::groups;
#endif
            movie.next_slot=start+count;c.V0=0;return;
        }
    }
    if(collected)unavailable("incomplete STR frame",movie.lba);
}
}
bool stream_seek(int lba){
    if(!movie.slots)return false;
    log_line("STR read at sector %d, ring %u",lba,unsigned(movie.slots));
    if(game_disc&&lba>=0)game_disc->hint_stream(u32(lba));
    movie.clocked=movie.waiting=false;
    movie.lba=movie.origin=lba;movie.clock=std::chrono::steady_clock::now();movie.reading=true;
    return true;
}
void stream_stop(){movie.reading=false;}
void LibCdStream_StSetRing(Cpu& c,Memory& m){
    if(!c.A1 || c.A1>1024 || (c.A0&0x1fffff)+2048*c.A1>0x200000)unavailable("invalid STR ring",c.A1);
    movie.header_base=c.A0;movie.slots=c.A1;movie.data_base=c.A0+32*c.A1;clear(m);
}
void LibCdStream_StClearRing(Cpu& c,Memory& m){clear(m);c.V0=0;}
void LibCdStream_StSetStream(Cpu&,Memory& m){clear(m);movie.active=true;xa_reset();log_line("STR ring active");}
void LibCdStream_StUnSetRing(Cpu&,Memory&){movie={};}
void LibCdStream_StSetMask(Cpu& c,Memory&){c.V0=0;}
void LibCdStream_StFreeRing(Cpu& c,Memory&){c.V0=0;}
void MoviePatch_StGetNext(Cpu& c,Memory& m){
    get_frame(c,m);
    if(!c.V0)return;
#ifdef __vita__
    sceKernelDelayThread(1000);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
    vblank_count();
}
}
