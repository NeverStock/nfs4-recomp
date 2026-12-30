#pragma once
#include "runtime.hpp"
#include <cstring>

namespace nfs4vita::simulation {
// Simulation units are signed 16.16 in 32-bit lanes. Addition wraps before
// the next shift. A pose never aliases guest memory or a transient GTE cache.
struct VehicleMotion {
    u32 position[3], velocity[3];
    static u32 delta(u32 value){return u32(int32_t(value)>>6);}
    static u32 mul(u32 a,u32 b){return u32((int64_t(int32_t(a))*int32_t(b)+0x8000)>>16);}
    void advance(bool damped){
        const u32 x=delta(velocity[0]),z=delta(velocity[2]);
        position[0]+=damped?mul(x,0xcccc):x;
        position[1]+=delta(velocity[1]);
        position[2]+=damped?mul(z,0xcccc):z;
    }
};
static_assert(sizeof(VehicleMotion)==24);
struct VehicleState {
    VehicleMotion motion;
    u32 angular[3],axes[9],local[6];
    u32 address=0;
    void load(u32 id,const u8* base){
        address=id;
        std::memcpy(&motion,base+0xa0,sizeof(motion));
        std::memcpy(angular,base+0x114,sizeof(angular));
        std::memcpy(axes,base+0x1c4,sizeof(axes));
    }
    void resolve_local(){
        for(unsigned i=0;i<6;++i){
            const u32* v=i<3?motion.velocity:angular;
            const auto* r=axes+(i%3)*3;
            local[i]=VehicleMotion::mul(v[0],r[0])+VehicleMotion::mul(v[1],r[1])+VehicleMotion::mul(v[2],r[2]);
        }
    }
};
// Only the simulation thread updates these slots. A translated collision,
// reset or controller may change an object between individual physics calls.
// Refresh the relevant fields at those boundaries, never replay a stale pose.
struct Fleet {
    VehicleState slots[16]{};
    unsigned count=0,ticks=0,integrations=0,poses=0;
    void publish(Memory& m){
        u32 n=m.ReadU32(0x8013dae8);
        count=n<=16?n:0;
        for(unsigned i=0;i<count;++i){
            auto& v=slots[i];
            const u32 id=m.ReadU32(0x80110ca0+4*i);
            const u8* src=id?m.mapped_span(id,0x1e8,false):nullptr;
            if(src)v.load(id,src);else v.address=0;
        }
        ++ticks;
    }
    VehicleState* find(u32 id){
        for(unsigned i=0;i<count;++i)if(slots[i].address==id)return slots+i;
        return nullptr;
    }
};
inline Fleet fleet;
}
