#include "disc.hpp"
#include "disc_cache.hpp"
#include <new>
#include "race_latency.hpp"
#include "phase.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>

namespace nfs4vita {
static u32 little(const u8 *p) {
    return u32(p[0]) | (u32(p[1])<<8) | (u32(p[2])<<16) | (u32(p[3])<<24);
}
Disc::~Disc(){
#if defined(NFS4_DIRECT_DRAWS) && (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__))
    release_menu();
#endif
    delete banks;delete ahead;if(image)std::fclose(image);}
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
// ResetGame can request a different subset of the common sounds at the
// results screen. Retain complete raw sectors (including the XA headers)
// separately from both the rotating music blocks and the per-course bank.
void Disc::warm_shared_bank(){
    constexpr unsigned limit=256;
    if(shared_bank||!shared_fx.bytes||shared_fx.bytes>limit*2048u)return;
    const unsigned n=(shared_fx.bytes+2047u)/2048u;
    if(shared_fx.sector>0x7fffffffu/sector_size-n)return;
    std::unique_ptr<u8[]> data(new(std::nothrow) u8[n*sector_size]);
    if(!data)return;
    // Before starting read-ahead, sector_bytes reads aligned 32-sector
    // batches and observes split-image boundaries. Publish only on success.
    for(unsigned i=0;i<n;++i)
        if(!sector_bytes(shared_fx.sector+i,0,sector_size,data.get()+i*sector_size))return;
    shared_bank=std::move(data);
    log_line("Shared sound bank cached %u sectors",n);
}
#endif
#if defined(NFS4_DIRECT_DRAWS) && (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__))
void Disc::release_menu(){
    if(!menu)return;
    log_line("Menu cache blocks %u hits %u",menu->accepted,menu->served);
    delete menu;menu=nullptr;
}
void Disc::warm_menu(){
    // Read the BIGF directory from this image. Keep menu I/O separate from
    // the eight rolling audio/video blocks and never wait for a cache miss.
    DiscFile archive{};
    if(menu||!stream_start||!find("ZZZFE.VIV",archive)||archive.sector>=stream_start)return;
    u8 header[16];
    if(!read(archive,0,header,16)||std::memcmp(header,"BIGF",4))return;
    auto be=[](const u8* p){return (u32(p[0])<<24)|(u32(p[1])<<16)|(u32(p[2])<<8)|p[3];};
    const u32 count=be(header+8),end=be(header+12);
    if(!count||end<16||end>65536||count>(end-16)/9||end>archive.bytes)return;
    std::unique_ptr<u8[]> data(new(std::nothrow) u8[end]);
    if(!data||!read(archive,0,data.get(),end))return;
    u32 blocks[MenuCache::slots],used=0;
    auto queue=[&](u32 sector,u32 skip,u32 bytes){
        if(!bytes||sector>=stream_start||bytes>512*1024)return;
        const u32 last=sector+((skip&2047)+bytes-1)/2048;
        if(last>=stream_start)return;
        for(u32 k=sector&~(block_sectors-1);k<=last&&used<MenuCache::slots;k+=block_sectors)
            if(std::find(blocks,blocks+used,k)==blocks+used)blocks[used++]=k;
    };
    DiscFile room{};
    if(find("ZSHOW.PSH",room))queue(room.sector,0,room.bytes);
    const u8* entry=data.get()+16;
    const u8* limit=data.get()+end;
    for(u32 i=0;i<count;++i){
        if(limit-entry<9)return;
        const auto offset=be(entry),bytes=be(entry+4);
        const auto* name=entry+8;
        const auto* stop=std::find(name,limit,0);
        if(stop==limit||offset>archive.bytes||bytes>archive.bytes-offset)return;
        entry=stop+1;
        if(stop-name>31)continue;
        char key[32]{};
        for(auto p=name;p!=stop;++p)key[p-name]=char(std::toupper(*p));
        const bool car=stop-name==11&&!std::strncmp(key,"ZZ",2)&&!std::strcmp(key+6,"1.PSH");
        // Returning from a track reloads one of the six main screens,
        // the video tiles and their descriptors in the same display field.
        if(!std::strncmp(key,"ZMAIN",5)||!std::strcmp(key,"ZACTRL.PSH")||
           !std::strcmp(key,"ZCARSB.PSH")||car||!std::strcmp(key,"DCT.BIN")||!std::strcmp(key,"ZTRACK.PSH")||
           !std::strcmp(key,"ZCARS.PSH")||!std::strncmp(key,"ZYTR",4)||
           !std::strncmp(key,"ZYVID",5)||!std::strncmp(key,"ZYVDA",5))
            queue(archive.sector+offset/2048,offset,bytes);
    }
    // High-detail car archives are separate ISO files. Only cache those
    // that are in the front-end region, not track or race packages.
    u8 directory[2048];
    for(u32 pos=0;pos<root.bytes;pos+=2048){
        if(!sector(root.sector+pos/2048,directory))return;
        const u32 n=std::min(2048u,root.bytes-pos);
        for(u32 j=0;j<n&&directory[j];j+=directory[j]){
            const auto* e=directory+j;
            if(e[0]<34||e[0]>n-j||e[32]>e[0]-33)return;
            if(e[32]>=12&&!(e[25]&2)&&!std::memcmp(e+33,"ZZZ",3)&&!std::memcmp(e+40,"H.VIV",5)
               &&little(e+2)>archive.sector)queue(little(e+2),0,little(e+10));
        }
    }
    if(!used)return;
    auto* cache=new(std::nothrow) MenuCache;
    if(!cache)return;
    if(!cache->start(source,!base.empty())){delete cache;return;}
    menu=cache;
    for(unsigned i=0;i<used;++i)menu->request(blocks[i]);
}
#endif
void Disc::start_streaming(bool race){
    if(source.empty())return;
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    // A menu may have created the reader already. Still warm the shared
    // effects before the race as usual, not on the title screen.
    if(race && !Display_RaceActive)warm_shared_bank();
#endif
    if(ahead)return;
    ahead=new(std::nothrow) DiscCache<block_sectors,sector_size>;
    if(ahead&&!ahead->start(source,!base.empty())){delete ahead;ahead=nullptr;}
    log_line("Disc read-ahead worker %u",unsigned(ahead!=nullptr));
}
void Disc::hint_stream(u32 lba){
    if(!ahead||lba>0x7fffffffu/sector_size)return;
    const auto first=lba&~(block_sectors-1);
    ahead->request(first);
    // Keep the next two blocks in flight even on a seek near the end of
    // a song. Only the I/O thread reads them, the CD clock controls delivery.
    ahead->request(first+block_sectors);
    if(lba-first>=block_sectors/2)ahead->request(first+2*block_sectors);
}
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
bool Disc::cached_effect(u32 lba)const{
    return (shared_bank&&shared_effect_sector(lba))||
           (banks&&std::find(banks->keys,banks->keys+banks->used,lba)!=banks->keys+banks->used);
}
bool Disc::loading_sector(u32 lba){
    if(!ahead||lba-block_first<block_count||!ahead->in_flight(lba))return false;
    ++deferred_polls;
    return true;
}
#endif
void Disc::report_streaming()const{
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    if(ahead)log_line("Race disc pending polls %u",deferred_polls);
#endif
    if(ahead)log_line("Race disc requests %u cached sectors %u fallback sectors %u",
                      ahead->accepted,ahead->served,ahead->missed);
}
bool Disc::open(const char *path) {
#if defined(NFS4_DIRECT_DRAWS) && (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__))
    release_menu();
#endif
    if (image) std::fclose(image);
    delete ahead;ahead=nullptr;
    delete banks;banks=nullptr;
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    shared_bank.reset();deferred_polls=0;
#endif
    source=path;
    base.clear(); part=-1; block_count=0;
    image=std::fopen(path,"rb");
    if(!image)base=path;
    root={};
    u8 pvd[2048];
    if (!sector(16,pvd) || std::memcmp(pvd,"\1CD001\1",7)!=0 ||
        pvd[156]<34 || !(pvd[181]&2)) return false;
    root={little(pvd+158),little(pvd+166)};
#ifdef NFS4_DIRECT_DRAWS
    // Resolve the optional common effects bank from this disc's own directory.
    // Missing files keep the original sector clock.
    if(!find("ZZZZWZZZ.VIV",shared_fx))shared_fx={};
    // On the supported disc, menu assets precede the first music archive.
    // Music, DCT previews and STR movies keep their normal delivery clocks.
    DiscFile music{};
    stream_start=find("ZZZZAMUS.VIV",music)?music.sector:0;
#if (defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)) || defined(__SWITCH__)
    if(stream_start)start_streaming(false);
    warm_menu();
#endif
#endif
    return true;
}
bool Disc::sector(u32 lba,u8 *data) {
    return sector_bytes(lba,24,2048,data);
}
const u8* Disc::effect_sector(u32 lba,u8* fallback,unsigned& fills){
    static_assert(BankCache::bytes==sector_size);
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    if(shared_bank&&shared_effect_sector(lba))
        return shared_bank.get()+sector_size*(lba-shared_fx.sector);
#endif
    if(!banks)banks=new(std::nothrow) BankCache;
    if(!banks){
        ++fills;
        return raw_sector(lba,fallback)?fallback:nullptr;
    }
    return banks->fetch(lba,[this](u32 id,u8* bytes){return raw_sector(id,bytes);},fills);
}
bool Disc::raw_sector(u32 lba,u8 *data) {
#if defined(NFS4_DIRECT_DRAWS) && (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__))
    if(menu&&!Display_RaceActive&&menu_sector(lba)&&menu->get(lba,0,sector_size,data))return true;
#endif
    if(streamed_sector(lba)&&lba<=0x7fffffffu/sector_size){
        hint_stream(lba);
        if(ahead->get(lba,0,sector_size,data))return true;
        // No waiting on the worker. Read just the required sector on a
        // late or failed prefetch. CD timers and callbacks stay synchronous.
        ++ahead->missed;
    }
    return sector_bytes(lba,0,sector_size,data);
}
bool Disc::sector_bytes(u32 lba,unsigned offset,unsigned count,u8 *data) {
    if(lba-block_first<block_count){
        std::memcpy(data,block+(lba-block_first)*sector_size+offset,count);
        return true;
    }
    ScopedPhase timing(Phase::Disc);
    NFS4_MEASURE_RACE(BlockRead);
    block_count=0;
    const bool stream=streamed_sector(lba)&&count==sector_size;
    block_first=stream?lba:lba&~(block_sectors-1);
    u32 file_sector=block_first;
    if(!base.empty()){
        constexpr u32 sectors_per_part=1024;
        static_assert(sectors_per_part%block_sectors==0);
        const int needed=int(lba/sectors_per_part);
        if(part!=needed || !image){
            if(image)std::fclose(image);
            char suffix[16];
            std::snprintf(suffix,sizeof(suffix),".%03d",needed);
            image=std::fopen((base+suffix).c_str(),"rb");
            part=needed;
        }
        file_sector%=sectors_per_part;
    }
    if(!image || file_sector>0x7fffffffu/sector_size ||
       std::fseek(image,static_cast<long>(sector_size*file_sector),SEEK_SET)!=0)return false;
    block_count=std::fread(block,sector_size,stream?1:block_sectors,image);
    if(lba-block_first>=block_count)return false;
    std::memcpy(data,block+(lba-block_first)*sector_size+offset,count);
    return true;
}
bool Disc::read(const DiscFile& f,u32 offset,void *target,u32 bytes) {
    if(offset>f.bytes || bytes>f.bytes-offset) return false;
    u8 sector_data[2048]; auto *dst=static_cast<u8*>(target);
    while(bytes) {
        if(!sector(f.sector+offset/2048,sector_data))return false;
        u32 within=offset%2048, n=std::min(bytes,2048u-within);
        std::memcpy(dst,sector_data+within,n);
        dst+=n;offset+=n;bytes-=n;
    }
    return true;
}
bool Disc::find(const char *path,DiscFile& result) {
    DiscFile dir=root;
    u8 data[2048];
    while(*path=='/' || *path=='\\') ++path;
    while(*path) {
        const char *end=path+std::strcspn(path,"/\\");
        auto count=static_cast<unsigned>(end-path);
        const char *version=static_cast<const char*>(std::memchr(path,';',count));
        if(version) count=static_cast<unsigned>(version-path);
        bool found=false, is_dir=false;
        for(u32 pos=0;pos<dir.bytes && !found;pos+=2048) {
            if(!sector(dir.sector+pos/2048,data))return false;
            const u32 valid=std::min(2048u,dir.bytes-pos);
            for(u32 i=0;i<valid && data[i];i+=data[i]) {
                const u8 *e=data+i;
                if(e[0]<34 || e[0]>valid-i || e[32]>e[0]-33)return false;
                unsigned len=0;
                while(len<e[32] && e[33+len]!=';')++len;
                if(len!=count)continue;
                unsigned j=0;
                while(j<len && std::toupper(static_cast<unsigned char>(path[j]))==std::toupper(e[33+j]))++j;
                if(j!=len)continue;
                result={little(e+2),little(e+10)};
                is_dir=(e[25]&2)!=0;found=true;break;
            }
        }
        if(!found)return false;
        path=end;
        while(*path=='/' || *path=='\\')++path;
        if(!*path)return !is_dir;
        if(!is_dir)return false;
        dir=result;
    }
    return false;
}
bool Disc::load_boot(Memory& mem,Cpu& cpu) {
    DiscFile exe{};
    u8 data[2048];
    if (!find("SLUS_008.26",exe) || !read(exe,0,data,sizeof(data)) ||
        std::memcmp(data,"PS-X EXE",8)!=0 || little(data+0x10)!=0x801d0404 ||
        little(data+0x18)!=0x801d0000 || little(data+0x1c)!=28672 ||
        exe.bytes<2048+28672)return false;
    for(u32 pos=0;pos<28672;pos+=sizeof(data)) {
        if(!read(exe,2048+pos,data,sizeof(data)))return false;
        for(u32 i=0;i<sizeof(data);i+=4)mem.WriteU32(0x801d0000+pos+i,little(data+i));
    }
    cpu={};cpu.SP=cpu.FP=0x801ffff0;
    select_overlay(Overlay::main);
    return true;
}
}
