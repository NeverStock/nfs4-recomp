#pragma once
#include <cstdint>

namespace nfs4lan::spikes {
using Word=std::uint32_t;
constexpr Word Physics=0x8010e1a8, Visual=0x8013da88, Clock=0x8011f368;
constexpr Word Road=0x8013dab4, Sections=0x8013dabc, Lifetime=320;
enum Field : unsigned { Active, Slice, Left, Right, Age };
constexpr unsigned Words=Age+1;

inline bool valid(const Word* data,Word sections){
    if(!data)return false;
    if(!data[Active])return !(data[Slice]|data[Left]|data[Right]|data[Age]);
    if(data[Active]!=1||!sections||sections>32767||data[Slice]>=sections||
       data[Age]>Lifetime)return false;
    // Physics stores signed lateral limits in 16.16. Native placement
    // starts to the left of the centre line and ends on the right.
    const Word left=0u-data[Left],right=data[Right],limit=256u<<16;
    return left<=limit&&right<=limit&&(left|right)&&left+right<=limit;
}

template<class Memory>
void capture(Memory& m,Word* data){
    for(unsigned i=0;i<Words;++i)data[i]=0;
    if(m.ReadU32(Physics)!=1)return;
    data[Active]=1;
    data[Slice]=m.ReadU32(Physics+4);
    data[Left]=m.ReadU32(Physics+8);
    data[Right]=m.ReadU32(Physics+12);
    // CheckSpikeBelt revisits the belt after 320 ticks. A nearby car
    // can keep it alive, so age beyond that threshold is equivalent.
    const Word age=m.ReadU32(Clock)-m.ReadU32(Physics+16);
    data[Age]=age<Lifetime?age:Lifetime;
    if(!valid(data,m.ReadU32(Sections)))
        for(unsigned i=0;i<Words;++i)data[i]=0;
}

template<class Memory>
void apply(Memory& m,const Word* data){
    if(!valid(data,m.ReadU32(Sections)))return;
    if(!data[Active]){
        m.WriteU32(Physics,0);
        m.WriteU32(Visual,0);
        m.WriteU32(Visual+4,0);
        m.WriteU32(Visual+8,0);
        return;
    }
    // Rebuild BWorld_SetSpikeBelt from the loaded track. The renderer
    // takes a chunk index and a width, while Newton takes both limits.
    // Visual+10 and +14 are unrelated globals in the world builder.
    const Word slice=data[Slice],road=m.ReadU32(Road);
    if((road&3)||road<0x80010000u||road>0x801fffe0u-32*slice)return;
    const Word chunk=m.ReadU8(road+32*slice+0x1c);
    m.WriteU32(Physics+4,slice);
    m.WriteU32(Physics+8,data[Left]);
    m.WriteU32(Physics+12,data[Right]);
    m.WriteU32(Physics+16,m.ReadU32(Clock)-data[Age]);
    m.WriteU32(Visual+4,slice);
    m.WriteU32(Visual+8,chunk);
    m.WriteU32(Visual+0xc,data[Left]);
    m.WriteU32(Visual+0x18,data[Right]-data[Left]);
    m.WriteU32(Physics,1);
    m.WriteU32(Visual,1);
}
}
