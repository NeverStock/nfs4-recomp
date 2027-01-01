#pragma once
#include <array>
#include <cstdint>

namespace nfs4vita {
// Only use the game's existing, visible rival models. The camera transform
// is in track units (64 per metre). Keep proximity history per vehicle slot.
struct GridDetail {
    struct Slot { std::uint32_t owner=0; unsigned level=0; bool visible=false; };
    std::array<Slot,16> slots{};
    unsigned nearby=0,medium=0,far=0;
    bool dense=false,enabled=false;
    void begin(){
        nearby=medium=far=0;
        enabled=false;
        for(auto& s:slots)s.visible=false;
    }
    void observe(unsigned id,std::uint32_t car,float x,float z){
        if(id>=slots.size()||!car)return;
        auto& s=slots[id];
        if(s.owner!=car)s={car,0,false};
        if(!(z>0&&z<64*60&&x<z+160&&x>-z-160)){s.level=0;return;}
        s.visible=true;
        ++nearby;
        // Separate entry and exit thresholds to avoid oscillating in traffic.
        const float distant=s.level==3?64*18:64*21;
        const float middle=s.level>=2?64*9:64*11;
        s.level=z>=distant?3u:z>=middle?2u:0u;
    }
    void finish(){
        dense=nearby>=(dense?3u:4u);
        enabled=dense;
    }
    bool active()const{return enabled;}
    unsigned detail(std::uint32_t car,unsigned original){
        if(!enabled||original>=3)return original;
        for(const auto& slot:slots)if(slot.visible&&slot.owner==car&&slot.level>original){
            if(slot.level==3)++far;else ++medium;
            return slot.level;
        }
        return original;
    }
};
}
