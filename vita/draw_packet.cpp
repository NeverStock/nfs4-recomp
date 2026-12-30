#ifdef NFS4_PROJECTED_PRECISION
#include "draw_packet.hpp"
#include "platform.hpp"
#include "road_mesh.hpp"
#ifdef NFS4_DRAW_PACKET_VERIFY
#include "projected_state.hpp"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <vector>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <thread>
#endif

namespace nfs4vita {
namespace {

void encode(u8* out,const DrawPacket& p){
    const auto store=[](u8* dest,u32 value){std::memcpy(dest,&value,4);};
    const unsigned stride=p.flat?8:12;
    if(!p.flat)out[3]=u8(p.count*3);
    for(unsigned i=0;i<p.count;++i){
        const auto& v=p.vertex[i];
        u8* xy=out+8+stride*i;
        if(!p.flat||i==0){
            const u32 colour=i==0?(v.colour&0xffffffu)|(u32(p.command)<<24):v.colour;
            store(xy-4,colour);
        }
        store(xy,v.xy);
        if(p.full_texture)store(xy+4,v.uv);
        else if(i<2){
            const u16 material=i==0?p.clut:p.page;
            store(xy+4,v.uv|(u32(material)<<16));
        }else std::memcpy(xy+4,&v.uv,2);
    }
}

struct Job { u8* destination; DrawPacket packet; };
struct Batch {
    std::array<Job,48> jobs;
    unsigned used=0;
};
std::array<Batch,4> batches;
std::atomic<unsigned> published{0},completed{0},road_packets{0},car_packets{0};
std::atomic<unsigned> direct_packets{0};
unsigned next_batch=0,barriers=0;
Memory* active_memory=nullptr;

struct NativePolygon {
    u8* destination=nullptr;
    u32 address=0;
    DrawPacket packet;
    bool intact=false;
};
constexpr unsigned polygon_capacity=8192;
constexpr u16 pending_word=0x8000u,index_mask=pending_word-1;
static_assert(polygon_capacity<=index_mask);
std::vector<NativePolygon> polygons;
// The first word is a live ordering link. The high bit marks payload words
// that still live in the polygon, with their original bytes available on demand.
std::array<u16,0x200000/4> polygon_words{};
Memory* polygon_memory=nullptr;
unsigned next_polygon=0;
struct PolygonStats { unsigned queued[2]{},drawn[2]{},restored=0,discarded=0,replaced=0; } polygon_stats;

unsigned payload_words(const DrawPacket& p){return p.flat?7u:3u*p.count;}

u32 polygon_word(const DrawPacket& p,unsigned word){
    if(!word)return (p.vertex[0].colour&0xffffffu)|(u32(p.command)<<24);
    if(p.flat){
        const auto& v=p.vertex[(word-1)/2];
        return word&1?v.xy:v.uv;
    }
    const auto& v=p.vertex[word/3];
    const unsigned field=word%3;
    return field==0?v.colour:field==1?v.xy:v.uv;
}

void restore_word(u32 address,u16& link){
    if(!(link&pending_word))return;
    auto& polygon=polygons[(link&index_mask)-1];
    const unsigned offset=address-polygon.address;
    const auto value=polygon_word(polygon.packet,offset/4-1);
    std::memcpy(polygon.destination+offset,&value,4);
    link&=index_mask;
    ++polygon_stats.restored;
}

void detach_word(u16& link){
    if(!link)return;
    polygons[(link&index_mask)-1].intact=false;
    polygon_stats.discarded+=bool(link&pending_word);
    link=0;
}

void retire_polygon(unsigned slot){
    auto& polygon=polygons[slot];
    if(!polygon.destination)return;
    for(unsigned i=0;i<=payload_words(polygon.packet);++i){
        const u32 address=polygon.address+4*i;
        auto& link=polygon_words[address/4];
        if((link&index_mask)!=slot+1)continue;
        restore_word(address,link);
        link=0;
    }
    polygon={};
}

void publish(){
    ++next_batch;
    published.store(next_batch,std::memory_order_release);
    signal_list_worker();
}

void wait_for_batches(){
    while(completed.load(std::memory_order_acquire)!=next_batch){
#ifdef __vita__
        sceKernelDelayThread(20);
#else
        std::this_thread::yield();
#endif
    }
}

}

DrawPacketScope::DrawPacketScope(Memory& m):memory(m),
    active(!active_memory&&!race_test_serial_packets()&&!native_polygons_enabled()&&ensure_list_worker()){
    if(active)active_memory=&m;
}
DrawPacketScope::~DrawPacketScope(){
    if(!active)return;
    memory.flush_draw_packets();
    active_memory=nullptr;
}

bool draw_packet_worker_active(){return active_memory!=nullptr;}

bool queue_draw_packet(Memory& m,u32 address,const DrawPacket& p){
    if(active_memory!=&m||(address&3)||(address&0x1fffffffu)>=0x200000u)return false;
    const unsigned bytes=p.flat?32:4+12*p.count;
    const u32 off=address&0x1fffffu;
    if(off<0x10800u&&off+bytes>0x10000u)return false;
    auto* dest=m.mapped_span(address,bytes,true);
    if(!dest)return false;
    if(next_batch-completed.load(std::memory_order_acquire)==batches.size())wait_for_batches();
    auto& batch=batches[next_batch%batches.size()];
    batch.jobs[batch.used++]={dest,p};
    m.defer_draw_packet(address,bytes);
    if(batch.used==batch.jobs.size())publish();
    return true;
}

void write_draw_packet(Memory& m,u32 address,const DrawPacket& p){
#ifdef NFS4_DIRECT_DRAWS
    direct::legacy("primitive write",address);
#endif
    auto* dest=m.mapped_span(address,p.flat?32:4+12*p.count,true);
    if(!dest)unavailable("validated draw packet destination",address);
    encode(dest,p);
}

bool queue_native_polygon(Memory& m,u32 address,u8* destination,const DrawPacket& packet){
    if(!native_polygons_enabled()||!Display_RaceActive||active_memory||
       (polygon_memory&&polygon_memory!=&m)||(address&3)||(address&0x1fffffffu)>=0x200000u)return false;
    const bool supported=packet.flat
        ?native_geometry_enabled&&packet.count==3&&(packet.command==0x24||packet.command==0x26)
        :(packet.count==3&&packet.command==0x34)||(packet.count==4&&packet.command==0x3c);
    if(!supported)return false;
    const auto offset=address&0x1fffffu;
    const unsigned words=payload_words(packet),bytes=4*(1+words);
    if(!destination||destination!=m.native_geometry_destination(address,bytes))return false;
    DrawPacket polygon=packet;
    if(!packet.full_texture){
        // Only the low half of the later UV words belongs to these writers.
        // Observe the intact half even when it belongs to an older polygon.
        polygon.vertex[0].uv|=u32(packet.clut)<<16;
        polygon.vertex[1].uv|=u32(packet.page)<<16;
        const unsigned stride=packet.flat?8:12;
        for(unsigned i=2;i<packet.count;++i)
            polygon.vertex[i].uv=(polygon.vertex[i].uv&0xffffu)|(u32(m.ReadU16(address+14+stride*i))<<16);
        polygon.full_texture=true;
    }
    if(packet.count==4&&(polygon.vertex[3].uv>>16)==0xd155)return false;

    if(polygons.empty())polygons.resize(polygon_capacity);
    auto* index=polygon_words.data()+offset/4;
    unsigned slot=next_polygon;
    const unsigned previous=*index&index_mask;
    if(previous&&polygons[previous-1].intact&&polygons[previous-1].address==offset&&
       payload_words(polygons[previous-1].packet)==words){
        slot=previous-1;
        ++polygon_stats.replaced;
        for(unsigned i=1;i<=words;++i)polygon_stats.discarded+=bool(index[i]&pending_word);
    }else{
        retire_polygon(slot);
        next_polygon=(next_polygon+1)%polygon_capacity;
        // A new packet can overlap several older ones when the visible
        // geometry changes. Discard only the words that it fully supersedes.
        for(unsigned i=0;i<=words;++i)detach_word(index[i]);
    }
    polygons[slot]={destination,offset,polygon,true};
    index[0]=u16(slot+1);
    std::fill_n(index+1,words,u16((slot+1)|pending_word));
    polygon_memory=&m;
    if(!packet.flat)destination[3]=u8(words);
    m.defer_draw_packet(address+4,bytes-4);
    ++polygon_stats.queued[packet.flat];
    return true;
}

const DrawPacket* native_polygon_at(Memory& m,u32 address,unsigned words){
    if(polygon_memory!=&m)return nullptr;
    const unsigned index=polygon_words[address/4];
    if(!index||(index&pending_word))return nullptr;
    const auto& polygon=polygons[index-1];
    if(!polygon.intact||polygon.address!=address||words!=payload_words(polygon.packet))return nullptr;
    ++polygon_stats.drawn[polygon.packet.flat];
    return &polygon.packet;
}

const u8* Memory::ordering_ram(){
    if(polygon_memory!=this)flush_draw_packets();
    return ram;
}

u32 Memory::ordering_header(const u8* ordering,u32 address){
    if(polygon_memory==this)
        restore_word(address,polygon_words[address/4]);
    u32 header;
    std::memcpy(&header,ordering+address,4);
    return header;
}

u8* Memory::native_geometry_destination(u32 address,u32 bytes){
    const u32 offset=address&0x1fffffffu;
    if((offset&3)||offset>=sizeof(ram)||bytes>sizeof(ram)-offset||
       (offset<0x10800u&&offset+bytes>0x10000u))return nullptr;
    return ram+offset;
}

void Memory::materialize_draw_packet_range(u32 off,u32 bytes,PacketAccess access){
    if(polygon_memory!=this){flush_draw_packets();return;}
    const u32 first=std::max(off,packet_start)/4;
    const u32 last=(std::min(off+bytes,packet_limit)+3)/4;
    if(last-first>polygon_capacity*13){flush_draw_packets();return;}
    for(u32 at=first;at<last;++at){
        auto& link=polygon_words[at];
        if(!link)continue;
        if(access!=PacketAccess::Replace)restore_word(4*at,link);
        // Writes to a live link are visible directly. Writes to payload
        // invalidate the typed draw while leaving its other words available.
        if(access!=PacketAccess::Read&&polygons[(link&index_mask)-1].address!=4*at)
            detach_word(link);
    }
}

// All input bytes belong to the queued packet. No worker reads guest state,
// GTE registers, projection tags or ordering links.
void pack_draw_packets(){
    for(unsigned cursor=completed.load(std::memory_order_relaxed);
        cursor!=published.load(std::memory_order_acquire);){
        auto& batch=batches[cursor%batches.size()];
        unsigned road=0,cars=0,direct=0;
        for(unsigned i=0;i<batch.used;++i){
            const auto& job=batch.jobs[i];
            encode(job.destination,job.packet);
            if(job.packet.flat)++cars;
            else ++road;
            if(job.packet.full_texture)++direct;
        }
        batch.used=0;
        road_packets.fetch_add(road,std::memory_order_relaxed);
        car_packets.fetch_add(cars,std::memory_order_relaxed);
        direct_packets.fetch_add(direct,std::memory_order_relaxed);
        completed.store(++cursor,std::memory_order_release);
    }
}

void Memory::flush_draw_packets(){
    if(!packet_limit)return;
    if(polygon_memory==this){
        for(unsigned i=0;i<polygons.size();++i)retire_polygon(i);
        polygon_memory=nullptr;
        next_polygon=0;
        packet_start=0x200000u;
        packet_limit=0;
        return;
    }
    ++barriers;
    if(next_batch-completed.load(std::memory_order_acquire)!=batches.size()&&
       batches[next_batch%batches.size()].used)publish();
    wait_for_batches();
    packet_start=0x200000u;
    packet_limit=0;
}

void report_draw_packets(){
    log_line("Draw-list worker packets: %u world, %u cars, %u barriers",
             road_packets.exchange(0,std::memory_order_relaxed),
             car_packets.exchange(0,std::memory_order_relaxed),barriers);
    barriers=0;
    log_line("Draw-list direct road packets: %u",direct_packets.exchange(0,std::memory_order_relaxed));
    if(native_polygons_enabled()){
        log_line("Native polygons: road %u/%u, cars %u/%u drawn/recorded, %u restored words, %u discarded words, %u reused slots",
                 polygon_stats.drawn[0],polygon_stats.queued[0],polygon_stats.drawn[1],polygon_stats.queued[1],
                 polygon_stats.restored,polygon_stats.discarded,polygon_stats.replaced);
        polygon_stats={};
    }
}

#ifdef NFS4_DRAW_PACKET_VERIFY
DrawPacketAudit::DrawPacketAudit(const Cpu& c):original(c),general(projection_tags::regs.general),
    special(projection_tags::regs.special){}
void DrawPacketAudit::verify(const Cpu& result,Memory& m,u32 address,unsigned bytes,GameFunction reference) const{
    DrawPacket native{};
    if(polygon_memory==&m){
        const u32 offset=address&0x1fffffu;
        const unsigned link=polygon_words[offset/4]&index_mask;
        if(link&&polygons[link-1].intact&&polygons[link-1].address==offset)
            native=polygons[link-1].packet;
    }
    const auto* packet=m.mapped_span(address,bytes,false);
    u8 captured[52]{},tags[13]{};
    std::memcpy(captured,packet,bytes);
    for(unsigned i=0;i<bytes/4;++i)tags[i]=projection_tags::word(address+4*i);
    const auto observed=projection_tags::regs;
    projection_tags::regs.general=general;
    projection_tags::regs.special=special;
    Cpu expected=original;
    reference(expected,m);
    if(std::memcmp(&result,&expected,sizeof(result))||observed.general!=projection_tags::regs.general||
       observed.special!=projection_tags::regs.special)unavailable("draw packet CPU state differs",address);
    if(std::memcmp(captured,packet,bytes))unavailable("deferred draw packet differs",address);
    for(unsigned i=0;i<bytes/4;++i)
        if(tags[i]!=projection_tags::word(address+4*i))unavailable("draw packet projection tags differ",address+4*i);
    // The reference writer changes RAM in place. Publish the verified typed
    // polygon again so the same replay also exercises its renderer path.
    if(native.command&&
       !queue_native_polygon(m,address,m.native_geometry_destination(address,bytes),native))
        unavailable("verified polygon could not be republished",address);
}
#endif
}
#endif
