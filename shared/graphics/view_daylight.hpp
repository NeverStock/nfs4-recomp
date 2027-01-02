#pragma once
#include "track_lighting.hpp"
#include <cstring>

namespace nfs4::graphics {

// Rendering a view reads a stable palette. Re-read it on every submission:
// two cameras can use the same address with different contents.
class ViewDaylight {
    using u32 = std::uint32_t;
    std::array<u32,256> palette;
    float clear_depth = 0;
    bool ready = false;
public:
    template<class Ram>
    void begin(const TrackLighting& light,Ram& ram){
        ready=false;
        if(light.night)return;
        const auto* src=ram.mapped_span(light.colors,sizeof(palette),false);
        if(!src)return;
        std::memcpy(palette.data(),src,sizeof(palette));
        ready=true;
        clear_depth=0;
        // The reciprocal is monotone for a positive lens. Verify the
        // boundary using the original arithmetic, including the GTE cap.
        if(light.fog[3]<0&&light.fog[4]>0&&light.lens>0){
            const float limit=light.lens*65536.f*(-float(light.fog[3])/light.fog[4]);
            if(limit>=1.f&&light.daylight_mix(limit)==0.f)clear_depth=limit;
        }
    }

    template<class Iterator,class Basis,class Store>
    bool shade(const TrackLighting& light,Iterator points,unsigned count,int override_light,
               const Basis& basis,Store store)const{
        if(!ready||override_light>=int(palette.size()))return false;
        const bool flat=!light.fog[3]&&!light.fog[4];
        const u32 fixed=override_light<0?0:palette[override_light];
        for(unsigned i=0;i<count;++i){
            const auto& v=points[i];
            u32 rgb=fixed;
            if(override_light<0){
                const unsigned index=std::uint16_t(v.color);
                if(index>=palette.size())return false;
                rgb=palette[index];
            }
            if(!flat){
                const float z=basis[3]*v.x+basis[7]*v.y+basis[11]*v.z+basis[15];
                if(!(z<=clear_depth&&clear_depth>0))rgb=light.daylight(rgb,z);
            }
            store(i,v,rgb);
        }
        return true;
    }
};
}
