#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nfs4vita::mesh {
// Store the unfogged colours in the existing vertex stream. The original
// palette indices remain in the CPU lighting source for every dynamic pass.
class ResidentDaylight {
    using Word=std::uint32_t;
    std::vector<Word> palette;
public:
    template<class Ram,class Vertices>
    void bake(Ram& ram,Vertices& vertices,unsigned count){
        palette.clear();
        if(!count||count>65536)return;
        const auto address=ram.ReadU32(0x8013db0c);
        if(!address)return;
        const auto* src=ram.mapped_span(address,count*sizeof(Word),false);
        if(!src)return;
        palette.resize(count);
        std::memcpy(palette.data(),src,count*sizeof(Word));
        for(auto& v:vertices)v.color=0xff000000u|palette[std::uint16_t(v.color)];
    }

    template<class View>
    bool matches(const View& view)const{
        const auto& light=view.settings;
        // Object overrides may extend the captured table beyond the track.
        // Compare contents, since the game edits palettes in place.
        return !light.night&&light.scale==0.f&&!light.fog[3]&&!light.fog[4]&&
               !palette.empty()&&view.palette.size()>=palette.size()&&
               std::equal(palette.begin(),palette.end(),view.palette.begin());
    }
};
}
