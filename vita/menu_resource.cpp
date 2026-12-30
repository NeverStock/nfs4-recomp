#include "game.hpp"
#if defined(NFS4_DIRECT_DRAWS) && defined(NFS4_INDEPENDENT_SIM)
#include "projected_state.hpp"
#include <vector>
#include <algorithm>
#include <cstring>

namespace nfs4vita {
// Fast prefix of the forward, aligned blockmove loop (car data and UI
// resources). Keep the final iteration and every interrupt boundary in
// the translated loop so the register file is always observable verbatim.
void copy_menu_blocks(Cpu& c,Memory& m){
    constexpr u32 ram=projection_tags::ram_bytes;
    if(Display_RaceActive||c.A2<128||c.A2>ram||poll_countdown<4||
       (projection_tags::regs.general&0x70u))return;
    const u32 blocks=std::min(c.A2/64,poll_countdown-2),size=blocks*64;
    const u32 from=c.A0-0x80000000u,to=c.A1-0x80000000u;
    if(from>ram-size||to>ram-size||to+size>from||((from|to)&3))return;
    const auto* src=m.mapped_span(c.A0,size,false);
    auto* dst=m.mapped_span(c.A1,size,true);
    if(!src||!dst)return;
    const auto* tags=&projection_tags::word(c.A0);
    for(u32 i=0;i<size/4;++i)if(tags[i])return;
    std::memcpy(dst,src,size);
    std::memset(&projection_tags::word(c.A1),0,size/4);
    c.A0+=size;c.A1+=size;c.A2-=size;
    poll_countdown-=blocks;
}

// The original routine owns the header, saved word, final literals and
// epilogue. Validate the complete body in temporary storage before a single
// checked RAM write. Unrecognized blocks stay on the original path.
void decode_menu_resource(Cpu& c,Memory& m){
    constexpr u32 ram=projection_tags::ram_bytes;
    const u32 from=c.S2&0x1fffffffu,to=c.S3&0x1fffffffu,size=c.S4;
    if(Display_RaceActive||size<32||size>512*1024||from>=ram||to+size+4>ram)return;
    const u32 available=ram-from;
    const auto* src=m.mapped_span(c.S2,available,false);
    if(!src)return;
    static std::vector<u8> scratch;
    if(scratch.size()<size)scratch.resize(size);
    auto* output=scratch.data();
    u32 pos=0,written=0;
    while(pos+4<=available){
        const u32 a=src[pos],b=src[pos+1],hi=src[pos+2],lo=src[pos+3];
        u32 literal,length,distance;
        if(a<128){
            pos+=2;
            literal=a&3;length=3+((a>>2)&7);
            distance=1+((a&96)<<3)+b;
        }else if(a<192){
            pos+=3;
            literal=b>>6;length=4+(a&63);
            distance=1+((b&63)<<8)+hi;
        }else if(a<224){
            pos+=4;
            literal=a&3;length=5+((a&12)<<6)+lo;
            distance=1+((a&16)<<12)+(b<<8)+hi;
        }else if(a<252){
            ++pos;
            literal=4*(1+(a&31));length=distance=0;
        }else{
            if(size-written!=(a&3)||(to<from+pos+4&&from<to+size))return;
            auto* dst=m.mapped_span(c.S3,written,true);
            if(!dst)return;
            std::memcpy(dst,output,written);
            std::memset(&projection_tags::word(c.S3),0,((to&3)+written+3)/4);
            c.S2+=pos;c.S3+=written;
            projection_tags::regs.set(18,false);projection_tags::regs.set(19,false);
            return;
        }
        if(literal>available-pos||literal+length>size-written||distance>written+literal)return;
        if(literal)std::memcpy(output+written,src+pos,literal);
        pos+=literal;written+=literal;
        if(!length)continue;
        // A match may reference the prefix currently being expanded.
        if(distance>=length)std::memcpy(output+written,output+written-distance,length);
        else if(distance==1)std::memset(output+written,output[written-1],length);
        else for(u32 i=0;i<length;++i)output[written+i]=output[written+i-distance];
        written+=length;
    }
}
}
#endif
