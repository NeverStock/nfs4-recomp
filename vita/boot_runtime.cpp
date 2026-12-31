#include "game.hpp"
#include "controls.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#endif
#ifdef NFS4_VERIFY_SIMULATION
#include "projected_state.hpp"
#endif
#include "platform.hpp"
#include "race_latency.hpp"
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include <psp2/kernel/threadmgr.h>
#endif
#include "renderer.hpp"
#include "race_scene.hpp"
#include "precision.hpp"
#include "sound.hpp"
#include "phase.hpp"
#include "devices.hpp"
#include "bios_constants.hpp"
#ifdef __SWITCH__
#include <chrono>
#endif
#include <algorithm>
#include <cstring>
#include <cctype>
#include <map>
#include <string>

namespace nfs4vita {
bool Display_MenuModelFrame=false,Display_RaceActive=false,HighStakesSettings_UnlockAll=true;
void Display_BeginRaceFrame(){
#ifdef NFS4_INDEPENDENT_SIM
    if(!Display_RaceActive){
        pipeline::acquire();
        Display_RaceActive=true;
    }
    if(Display_MenuModelFrame)Display_MenuModelFrame=false;
    PgxpGpu::Reset();
    pipeline::begin_scene();
#else
    Display_RaceActive=true; Display_MenuModelFrame=false;PgxpGpu::Reset();reset_race_scene_frame();graphics_begin_scene();
#endif
}
void Display_EndRace(){
#if (defined(__vita__) || defined(__SWITCH__)) && defined(NFS4_DIRECT_DRAWS)
    void motion_reset(); motion_reset();
#endif
#ifdef NFS4_DIRECT_DRAWS
    void cancel_reset_banks(); cancel_reset_banks();
#endif
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::reset();
#endif
    reset_rumble();
    Display_RaceActive=false;
    reset_race_scene_frame();
    race_scene_track.clear();
    release_race_scene();
}
void Bios_Break(Cpu&,Memory&){} // Matches the original recompiler's BREAK hook.
void LibApi_PatchCard(Cpu&,Memory&){}
void LibApi_PatchCard2(Cpu&,Memory&){}
static bool interrupts_enabled=true;
static u32 intr_env=0, last_vblank=0;
static std::map<u32,u32> free_blocks,used_blocks;
struct Event {u32 state,type,spec,mode,func;};
static Event events[64]{};
static u32 irq_chains[4]{};
unsigned poll_countdown=2048;
#if (defined(__vita__) || defined(__SWITCH__)) && defined(NFS4_DIRECT_DRAWS)
// Called only on the main loop edge with no queued simulation step or draw.
// Service the next interrupt poll at its usual site, without executing up
// to 2048 idle passes first. Never sleep on an already pending refresh.
void yield_idle_simulation(){
    if(!Display_RaceActive||!interrupts_enabled)return;
    NFS4_MEASURE_RACE(Idle);
#ifdef __SWITCH__
    if(!(irq_mask&irq_status)){
        void switch_idle_until(u32);
        switch_idle_until(last_vblank+1);
    }
#else
    if(last_vblank==vblank_count()&&!(irq_mask&irq_status))sceKernelDelayThread(100);
#endif
    poll_countdown=1;
}
#endif
#ifdef NFS4_DIRECT_DRAWS
// The bank loader has yielded back to its poll loop. A completed sector
// can be delivered on this edge, with the regular IRQ guard and CPU save.
void poll_preload_data(){
    extern bool bank_data_pending();
    if(interrupts_enabled&&bank_data_pending())poll_countdown=1;
}
#endif
#ifdef NFS4_VERIFY_SIMULATION
#include "simulation_check.hpp"
#endif
// The following translated iteration materializes the final CPU and GTE state.
// Reserve only poll sites which cannot dispatch a callback, including that last iteration.
unsigned available_model_iterations(unsigned requested){
    return poll_countdown>2?std::min(requested,poll_countdown-2):0;
}
void consume_model_iterations(unsigned count){poll_countdown-=count;}

static void deliver(Cpu& c,Memory& m,u32 type,u32 spec){
    for(auto& e:events)if(e.state==2 && e.type==type && e.spec==spec){
        if((e.mode&0x1000) && e.func){
            if(!find_function(e.func)){e.func=0;continue;}
            CpuPrecisionGuard precision;
            Cpu saved=c;Dispatcher_Call(c,m,e.func);c=saved;
        }else e.state=4;
    }
}

void Bios_Syscall(Cpu& c,Memory&){
    if(c.A0==1){c.V0=interrupts_enabled;interrupts_enabled=false;}
    else{if(c.A0==2)interrupts_enabled=true;c.V0=0;}
}
void Interrupts_Poll(Cpu& c,Memory& m){
    if(--poll_countdown)return;
    poll_countdown=2048;
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    SoundDispatch::flush();
#endif
    const u32 now=vblank_count();
#ifdef __vita__
    if(now!=last_vblank){extern void audio_output_poll();audio_output_poll();}
#elif defined(__SWITCH__)
    // Long stretches of disc I/O can run without a present or a vblank wait.
    if(now!=last_vblank){
        extern void switch_poll();
        extern void switch_audio_report(Memory&);
        switch_poll();
        switch_audio_report(m);
    }
#endif
    extern void tick_cd(Cpu&,Memory&);
    extern void tick_cards(Cpu&,Memory&);
    if(now!=last_vblank){last_vblank=now;irq_status|=1;refresh_pad(m);}
    // Idle front-end screens can execute fewer poll sites per second than
    // the music driver needs. While the timer owes a real interrupt, give
    // the game another dispatch opportunity before the next long wait.
    // The handler guard and the hardware timer still own delivery.
#if defined(__SWITCH__) || (defined(__vita__) && defined(NFS4_INDEPENDENT_SIM))
    // Both a blocking swap and waiting for a sealed scene can span several
    // timer interrupts. Light scenes may finish before 2048 poll sites,
    // deferring input and simulation until a later, heavier section.
    // Recheck promptly only while a real, unmasked timer event is owed.
    if(poll_timers()){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
        // Leave room for the current sound and vehicle callbacks to finish
        // on the producer CPU. The idle edge still services the next poll.
        poll_countdown=Display_RaceActive?256:32;
#else
        poll_countdown=32;
#endif
    }
#else
    if(poll_timers()&&!Display_RaceActive)poll_countdown=32;
#endif
    {ScopedPhase timing(Phase::Sound);spu_step();if(spu_irq())irq_status|=1u<<9;}
    const u32 pending=irq_status&irq_mask;
    static bool in_handler=false;
    if(!interrupts_enabled || in_handler)return;
    in_handler=true;
    NFS4_MEASURE_RACE(Interrupt);
    CpuPrecisionGuard precision;
    const Cpu saved=c; c.SP=c.FP=0xe000;
    interrupts_enabled=false;
    {NFS4_MEASURE_RACE(DiscTick);tick_cd(c,m);}
    tick_cards(c,m);
    if(!pending){c=saved;interrupts_enabled=true;in_handler=false;return;}
    NFS4_MEASURE_RACE(Dispatch);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    // Start after CD/card work and only on an actual game interrupt.
    SoundDispatch sound_dispatch(Display_RaceActive);
#endif
    if(pending&1){deliver(c,m,0xf2000003,2);deliver(c,m,0xf0000001,0x1000);}
    for(unsigned i=4;i<=6;++i)if(pending&(1u<<i)){
        deliver(c,m,0xf2000000u+i-4,2);deliver(c,m,0xf0000001u+i,0x1000);
    }
    for(u32 node:irq_chains){
        for(unsigned i=0;node && i<32;++i){
            if((node&3) || (node&0x1fffffff)>=0x200000)break;
            const u32 test=m.ReadU32(node+8),handle=m.ReadU32(node+4);
            if(test && find_function(test)){
                Dispatcher_Call(c,m,test);
                if(c.V0 && handle && find_function(handle)){c.A0=c.V0;Dispatcher_Call(c,m,handle);}
            }
            node=m.ReadU32(node);
        }
    }
    if(intr_env){
        for(unsigned i=0;i<11;++i)if(pending&(1u<<i)){
            const u32 handler=m.ReadU32(intr_env+2+4*i);
            if(!handler||!find_function(handler))continue;
            m.WriteU16(intr_env,1);Dispatcher_Call(c,m,handler);m.WriteU16(intr_env,0);
        }
    }
    c=saved;interrupts_enabled=true;in_handler=false;
    irq_status&=~pending;
}
void poll_pause_field(Cpu& c,Memory& m){
    // The input ring also depends on timer interrupts, which can fall due
    // in the same field. Poll once per pause draw even if VSync did not
    // have to wait. Only the IRQ dispatcher decides what is actually due.
    poll_countdown=1;
    Interrupts_Poll(c,m);
}
#ifdef __SWITCH__
// The menu plays the selected car's confirmation sound before releasing
// its bank. Retain the returned voice handle, not the sound-effect index.
static u32 last_fe_voice=~0u,exit_voice=~0u,exit_poll=0;
unsigned switch_periods();
void switch_checkpoint(const char*,...);
static unsigned cue_period=0;
void switch_loading_text(const Cpu& c,Memory& m){
    // Both menu pages and the front-end font are still resident here.
    // Let the original cue timer advance during the loading indication.
    CpuPrecisionGuard precision;
    Cpu draw=c;
    front_DisplayLoadingText__7tScreen(draw,m);
}
void switch_fe_voice(u32 voice){last_fe_voice=voice;}
void switch_begin_exit_sound(bool played){
    exit_voice=played?last_fe_voice:~0u;
    exit_poll=vblank_count();
    cue_period=switch_periods();
    switch_checkpoint("Menu cue %08x begin field %u",exit_voice,exit_poll);
}
void switch_end_exit_sound(Memory& m){
    switch_checkpoint("Menu cue %08x end field %u periods %u pending %u/%u",exit_voice,vblank_count(),
             switch_periods()-cue_period,
             unsigned(m.ReadU8(0x800519e0u)),unsigned(m.ReadU8(0x800519e1u)));
}
bool switch_exit_sound_done(const Cpu& c,Memory& m){
    const auto field=vblank_count();
    if(field==exit_poll){
        void switch_audio_yield();
        switch_audio_yield();
        return false;
    }
    exit_poll=field;
    // FeAudio_systemtask owns the pending async read and bank flags.
    if(m.ReadU8(0x800519e0u)||m.ReadU8(0x800519e1u))return false;
    if(int32_t(exit_voice)<0)return true;
    CpuPrecisionGuard precision;
    Cpu query=c;
    query.A0=exit_voice;
    PgxpCpu_Invalidate(4);
    nfs4_SNDover(query,m);
    return query.V0==1;
}
#endif
void LibEtc_VSync(Cpu& c,Memory& m){
    static u32 last=0;
    const int mode=int32_t(c.A0);
    if(mode<0){c.V0=vblank_count();return;}
    if(mode!=1){
#ifdef __SWITCH__
        auto wait_field=[](u32 target){
            void switch_wait_until(u32);
            void switch_add_wait(double);
            using namespace std::chrono;
            const auto start=steady_clock::now();
            switch_wait_until(target);
            switch_add_wait(duration<double,std::milli>(steady_clock::now()-start).count());
        };
        // The preview uses the same page flip as the video wall. Sleeping
        // after its swap and before the next 2D swap leaves two waits
        // between screens. Use the same field deadline for both pages.
        if(!mode&&c.RA==0x800BF140u&&!Display_RaceActive){
            while(vblank_count()==last)wait_field(last+1);
        }
#endif
        present_boot_image();
        const u32 wait=mode?mode:1;
        while(vblank_count()-last<wait){
            {
                ScopedPhase timing(Phase::Wait);
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM) && defined(NFS4_DIRECT_DRAWS)
                // The previous model may retire just as the display counter
                // advances. A relative vblank wait could then sleep another
                // field. Recheck the absolute target after short yields.
                if(Display_MenuModelFrame&&!Display_RaceActive&&wait==1){
                    while(vblank_count()==last)sceKernelDelayThread(150);
                }else
#endif
#ifdef __SWITCH__
                wait_field(last+wait);
#else
                wait_vblank();
#endif
            }
            poll_countdown=1;Interrupts_Poll(c,m);
        }
#ifdef __SWITCH__
        // A blocking swap or a slow model draw can consume the whole field.
        // Keep the menu's CD callbacks and timers moving even when we never
        // entered wait_vblank. Don't redeliver a field already serviced.
        if(!Display_RaceActive&&last_vblank!=vblank_count()){
            poll_countdown=1;Interrupts_Poll(c,m);
        }
#endif
        refresh_pad(m);
    }
    const u32 now=vblank_count();
    c.V0=((now-last)*15734/60)&65535;
    if(mode!=1)last=now;
}
static u32 allocate(u32 size){
    size=(std::max(1u,size)+3)&~3u;
    if(!size)return 0;
    for(auto it=free_blocks.begin();it!=free_blocks.end();++it){
        auto [base,bytes]=*it;
        if(bytes<size)continue;
        free_blocks.erase(it);
        if(bytes>size)free_blocks.emplace(base+size,bytes-size);
        used_blocks.emplace(base,size);
        return base;
    }
    return 0;
}
static void release(u32 addr){
    const auto it=used_blocks.find(addr);
    if(it==used_blocks.end())return;
    u32 bytes=it->second;
    used_blocks.erase(it);
    auto next=free_blocks.lower_bound(addr);
    if(next!=free_blocks.end() && addr+bytes==next->first){
        bytes+=next->second;next=free_blocks.erase(next);
    }
    if(next!=free_blocks.begin()){
        auto prev=std::prev(next);
        if(prev->first+prev->second==addr){prev->second+=bytes;return;}
    }
    free_blocks.emplace(addr,bytes);
}
static u32 load_exe(Memory& m,u32 filename,u32 header,bool body){
    char path[260]{};
    for(unsigned i=0;i<sizeof(path)-1;++i)if(!(path[i]=char(m.ReadU8(filename+i))))break;
    const char *name=std::strchr(path,':');
    DiscFile f{};
    u8 data[2048];
    if(!game_disc || !game_disc->find(name?name+1:path,f) || !game_disc->read(f,0,data,2048) ||
        std::memcmp(data,"PS-X EXE",8))return 0;
    for(unsigned i=0;i<60;++i)m.WriteU8(header+i,i<40?data[16+i]:0);
    if(!body)return header;
    const u32 dest=m.ReadU32(header+8),size=m.ReadU32(header+12);
    if(size>f.bytes-2048 || (dest&0x1fffffff)>0x200000u || size>0x200000u-(dest&0x1fffffff))return 0;
    for(u32 pos=0;pos<size;pos+=2048){
        const u32 count=std::min(2048u,size-pos);
        if(!game_disc->read(f,2048+pos,data,count))return 0;
        m.stage_overlay(f.sector+1+pos/2048);
        for(u32 i=0;i<count;++i)m.WriteU8(dest+pos+i,data[i]);
    }
    log_line("Loaded %s at %08x",path,unsigned(dest));
    return header;
}
static u32 exec_exe(Cpu& c,Memory& m,u32 hdr,u32 argc,u32 argv){
    const u32 pc=m.ReadU32(hdr);
    if(!pc)return 0;
    const u32 base=m.ReadU32(hdr+24),size=m.ReadU32(hdr+28),stack=m.ReadU32(hdr+32);
    if(size>0x200000u)unavailable("PS-X EXE BSS",size);
    for(u32 i=0;i<size;++i)m.WriteU8(base+i,0);
    Cpu saved=c;
    m.WriteU32(hdr+40,c.SP);m.WriteU32(hdr+44,c.FP);m.WriteU32(hdr+48,c.GP);m.WriteU32(hdr+52,c.RA);
    c.GP=m.ReadU32(hdr+4);
    if(stack)c.SP=c.FP=stack+m.ReadU32(hdr+36);
    c.A0=argc;c.A1=argv;
    log_line("Entering recompiled overlay %08x",unsigned(pc));
    Dispatcher_Call(c,m,pc);
    c.SP=saved.SP;c.FP=saved.FP;c.GP=saved.GP;c.RA=saved.RA;
    c.A0=saved.A0;c.A1=saved.A1;c.A2=saved.A2;c.A3=saved.A3;
    return 1;
}
static std::string guest_string(Memory& m,u32 address){
    std::string out;
    while(out.size()<0x200000){
        char c=char(m.ReadU8(address++));if(!c)break;out+=c;
    }
    return out;
}
static std::string format_guest(Cpu& c,Memory& m){
    std::string fmt=guest_string(m,c.A0),out;
    unsigned arg=0;
    for(size_t i=0;i<fmt.size();++i){
        if(fmt[i]!='%'){out+=fmt[i];continue;}
        if(++i==fmt.size())break;
        if(fmt[i]=='%'){out+='%';continue;}
        if(fmt[i]=='-')++i;
        const bool zero=i<fmt.size()&&fmt[i]=='0';
        size_t width=0;
        while(i<fmt.size()&&fmt[i]>='0'&&fmt[i]<='9')width=std::min(size_t(1024),width*10+unsigned(fmt[i++]-'0'));
        if(i<fmt.size()&&fmt[i]=='.'){++i;while(i<fmt.size()&&fmt[i]>='0'&&fmt[i]<='9')++i;}
        if(i==fmt.size())break;
        const u32 value=arg==0?c.A1:arg==1?c.A2:arg==2?c.A3:m.ReadU32(c.SP+16+(arg-3)*4);
        ++arg;
        char number[32];std::string field;
        switch(fmt[i]){
            case 's':field=guest_string(m,value);break;
            case 'c':field=char(value);break;
            case 'i': case 'd':std::snprintf(number,sizeof(number),"%d",int32_t(value));field=number;break;
            case 'u':std::snprintf(number,sizeof(number),"%u",unsigned(value));field=number;break;
            case 'X':case 'x':std::snprintf(number,sizeof(number),fmt[i]=='x'?"%x":"%X",unsigned(value));field=number;break;
            default:field=fmt[i];break;
        }
        if(field.size()<width)out.append(width-field.size(),zero?'0':' ');
        out+=field;
    }
    return out;
}
bool bios_call(Cpu& c,Memory& m,u32 address){
    if((address&0xff000000)==0xbfc00000)return true;
    if(address!=0xa0 && address!=0xb0 && address!=0xc0)return false;
    if(address==0xa0 && bios_libc::dispatch(c,m))return true;
    if(address==0xa0)switch(c.T1){
        case 0x10:case 0x11:{
            const std::string s=guest_string(m,c.A0);size_t i=0;u32 value=0;
            while(i<s.size() && std::isspace(static_cast<unsigned char>(s[i])))++i;
            const bool negative=i<s.size() && s[i]=='-';
            if(negative || (i<s.size()&&s[i]=='+'))++i;
            while(i<s.size() && s[i]>='0' && s[i]<='9')value=value*10+unsigned(s[i++]-'0');
            c.V0=negative?0-value:value;return true;
        }
        case 0x25:c.V0=std::toupper(int(c.A0&255));return true;
        case 0x26:c.V0=std::tolower(int(c.A0&255));return true;
        case 0x13: case 0x14:{
            u32* regs[]={&c.RA,&c.SP,&c.FP,&c.GP,&c.S0,&c.S1,&c.S2,&c.S3,&c.S4,&c.S5,&c.S6,&c.S7};
            for(unsigned i=0;i<12;++i){
                if(c.T1==0x13)m.WriteU32(c.A0+4*i,*regs[i]);
                else *regs[i]=m.ReadU32(c.A0+4*i);
            }
            c.V0=c.T1==0x13?0:std::max(1u,c.A1);return true;
        }
        case 0x28: for(u32 i=0;i<c.A1;++i)m.WriteU8(c.A0+i,0);return true;
        case 0x2a: case 0x2b: case 0x2c:{
            bool back=c.T1==0x2c && c.A0>c.A1 && c.A0-c.A1<c.A2;
            for(u32 i=0;i<c.A2;++i){
                u32 j=back?c.A2-1-i:i;
                m.WriteU8(c.A0+j,c.T1==0x2b?u8(c.A1):m.ReadU8(c.A1+j));
            }
            c.V0=c.A0;return true;
        }
        case 0x33:c.V0=allocate(c.A0);return true;
        case 0x34:release(c.A0);return true;
        case 0x39:free_blocks.clear();used_blocks.clear();free_blocks.emplace(c.A0,c.A1);return true;
        case 0x3c:log_line("%c",int(c.A0&255));c.V0=c.A0;return true;
        case 0x3e:log_line("%s",guest_string(m,c.A0).c_str());c.V0=c.A0;return true;
        case 0x3f:log_line("%s",format_guest(c,m).c_str());c.V0=0;return true;
        case 0x41:case 0x42:c.V0=load_exe(m,c.A0,c.A1,c.T1==0x42);return true;
        case 0x43:c.V0=exec_exe(c,m,c.A0,c.A1,c.A2);return true;
        case 0x44:case 0x70:case 0x71:case 0x72:return true;
    }
    if(address==0xb0){
        const unsigned i=c.A0&65535;
        switch(c.T1){
            case 0x07:deliver(c,m,c.A0,c.A1);return true;
            case 0x08:c.V0=0xffffffffu;
                for(unsigned n=0;n<64;++n)if(!events[n].state){
                    events[n]={1,c.A0,c.A1,c.A2,c.A3};c.V0=0xf1000000u|n;break;
                }
                return true;
            case 0x09:if(i<64)events[i]={};c.V0=1;return true;
            case 0x0a:case 0x0b:{
                bool ready=i<64 && events[i].state==4;
                if(ready)events[i].state=2;
                c.V0=c.T1==0x0a||ready;return true;
            }
            case 0x0c:if(i<64)events[i].state=2;c.V0=1;return true;
            case 0x0d:if(i<64&&events[i].state)events[i].state=1;c.V0=1;return true;
            case 0x18:case 0x19:intr_env=c.T1==0x19&&c.A0?c.A0-0x36:0;return true;
            case 0x57:for(unsigned j=0;j<0xb0;++j)m.WriteU32(0x874+4*j,0x6000+4*j);
                c.V0=0x874;return true;
        }
    }
    if(address==0xc0 && c.T1==2){
        u32& head=irq_chains[c.A0&3];
        c.V0=head;m.WriteU32(c.A1,head);head=c.A1;return true;
    }
    if(address==0xc0 && c.T1==3){
        u32& head=irq_chains[c.A0&3];
        if(head==c.A1){head=m.ReadU32(head);c.V0=1;return true;}
        for(u32 n=head;n;n=m.ReadU32(n))if(m.ReadU32(n)==c.A1){
            m.WriteU32(n,m.ReadU32(c.A1));c.V0=1;return true;
        }
        c.V0=0;return true;
    }
    if(bios_constant(address,c))return true;
    unavailable("BIOS function",(address<<8)|c.T1);
}
}
