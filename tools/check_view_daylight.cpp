// Compare both renderer colour encodings with the scalar lighting path.
#include "../shared/graphics/view_daylight.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace nfs4::graphics;
using Word=std::uint32_t;
struct Memory {
    std::array<Word,65536> table;
    bool mapped=true;
    const void* mapped_span(Word address,Word bytes,bool){
        return mapped&&address==4096&&bytes<=sizeof(table)?table.data():nullptr;
    }
    Word ReadU32(Word address){return table.at((address-4096)/4);}
    unsigned char ReadU8(Word){std::abort();}
};
struct Point { float x,y,z; Word color; };

int main(){
    Memory ram;
    std::mt19937 random(0x4d455348);
    for(auto& entry:ram.table)entry=random();
    TrackLighting light{};
    light.colors=4096;
    ViewDaylight cache;
    std::array<float,16> basis{};
    basis[11]=1;
    std::vector<Point> points(513);
    std::vector<Word> desktop(points.size()),portable(points.size());
    const auto check=[&](int override_light,bool enabled){
        const auto store=[&](unsigned i,const Point& v,Word color){
            desktop[i]=(color&0xffffffu)|((v.color>>16)<<24);
            portable[i]=color|0xff000000u;
        };
        const auto ok=cache.shade(light,points.begin(),unsigned(points.size()),override_light,basis,store);
        assert(enabled==ok);
        if(!ok)return;
        for(unsigned i=0;i<points.size();++i){
            const auto& v=points[i];
            const Word ref=light.sample(ram,{},v,override_light,v.z,nullptr);
            assert(desktop[i]==((ref&0xffffffu)|((v.color>>16)<<24)));
            assert(portable[i]==(ref|0xff000000u));
        }
    };
    for(unsigned pass=0;pass<1024;++pass){
        for(auto& p:points)p={0,0,float(int(random()%80000)-500),Word((random()&255)|((random()%12)<<16))};
        light.lens=pass%2?190.f:float(random()%400);
        for(int i=0;i<3;++i)light.fog[i]=int(random()%6000)-512;
        light.fog[3]=pass%3?-16384:0;
        light.fog[4]=pass%3?20971520:0;
        if(pass%4==1){
            light.fog[3]=int(random()%65536)-46000;
            light.fog[4]=int(random()%50000000)-2000000;
        }
        if(light.fog[4]){
            const float edge=light.lens*65536.f*(-float(light.fog[3])/light.fog[4]);
            points[0].z=edge;
            points[1].z=std::nextafter(edge,INFINITY);
            points[2].z=std::nextafter(edge,-INFINITY);
        }
        ram.table[27]=random();
        cache.begin(light,ram);
        check(-1,true);
        check(27,true);
        check(300,false);
        points.back().color=256;
        check(-1,false);
        check(27,true);
    }
    ram.mapped=false;
    cache.begin(light,ram);
    check(27,false);
    ram.mapped=true;
    light.night=true;
    cache.begin(light,ram);
    check(27,false);
    std::puts("Daylight matched scalar fog, scroll, palette changes, overrides and fallback rules.");
}
