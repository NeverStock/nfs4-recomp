#pragma once
#include <cstdint>

namespace nfs4vita {
struct Rumble {
    uint8_t large=0,small=0;
    bool active() const {return large||small;}
    bool operator==(Rumble other) const {return large==other.large&&small==other.small;}
};

// PadSetAct registers a live command buffer. Force_Vbl and the controller
// configuration screen update its bytes in place without calling us again.
struct MotorBuffer {
    uint32_t address=0;
    unsigned length=0,small=0,large=1;

    static bool valid(uint32_t p,unsigned n){
        return p&&n&&n<=6&&(p&0x1fffffffu)<=0x800000u-n;
    }
    bool bind(uint32_t p,unsigned n){
        length=valid(p,n)?n:0;
        address=length?p:0;
        return length!=0;
    }
    template<class Ram> bool align(Ram& m,uint32_t map){
        // The six-byte alignment table has no length argument. An all-FF
        // table disables the motors when leaving a race.
        small=large=6;
        if(!valid(map,6))return false;
        for(unsigned i=0;i<6;++i){
            const auto motor=m.ReadU8(map+i);
            if(motor==0&&small==6)small=i;
            if(motor==1&&large==6)large=i;
        }
        return true;
    }
    template<class Ram> Rumble read(Ram& m) const {
        Rumble out;
        if(large<length)out.large=m.ReadU8(address+large);
        if(small<length&&m.ReadU8(address+small))out.small=255;
        return out;
    }
};
}
