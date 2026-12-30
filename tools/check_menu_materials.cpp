// clang++ -std=c++17 -O2 -Ivita tools/check_menu_materials.cpp -o check-menu
#include "menu_changes.hpp"
#include "texture_decode.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using namespace nfs4vita;

static u16 words[512][1024];
static u8 changed[512][1024];
static std::mt19937 random32(519);

template<unsigned bits> void check_indexed(){
    constexpr int pack=16/bits;
    u32 out[36*45];
    for(int k=0;k<8192;++k){
        const int l=random32()%256,t=random32()%256;
        const int w=1+random32()%41,h=1+random32()%35;
        const unsigned page=random32()%32,clut=random32()%32768;
        int pass=random32()%3,blend=int(random32()%5)-1;
        bool opaque=true,visible=false,seen=false;
        std::fill_n(out,36*45,0x13579bdfu);
        const bool result=decode_indexed<bits>(words,page,clut,l,t,w,h,pass,blend,out,45,&seen);
        for(int y=0;y<h;++y){
            for(int x=0;x<w;++x){
                int u=l+x;
                auto word=words[((page&16)*16+t+y)&511][((page&15)*64+u/pack)&1023];
                unsigned id=(word>>(bits*(u%pack)))&((1u<<bits)-1);
                auto colour=texture_colour(words[clut/64][((clut&63)*16+id)&1023],pass,blend);
                opaque&=(colour>>24)==255;visible|=(colour>>24)!=0;
                assert(out[45*y+x]==colour);
            }
            assert(out[45*y+w]==0x13579bdfu);
        }
        assert(result==opaque&&seen==visible);
    }
}
int main(){
    for(auto& row:words)for(auto& w:row)w=random32();
    check_indexed<4>();check_indexed<8>();
    MenuChanges dirty;
    for(unsigned trial=0;trial<64;++trial){
        std::memset(changed,0,sizeof(changed));
        for(int k=0;k<256;++k){
            int x=random32()%1024,y=random32()%512;
            int w=std::min(1024-x,1+int(random32()%129));
            int h=std::min(512-y,1+int(random32()%33));
            if(!trial){x=y=0;w=1024;h=512;}
            dirty.mark(x,y,w,h);
            for(int r=0;r<h;++r)std::memset(changed[y+r]+x,1,w);
            if(!trial)break;
        }
        bool seen[512]{};
        dirty.drain([&](unsigned slot){
            assert(slot<512&&!seen[slot]);seen[slot]=true;
            int x0=64*(slot%16),y0=16*(slot/16);
            for(int y=y0;y<y0+16;++y)for(int x=x0;x<x0+64;++x)
                assert(dirty.touches(slot,x,y,1,1)==bool(changed[y][x]));
            for(int n=0;n<16;++n){
                int left=std::max(0,x0+int(random32()%96)-16);
                int top=std::max(0,y0+int(random32()%24)-4);
                int w=1+random32()%80,h=1+random32()%20;
                bool hit=false;
                for(int y=std::max(y0,top);y<std::min(top+h,y0+16);++y)
                    for(int x=std::max(x0,left);x<std::min(left+w,x0+64);++x)hit|=changed[y][x]!=0;
                assert(dirty.touches(slot,left,top,w,h)==hit);
            }
        });
        assert(dirty.empty());
        for(int y=0;y<512;++y)for(int x=0;x<1024;++x)
            assert(!changed[y][x]||seen[(y/16)*16+x/64]);
    }
    std::puts("PASS 16384 indexed texture decodes and 64 VRAM change batches");
}
