// c++ -std=c++17 -O2 tools/check_console_visibility.cpp
#include "../shared/graphics/scene_passes.hpp"
#include "../switch/effect_page.hpp"
#include <cassert>
#include <random>
#include <cstdio>

namespace {
using namespace nfs4::graphics;
struct Vertex {float x,y,z,w;};
void bounds_test(){
    std::mt19937 rng(23);
    ClipBasis basis={1,0,0,0, 0,1,0,0, 0,0,1,1, 0,0,-2,0};
    Vertex v[]={{-1,0,2,1},{1,0,2,1},{0,1,2,1}};
    BatchBounds box;
    assert(!box.outside(basis));
    box.build(v,0,3);
    assert(!box.outside(basis));
    basis[12]=5;
    assert(box.outside(basis));
    basis[12]=0;basis[15]=-4;
    assert(box.outside(basis));
    v[2].w=0;
    box.build(v,0,3);
    assert(!box.outside(basis));
    unsigned rejected=0;
    for(int n=0;n<100000;++n){
        auto random=[&](){return (int(rng()%2049)-1024)/512.f;};
        for(auto& p:v)p={random(),random(),random(),1};
        box.build(v,0,3);
        for(auto& c:basis)c=random();
        basis[12]*=8;basis[13]*=8;basis[15]*=6;
        if(!box.outside(basis))continue;
        ++rejected;
        bool left=true,right=true,above=true,below=true,behind=true;
        for(const auto& p:v){
            auto coord=[&](int i){return basis[i]*p.x+basis[i+4]*p.y+basis[i+8]*p.z+basis[i+12];};
            const auto x=coord(0),y=coord(1),w=coord(3);
            left&=x< -w;right&=x>w;above&=y>w;below&=y< -w;behind&=w<0;
        }
        assert(left||right||above||below||behind);
    }
    assert(rejected>10000);
    std::printf("PASS conservative batch visibility, %u / 100000 outside\n",rejected);
}
void page_test(){
    static std::uint16_t vram[512][1024];
    static std::uint32_t pixels[256*256];
    std::mt19937 rng(24);
    for(auto& row:vram)for(auto& word:row)word=std::uint16_t(rng());
    auto identity=[](unsigned word){return word;};
    unsigned samples=0;
    for(unsigned page=0;page<256;++page){
        const unsigned clut=(page%2?63u:12u)|((rng()%512)<<6);
        nfs4switch::EffectPage p{page,clut};
        p.decode(vram,pixels,identity);
        const int lanes=page<128?4:2,bits=16/lanes;
        for(unsigned y=0;y<256;++y)for(unsigned x=0;x<256;++x){
            unsigned px=((page%16)*64+x/lanes)%1024,py=y+(page&16?256:0);
            const unsigned k=(vram[py][px]>>((x%lanes)*bits))&((1u<<bits)-1);
            const unsigned cx=((clut%64)*16+k)%1024,cy=clut/64;
            assert(pixels[y*256+x]==vram[cy][cx]);
            assert(p.changed(px,py,1,1)&&p.changed(cx,cy,1,1));
            ++samples;
        }
        assert(!p.changed(0,((clut/64+1)%256)+(page&16?0:256),1,1));
        std::uint32_t rectangle[48*64];
        p.decode(vram,rectangle,identity,32,192,80,256);
        for(unsigned i=0;i<48*64;++i)
            assert(rectangle[i]==pixels[(192+i/48)*256+32+i%48]);
    }
    std::printf("PASS packed words, wrap and palette invalidation, %u texels\n",samples);
}
}
int main(){bounds_test();page_test();}
