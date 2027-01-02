// c++ -std=c++17 -O2 tools/check_vita_daylight.cpp -o check-daylight
#include "../shared/graphics/track_lighting.hpp"
#include "../vita/gxm/daylight.hpp"
#include "../vita/gxm/mesh.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using nfs4::graphics::TrackLighting;
using namespace nfs4vita::mesh;
using Word=std::uint32_t;

struct View {
    TrackLighting settings;
    std::vector<Word> palette;
    Word address=0x80004800;
    Word ReadU32(Word p)const{
        return p==0x8013db0c?address:palette.at((p-address)/4);
    }
    const void* mapped_span(Word p,unsigned bytes,bool write)const{
        assert(!write);
        return p==address&&bytes<=4*palette.size()?palette.data():nullptr;
    }
    unsigned char ReadU8(Word)const{assert(false);return 0;}
};

int main(){
    View view;
    auto& light=view.settings;
    light.lens=180;
    light.colors=view.address;
    std::mt19937 random(522);
    for(unsigned n:{1u,256u,65536u}){
        view.palette.resize(n);
        for(auto& c:view.palette)c=Word(random());
        std::vector<Vertex> original(n);
        for(unsigned i=0;i<n;++i)
            original[i]={1.f,2.f,float(i),1.f,0.f,0.f,0xabcd0000u|i};
        auto packed=original;
        ResidentDaylight baked;
        assert(!baked.matches(view));
        baked.bake(view,packed,n);
        assert(baked.matches(view));
        for(unsigned i=0;i<n;++i){
            const auto& v=original[i];
            const Word expected=light.sample(view,{},v,-1,v.z,nullptr)|0xff000000u;
            assert(packed[i].color==expected&&packed[i].z==v.z);
        }
        // Overrides can extend the table without modifying its track prefix.
        view.palette.push_back(0xab123456);
        assert(baked.matches(view));
        view.palette.back()^=0x1234;
        assert(baked.matches(view));
        view.palette[n-1]^=1;
        assert(!baked.matches(view));
        view.palette[n-1]^=1;
        light.night=true;assert(!baked.matches(view));light.night=false;
        light.scale=1;assert(!baked.matches(view));light.scale=0;
        light.fog[4]=1;assert(!baked.matches(view));light.fog[4]=0;
        light.fog[3]=1;assert(!baked.matches(view));light.fog[3]=0;
        assert(baked.matches(view));
        view.palette.resize(n-1);
        assert(!baked.matches(view));
        auto untouched=original;
        baked.bake(view,untouched,n);
        assert(!baked.matches(view)&&untouched.front().color==original.front().color);
    }
    std::puts("Resident daylight matches dynamic shading and rejects changed views");
}
