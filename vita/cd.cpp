#include "game.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include "stream.hpp"
#include "sound.hpp"
#include "precision.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <chrono>
#include <string>

namespace nfs4vita {
#ifdef __SWITCH__
void switch_checkpoint(const char*,...);
#endif
#ifdef NFS4_DIRECT_DRAWS
static bool audio_preload=false,shared_preload=false;
namespace {
struct ResetBanks {
    bool sliced=false,pending=false,track=false,has_timeout[2]{};
    u32 timeout[2]{};
    unsigned slices=0,peak=0,sectors=0;
    std::chrono::steady_clock::time_point start;
} scan;
}
// Poll only on the simulation thread. Between scans the CD and music
// clocks run normally. Keep no pointers into a suspended guest stack.
void bank_timeout(u32& expiry){
    if(!scan.sliced)return;
    const unsigned i=audio_preload;
    if(scan.has_timeout[i])expiry=scan.timeout[i];
    else {scan.has_timeout[i]=true;scan.timeout[i]=expiry;}
}
bool pause_bank_scan(bool track){
    if(!scan.sliced)return false;
    if(scan.sectors<2&&std::chrono::steady_clock::now()-scan.start<std::chrono::microseconds(1250))return false;
    scan.pending=true;scan.track=track;
    return true;
}
void scan_reset_banks(Cpu&,Memory&,bool);
static void scan_slice(Cpu& c,Memory& m){
    scan.pending=false;scan.sectors=0;++scan.slices;
    scan.start=std::chrono::steady_clock::now();
    scan_reset_banks(c,m,scan.track);
    const auto elapsed=std::chrono::steady_clock::now()-scan.start;
    scan.peak=std::max(scan.peak,unsigned(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()));
    if(!scan.pending){
        if(full_race_test())log_line("Reset sound banks completed scene %u slices %u peak us %u",
                                    graphics_scene_number(),scan.slices,scan.peak);
        scan.sliced=false;
    }
}
void cancel_reset_banks(){scan={};}
void begin_reset_banks(Cpu& c,Memory& m){
    cancel_reset_banks();
#if (defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)) || defined(__SWITCH__)
    scan.sliced=Display_RaceActive&&graphics_scene_number();
#endif
    if(scan.sliced)scan_slice(c,m);
    else scan_reset_banks(c,m,false);
}
void resume_reset_banks(Cpu& c,Memory& m){
    if(!scan.pending||!Display_RaceActive)return;
    CpuPrecisionGuard precision;
    Cpu work=c;
    // Four outgoing arguments and the two words returned by SNDmemlargestunused.
    work.SP-=0x18;
    scan_slice(work,m);
}
// Music may still be streaming during the first phase of ResetGame.
// Only the shared SFX archive is eligible for early delivery in that loop.
static bool preloading(int lba){
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    // Music is live during resumed track scans. Only cached bank sectors
    // may bypass the normal CD clock once the reset has returned.
    if(audio_preload&&scan.sliced)
        return lba>=0&&game_disc&&game_disc->cached_effect(u32(lba));
#endif
    return audio_preload||(shared_preload&&game_disc&&lba>=0&&game_disc->shared_effect_sector(u32(lba)));
}
static unsigned preload_sectors=0,preload_fills=0;
#endif
namespace {
struct Drive {
    int lba=-150,sector_in_fifo=-1,interrupt=2;
    u32 fifo_offset=0,sync=0,ready=0,data=0,ds_ready=0,ds_data=0;
    u8 mode=0,status=2,file=0,channel=0;
    bool reading=false,sync_pending=false,servicing=false,muted=false,xa_only=false;
    unsigned seek_generation=0;
    std::chrono::steady_clock::time_point last_sector{};
    std::array<u8,8> result{};
} cd;
int decimal(u8 value){return 10*(value>>4)+(value&15);}
u8 bcd(unsigned value){return ((value/10)<<4)|(value%10);}
void position(int lba,u8 *p){
    const unsigned abs=unsigned(std::max(0,lba+150));
    p[0]=bcd(abs/4500);p[1]=bcd(abs/75%60);p[2]=bcd(abs%75);
}
void result(Memory& m,u32 addr){
    if(addr)for(unsigned i=0;i<8;++i)m.WriteU8(addr+i,cd.result[i]);
}
void callback(Cpu& c,Memory& m,u32 fn,int interrupt){
    if(!fn||cd.servicing)return;
    const Cpu saved=c;
    cd.servicing=true;c.A0=interrupt;c.A1=0x8000f800;result(m,c.A1);
    Dispatcher_Call(c,m,fn);c=saved;cd.servicing=false;
}
void pump_sync(Cpu& c,Memory& m){
    if(!cd.sync_pending)return;
    cd.sync_pending=false;callback(c,m,cd.sync,cd.interrupt);
}
int sector_size(){return cd.mode&0x20?2340:cd.mode&0x10?2328:2048;}
bool copy_sector(Memory& m,int lba,u32 dst,u32 offset,unsigned bytes){
    if(lba<0 || !game_disc)return false;
    u8 buffer[2352];
    const u8* raw=buffer;
#ifdef NFS4_DIRECT_DRAWS
    if((preloading(lba)
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
        ||(scan.sliced&&game_disc->cached_effect(u32(lba)))
#endif
       )&&!(cd.mode&0x40)&&!cd.xa_only){
        raw=game_disc->effect_sector(lba,buffer,preload_fills);
        if(!raw)return false;
    }else
#endif
    if(!game_disc->raw_sector(lba,buffer)){
#ifdef __SWITCH__
        // Retry the same sector once on a menu SD read error. No callback,
        // FIFO or clock adjustment until the requested bytes are available.
        if(Display_RaceActive||!game_disc->menu_sector(u32(lba)))return false;
        if(!game_disc->raw_sector(lba,buffer)){
            static int reported=-1;
            if(reported!=lba)switch_checkpoint("Menu disc read failed at LBA %d",lba);
            reported=lba;
            return false;
        }
#else
        return false;
#endif
    }
    const unsigned begin=sector_size()==2340?12:24;
    if(offset>2352-begin || bytes>2352-begin-offset)return false;
    m.stage_overlay(lba);
    // Keep overlay detection and arena checks. Plain RAM transfers only
    // need one checked span per sector, not 2048 bus address lookups.
    if(auto* target=m.mapped_span(dst,bytes,true))
        std::memcpy(target,raw+begin+offset,bytes);
    else for(unsigned i=0;i<bytes;++i)m.WriteU8(dst+i,raw[begin+offset+i]);
    return true;
}
void command(Cpu& c,Memory& m,u32 dst){
    const unsigned op=u8(c.A0);const u32 p=c.A1;
    if(p && (op==2||op==3||op==6||op==0x15||op==0x16||op==0x1b)){
        cd.lba=(decimal(m.ReadU8(p))*60+decimal(m.ReadU8(p+1)))*75+decimal(m.ReadU8(p+2))-150;
        cd.sector_in_fifo=-1;cd.fifo_offset=0;cd.reading=false;
        ++cd.seek_generation;
    }
    if(game_disc&&cd.lba>=0&&game_disc->streamed_sector(u32(cd.lba))&&(op==2||op==6||op==0x1b))
        game_disc->hint_stream(u32(cd.lba));
    cd.result={};cd.interrupt=2;
    switch(op){
        case 0x01:case 0x02:case 0x07:case 0x15:case 0x16:break;
        case 0x08:case 0x09:case 0x0a:
            cd.status=2;cd.reading=false;cd.xa_only=false;stream_stop();xa_reset();m.cancel_overlay();break;
        case 0x0b:cd.muted=true;break;
        case 0x0c:cd.muted=false;break;
        case 0x0d:if(p){cd.file=m.ReadU8(p);cd.channel=m.ReadU8(p+1);}break;
        case 0x0e:if(p)cd.mode=m.ReadU8(p);break;
        case 0x0f:cd.result[1]=cd.mode;cd.result[3]=cd.file;cd.result[4]=cd.channel;break;
        case 0x13:cd.result[1]=cd.result[2]=1;break;
        case 0x14:{
            u8 msf[3];position(p&&m.ReadU8(p)==1?0:733165440/2352,msf);
            cd.result[1]=msf[0];cd.result[2]=msf[1];break;
        }
        case 0x06:case 0x1b:
            cd.status=0x22;cd.xa_only=op==0x1b&&(cd.mode&0x40);
            cd.reading=!(op==0x1b && stream_seek(cd.lba) && cd.xa_only);
            cd.last_sector=std::chrono::steady_clock::now();m.stage_overlay(cd.lba);break;
        default:unavailable("CD control command",op);
    }
    cd.result[0]=cd.status;result(m,dst);cd.sync_pending=true;c.V0=1;
#if defined(NFS4_DIRECT_DRAWS) && (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__))
    // A menu asset seek can finish at the next safe interrupt boundary.
    // Don't wait thousands of empty iterations between adjacent files.
    if(!Display_RaceActive&&game_disc&&game_disc->menu_sector(u32(cd.lba))&&
       !(cd.mode&0x40)&&!cd.xa_only&&!cd.servicing)
        poll_countdown=std::min(poll_countdown,16u);
#endif
}
void replace(u32& slot,Cpu& c){u32 previous=slot;slot=c.A0;c.V0=previous;}
}
#ifdef NFS4_DIRECT_DRAWS
// Only the synchronous sound-bank refill in ResetGame may ask for data
// ahead of the drive clock. The game still owns every read and callback.
static std::chrono::steady_clock::time_point preload_start;
// Once a race is being displayed, the regular systemtask calls continue
// servicing the same stream. Never block presentation for a music refill.
// No synthetic CD interrupts, sample consumption or writes to the ring.
namespace {
struct MusicRefill {
    u32 object=0,start=0,scene=0;
    bool active=false;
    bool sample(Memory& m,u32 player,u32& threshold,u32& buffered)const{
        if(!player||(player&3)||!m.mapped_span(player,0xa8,false))return false;
        const bool ready=m.ReadU32(player+0x8c)!=0;
        buffered=ready?m.ReadU32(player+0xa4):0;
        const bool streaming=m.ReadU32(player+0x88)&&!m.ReadU32(player+0x1c);
        const bool more=m.ReadU32(player+0x14)==2||
            (ready&&int32_t(buffered)<int32_t(m.ReadU32(player+0xa0)));
        threshold=streaming&&more?m.ReadU32(player+0x84):0;
        return true;
    }
} refill;
}
bool defer_music_refill(Cpu& c,Memory& m){
    const auto scene=graphics_scene_number();
    if(!scene||!Display_RaceActive)return false;
    const auto player=m.ReadU32(c.GP+0x1d8);
    u32 threshold,buffered;
    if(!refill.sample(m,player,threshold,buffered))return false;
    refill={player,c.S3-256,scene,true};
    if(full_race_test())log_line("Music refill deferred scene %u buffered %u threshold %u",scene,buffered,threshold);
    return true;
}
void observe_music_refill(Cpu& c,Memory& m){
    if(!refill.active)return;
    u32 threshold,buffered;
    if(!Display_RaceActive||m.ReadU32(c.GP+0x1d8)!=refill.object||
       !refill.sample(m,refill.object,threshold,buffered)){
        refill.active=false;return;
    }
    const auto ticks=m.ReadU32(0x8013ef8c)-refill.start;
    const bool ready=int32_t(threshold)>0&&int32_t(buffered)>=int32_t(threshold);
    if(!ready&&ticks<256)return;
    if(full_race_test())log_line("Music refill %s scene %u ticks %u buffered %u threshold %u",
        ready?"ready":"timeout",refill.scene,ticks,buffered,threshold);
    refill.active=false;
}
void measure_music_wait(bool enter){
    if(enter)refill.active=false;
    if(!full_race_test()||!graphics_scene_number())return;
    using namespace std::chrono;
    static steady_clock::time_point start;
    if(enter)start=steady_clock::now();
    else log_line("Music buffer wait scene %u us %u",graphics_scene_number(),
                  unsigned(duration_cast<microseconds>(steady_clock::now()-start).count()));
}
bool bank_data_pending(){
    return preloading(cd.lba)&&!cd.servicing&&!(cd.mode&0x40)&&!cd.xa_only&&
           (cd.sync_pending||(cd.reading&&cd.ready));
}
void shared_audio_preload(bool enter){
    // The initial load also establishes music and simulation timing. Only
    // accelerate a reset while an existing race image is being displayed.
    if(enter ? !graphics_scene_number() : !shared_preload)return;
    shared_preload=enter;
    if(enter){
        preload_sectors=preload_fills=0;
        preload_start=std::chrono::steady_clock::now();
    }else if(full_race_test()){
        const auto elapsed=std::chrono::steady_clock::now()-preload_start;
        log_line("Shared audio preload scene %u sectors %u us %u fills %u",graphics_scene_number(),
                 preload_sectors,unsigned(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()),
                 preload_fills);
    }
}
void race_audio_preload(bool enter){
    if(enter){
        audio_preload=true;
        preload_sectors=preload_fills=0;
        preload_start=std::chrono::steady_clock::now();
    }else{
        audio_preload=false;
        if(full_race_test()){
            const auto elapsed=std::chrono::steady_clock::now()-preload_start;
            log_line("Race audio preload scene %u sectors %u us %u fills %u",graphics_scene_number(),
                     preload_sectors,unsigned(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()),
                     preload_fills);
        }
    }
}
#endif
bool cd_muted(){return cd.muted;}
unsigned cd_sector_rate(){return cd.mode&128?150:75;}
#if defined(NFS4_DIRECT_DRAWS) && (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__))
static bool waiting_for_menu=false;
void menu_load_poll(Cpu& c,Memory& m){
    // The resource loader rechecks its handles after each callback. While
    // closing a video, outstanding file operations also need to drain.
    // No change to the drive clock during playback, XA or active races.
    static u32 start=0;
    static unsigned polls=0;
    if(!Display_RaceActive&&!waiting_for_menu&&!cd.servicing&&!cd.data&&
       !(cd.mode&0x40)&&!cd.xa_only&&(cd.sync_pending||(cd.reading&&cd.ready))){
        const auto tick=vblank_count();
        if(tick!=start){start=tick;polls=0;}
        if(polls<128){
            ++polls;
            waiting_for_menu=true;
            poll_countdown=1;
            Interrupts_Poll(c,m);
            waiting_for_menu=false;
            return;
        }
    }
    simulation_poll(c,m);
}
#ifdef __SWITCH__
void switch_menu_load_poll(Cpu& c,Memory& m,u32 site,u32& report){
    if(Display_RaceActive){simulation_poll(c,m);return;}
    // A deadline per invocation also covers nested FILE_waitop calls. Only
    // a persistent wait touches the SD log (first at 2 s, then every 5 s).
    const u32 now=vblank_count();
    if(!report)report=now+120;
    else if(int32_t(now-report)>=0){
        report=now+300;
        switch_checkpoint("Menu wait %08x field %u LBA %d FIFO %d+%u mode %02x read %d sync %d ready %08x data %08x",
                          site,now,cd.lba,cd.sector_in_fifo,cd.fifo_offset,unsigned(cd.mode),
                          int(cd.reading),int(cd.sync_pending),cd.ready,cd.data);
        // tScreen has two tShapeInformation records, 0x28 bytes apart.
        if(site==0x8002612cu){
            if(const auto* shapes=m.mapped_span(c.S1,0x50,false))
                switch_checkpoint("Screen shapes %.16s (%08x) %.16s (%08x)",
                    reinterpret_cast<const char*>(shapes+0x14),m.ReadU32(c.S1+0x0c),
                    reinterpret_cast<const char*>(shapes+0x3c),m.ReadU32(c.S1+0x34));
        }
    }
    menu_load_poll(c,m);
}
#endif
#endif
void tick_cd(Cpu& c,Memory& m){
    if(cd.servicing)return;
    pump_sync(c,m);
    if(!cd.reading||(!cd.ready&&!cd.xa_only))return;
    using namespace std::chrono;
    const auto now=steady_clock::now();
    const auto interval=microseconds(cd.mode&128?6667:13333);
#ifdef NFS4_DIRECT_DRAWS
    // Rebase on real time after a burst. Never advance XA.
    const bool menu=!Display_RaceActive && game_disc && game_disc->menu_sector(u32(cd.lba)) &&
                    !(cd.mode&0x40) && !cd.xa_only && cd.ready && !cd.data &&
                    (cd.sector_in_fifo<0 || cd.fifo_offset!=0);
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    const bool drain=waiting_for_menu&&!Display_RaceActive&&!cd.data&&cd.ready&&
        !(cd.mode&0x40)&&!cd.xa_only&&cd.lba>=0&&game_disc&&
        (cd.sector_in_fifo<0||cd.fifo_offset!=0);
#else
    constexpr bool drain=false;
#endif
    if(menu||drain){
        // Only issue the next early sector once the preceding callback
        // consumed its FIFO. A seek, audio stream or stalled reader must
        // never inherit a backlog of synthetic drive time.
        cd.last_sector=now-interval;
    }else if(preloading(cd.lba)&&!(cd.mode&0x40)&&!cd.xa_only&&cd.ready){
        cd.last_sector=now-interval;
        ++preload_sectors;
        if(scan.sliced)++scan.sectors;
    }
#endif
    for(unsigned n=0;n<8 && cd.reading && now-cd.last_sector>=interval;++n){
#if (defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)) || defined(__SWITCH__)
        // A seek can already be reading this sector on the I/O thread.
        // Leave the deadline and FIFO untouched until the transfer finishes.
        // The number of callbacks per poll is separate from the lifetime
        // of a pending read. Issuing a second blocking read for the same
        // sector can stall both the music clock and the scene producer.
        // Failed requests retire to Empty and use the synchronous path.
#ifdef __vita__
        const bool defer_pending=Display_RaceActive||now-cd.last_sector<8*interval;
#else
        const bool defer_pending=now-cd.last_sector<8*interval;
#endif
        if(cd.lba>=0&&game_disc&&game_disc->streamed_sector(u32(cd.lba))&&!(cd.mode&0x40)&&!cd.xa_only&&
           !preloading(cd.lba)&&defer_pending&&
           !(scan.sliced&&game_disc->cached_effect(u32(cd.lba)))&&
           game_disc->loading_sector(u32(cd.lba)))break;
#endif
        cd.last_sector+=interval;
        if(cd.mode&0x40){
            u8 raw[2352];
            if(!game_disc->raw_sector(cd.lba,raw)){cd.reading=false;cd.interrupt=5;return;}
            if(raw[18]&4){
                if(!(cd.mode&8)||(raw[16]==cd.file&&raw[17]==cd.channel))xa_sector(raw,cd.muted);
                ++cd.lba;continue;
            }
            if(cd.xa_only){++cd.lba;continue;}
        }
        const unsigned gen=cd.seek_generation;
        cd.sector_in_fifo=cd.lba;cd.fifo_offset=0;
        callback(c,m,cd.ready,1);
        if(gen!=cd.seek_generation)break;
        ++cd.lba;m.stage_overlay(cd.lba);callback(c,m,cd.data,1);
#ifdef NFS4_DIRECT_DRAWS
        // During a menu load the game's ready handler can drain a run of
        // sectors. Keep the same seek and FIFO guards on every iteration.
        if(menu&&cd.reading&&cd.ready&&!cd.data&&cd.fifo_offset&&!cd.sync_pending&&
           !(cd.mode&0x40)&&!cd.xa_only&&game_disc->menu_sector(u32(cd.lba))){
            if(n<7)cd.last_sector=now-interval;
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
            else poll_countdown=std::min(poll_countdown,32u);
#endif
        }
#endif
    }
}
void LibCd_CdInit(Cpu& c,Memory& m){cd={};stream_stop();xa_reset();spu_cd_init();cd.result[0]=cd.status;m.cancel_overlay();c.V0=game_disc!=nullptr;}
void LibCd_CdReset(Cpu& c,Memory& m){LibCd_CdInit(c,m);}
void LibCd_CdControl(Cpu& c,Memory& m){command(c,m,c.A2);}
void LibCd_CdControlF(Cpu& c,Memory& m){command(c,m,0);}
void LibCd_CdControlB(Cpu& c,Memory& m){command(c,m,c.A2);pump_sync(c,m);}
void LibCd_CdSync(Cpu& c,Memory& m){pump_sync(c,m);result(m,c.A1);c.V0=cd.interrupt;}
void LibCd_CdFlush(Cpu& c,Memory&){cd.interrupt=2;cd.sync_pending=false;cd.sector_in_fifo=-1;c.V0=0;}
void LibCd_CdSyncCallback(Cpu& c,Memory&){replace(cd.sync,c);}
void LibCd_CdReadyCallback(Cpu& c,Memory&){replace(cd.ready,c);}
void LibCd_CdDataCallback(Cpu& c,Memory&){replace(cd.data,c);}
void LibDs_DsReadyCallback(Cpu& c,Memory&){replace(cd.ds_ready,c);}
void LibDs_DsDataCallback(Cpu& c,Memory&){replace(cd.ds_data,c);}
void LibCd_CdReady(Cpu& c,Memory& m){
    pump_sync(c,m);result(m,c.A1);
    if(!cd.reading || cd.servicing){c.V0=0;return;}
    cd.sector_in_fifo=cd.lba++;cd.fifo_offset=0;
    callback(c,m,cd.ready,1);callback(c,m,cd.data,1);c.V0=1;
}
void LibCd_CdRead(Cpu& c,Memory& m){
    cd.mode=u8(c.A2);const int size=sector_size();cd.interrupt=2;
    for(int i=0;i<int32_t(c.A0);++i)if(!copy_sector(m,cd.lba+i,c.A1+u32(i)*size,0,size)){
        cd.interrupt=5;cd.result[0]=0x41;cd.result[1]=1;break;
    }
    c.V0=1;
}
void LibCd_CdReadSync(Cpu& c,Memory& m){result(m,c.A1);c.V0=cd.interrupt==5?0xffffffffu:0;}
void LibCd_CdGetSector(Cpu& c,Memory& m){
    if(cd.sector_in_fifo<0){cd.sector_in_fifo=cd.lba;cd.fifo_offset=0;}
    const unsigned bytes=std::min(unsigned(sector_size())-cd.fifo_offset,c.A1*4);
    c.V0=copy_sector(m,cd.sector_in_fifo,c.A0,cd.fifo_offset,bytes);
    if(c.V0)cd.fifo_offset+=bytes;
}
void LibCd_CdDataSync(Cpu& c,Memory&){c.V0=0;}
void LibCd_CdSearchFile(Cpu& c,Memory& m){
    std::string path;
    for(unsigned i=0;i<256;++i){char ch=char(m.ReadU8(c.A1+i));if(!ch)break;path+=ch;}
    DiscFile f;
    if(!game_disc || !game_disc->find(path.c_str(),f)){c.V0=0;return;}
    u8 pos[4]{};position(f.sector,pos);
    for(unsigned i=0;i<4;++i)m.WriteU8(c.A0+i,pos[i]);
    m.WriteU32(c.A0+4,f.bytes);
    const auto name=path.substr(path.find_last_of("/\\")+1);
    for(unsigned i=0;i<16;++i)m.WriteU8(c.A0+8+i,i<name.size()?name[i]:0);
    c.V0=c.A0;
}
}
