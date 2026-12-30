#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace nfs4vita::depth_palette {
inline constexpr std::array<unsigned,5> levels{0,4,8,12,15};
template<typename Texture> using Pages=std::array<Texture,levels.size()>;

// Split the existing 8-bit light between the two bracketing palettes.
// Derive the other share by subtraction to preserve every channel exactly.
// Alpha belongs to the cutout or blend mode and must not fade with distance.
struct Split {
    unsigned first,weight;
    explicit Split(float grade){
        grade=std::clamp(grade,0.f,15.f);
        first=unsigned(grade)/4;
        const float f=(grade-levels[first])*(first==3?256.f/3.f:64.f);
        weight=std::min(256u,unsigned(f+.5f));
    }
    std::uint32_t upper(std::uint32_t rgb)const{
        const auto rb=(((rgb&0xff00ffu)*weight+0x800080u)>>8)&0xff00ffu;
        const auto g=(((rgb&0x00ff00u)*weight+0x008000u)>>8)&0x00ff00u;
        return rb|g;
    }
};

// Use the depth of each vertex in this view, including object motion.
// Shared edges therefore agree even when the two chunk origins differ.
// The rasterizer interpolates these contributions in perspective.
struct Layers {
    using Color=std::uint32_t;
    std::array<std::vector<Color>,levels.size()> data;
    template<class Iterator,class Basis,class Emit>
    void draw(Iterator vertices,unsigned count,const Basis& basis,float near_z,float scale,
              const Color* colors,Emit emit){
        unsigned used=0;
        auto write=[&](unsigned level,unsigned i,Color color){
            if(!(used&(1u<<level))){
                used|=1u<<level;
                data[level].assign(count,0xff000000u);
            }
            data[level][i]=color|0xff000000u;
        };
        for(unsigned i=0;i<count;++i){
            const auto& v=vertices[i];
            const float z=basis[3]*v.x+basis[7]*v.y+basis[11]*v.z+basis[15];
            const Split s((z-near_z)*scale);
            const Color hi=s.upper(colors[i]);
            if(s.weight!=256)write(s.first,i,colors[i]-hi);
            if(s.weight)write(s.first+1,i,hi);
        }
        bool first=true;
        for(unsigned j=0;j<levels.size();++j)if(used&(1u<<j)){
            emit(j,data[j].data(),first);
            first=false;
        }
    }
};
}
