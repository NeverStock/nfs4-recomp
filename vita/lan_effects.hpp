#pragma once
#include <cstdint>

namespace nfs4lan::effects {
using Word=std::uint32_t;
using Byte=std::uint8_t;

// Newton_InitBaseNewtonObj clears ten 16.16 values. The last one (0x23c)
// also affects traction and the front/rear damage calculations.
constexpr unsigned Zones=10, Lamps=Zones, Signals=Zones+1, Words=Zones+2;
constexpr Word Horn=1u<<24, Siren=1u<<25, Handbrake=1u<<26;
constexpr Word Broken=0xcc;

template<class Memory>
void capture(Memory& m,Word car,Word* out){
    for(unsigned i=0;i<Zones;++i)out[i]=m.ReadU32(car+0x218+i*4);
    // Control_Human stores switch positions separately from the actual
    // lights. The latter include the state of each damaged headlamp.
    out[Lamps]=m.ReadU8(car+0x8b4)|((m.ReadU8(car+0x8b6)&3u)<<8)|
        ((m.ReadU8(car+0x447)&31u)<<16)|(m.ReadU8(car+0x446)?Horn:0)|
        ((m.ReadU32(car+0x570)&2u)?Siren:0)|(m.ReadU8(car+0x445)?Handbrake:0);
    // Left and right have independent 4-bit blink phases. Send levels
    // and phases instead of replaying the toggle on every received tick.
    out[Signals]=(m.ReadU8(car+0x8b8)&0x8fu)|((m.ReadU8(car+0x8ba)&0x8fu)<<8)|
        ((m.ReadU8(car+0x87e)&0x7fu)<<16);
}

inline bool valid(const Word* data){
    // Newton_AddDamageZone caps the applied damage at 100.
    for(unsigned i=0;i<Zones;++i)if(data[i]>(100u<<16))return false;
    return !(data[Lamps]&~(0x1f03ffu|Horn|Siren|Handbrake))&&
           !(data[Signals]&~0x7f8f8fu);
}

template<class Memory>
void damage(Memory& m,Word car,const Word* data){
    for(unsigned i=0;i<Zones;++i)m.WriteU32(car+0x218+i*4,data[i]);
    // Cars_DoExtraCarCollisionProcessing latches lost body parts at
    // +0x87e. A contact correction must leave the owner's switches alone.
    m.WriteU8(car+0x87e,Byte((m.ReadU8(car+0x87e)&0x80u)|(data[Signals]>>16)));
    m.WriteU8(car+0x8b4,Byte((m.ReadU8(car+0x8b4)&~Broken)|(data[Lamps]&Broken)));
}

template<class Memory>
void horn(Memory& m,Word car,bool on){
    m.WriteU8(car+0x446,Byte(on));
    if(m.ReadU32(car+0x260)&4u)return; // Native human opponent source
    // Cars in opponent slots use AudioClc_SetHorn's timers instead. Match
    // by the local car pointer each time, since the mixer reassigns its
    // four nearest sources as rivals enter and leave audible range.
    for(unsigned i=0;i<4;++i){
        const Word source=0x8010f60c+i*0x38;
        if(m.ReadU32(source)!=car)continue;
        if(on){
            m.WriteU32(source+0x20,1);
            m.WriteU32(source+0x24,0);
        }else if(m.ReadU32(source+0x20)){
            m.WriteU32(source+0x20,1);
            m.WriteU32(source+0x24,1);
            m.WriteU32(source+0x2c,1);
        }
    }
}

// Also called after Control_Human, which can overwrite the previous
// snapshot with a repeated button press. Never latch a horn on timeout.
template<class Memory>
void controls(Memory& m,Word car,const Word* data){
    const Word lamps=data?data[Lamps]:0;
    horn(m,car,(lamps&Horn)!=0);
    m.WriteU8(car+0x445,Byte((lamps&Handbrake)!=0));
    m.WriteU32(car+0x570,(m.ReadU32(car+0x570)&~2u)|((lamps&Siren)?2u:0u));
    if(!data)return;
    m.WriteU8(car+0x447,Byte((lamps>>16)&31u));
    m.WriteU8(car+0x8b4,Byte(lamps));
    m.WriteU8(car+0x8b6,Byte(lamps>>8));
    m.WriteU8(car+0x8b8,Byte(data[Signals]));
    m.WriteU8(car+0x8ba,Byte(data[Signals]>>8));
}

template<class Memory>
void apply(Memory& m,Word car,const Word* data){
    damage(m,car,data);
    controls(m,car,data);
}
}
