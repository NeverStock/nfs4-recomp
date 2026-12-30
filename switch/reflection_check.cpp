#include "../vita/texture_decode.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using namespace nfs4vita;
static u16 image[512][1024];
static u32 tile[258*258];

static u16 sample(unsigned page,unsigned clut,int x,int y){
    const unsigned d=(page>>7)&3,base=(page&15)*64;
    const auto* row=image[(page&16)*16+y];
    if(d>=2)return row[(base+x)&1023];
    const int bits=d?8:4;
    const unsigned word=row[(base+x*bits/16)&1023];
    const unsigned index=(word>>((x*bits)%16))&((1u<<bits)-1);
    return image[(clut>>6)&511][((clut&63)*16+index)&1023];
}
int main(){
    std::mt19937 rng(777);
    for(auto& row:image)for(auto& word:row)word=u16(rng());
    constexpr unsigned clut=(420<<6)|63;
    for(int depth=0;depth<4;++depth)for(int i=0;i<8;++i)
    for(int pass=1;pass<=2;++pass)for(int blend:{-1,0,1,2,3}){
        const int window=(i&1)*128+((i>>1)<<14);
        const unsigned page=(depth<<7)|31;
        bool cutout=false,visible=false,want_cut=false,want_visible=false;
        decode_reflection_window(image,page,clut,window,pass,blend,tile,cutout,visible);
        for(int v=-1;v<=256;++v)for(int u=-1;u<=256;++u){
            const int x=(std::clamp(u,0,255)&127)|(window&128);
            const int y=(std::clamp(v,0,255)&63)|((window>>8)&192);
            const u32 color=texture_colour(sample(page,clut,x,y),pass,blend);
            want_cut|=(color>>24)!=255;
            want_visible|=(color>>24)!=0;
            assert(tile[(v+1)*258+u+1]==color);
        }
        assert(cutout==want_cut&&visible==want_visible);
    }
    std::puts("PASS 320 reflection windows, palette wrap, border and coverage");
}
