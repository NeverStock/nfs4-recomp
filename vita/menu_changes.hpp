#pragma once
#include <array>
#include <algorithm>
#include <cstdint>

namespace nfs4vita {
// Record the exact words written between material lookups. One entry per
// tile in renderer_gxm's reverse index, including half-page palettes.
// Rectangles passed here are nonempty and already split at the VRAM edges.
class MenuChanges {
    struct Tile {
        std::array<uint64_t,16> rows{};
        unsigned touched=0;
    };
    std::array<Tile,512> tiles{};
    std::array<unsigned short,512> active{};
    unsigned count=0;

    static uint64_t mask(int left,int right){
        return (~uint64_t(0)<<left)&(~uint64_t(0)>>(64-right));
    }
public:
    bool empty()const{return !count;}
    void mark(int x,int y,int w,int h){
        for(int cy=y/16;cy<=(y+h-1)/16;++cy){
            int first=std::max(0,y-16*cy),end=std::min(16,y+h-16*cy);
            for(int cx=x/64;cx<=(x+w-1)/64;++cx){
                unsigned slot=cy*16+cx;
                auto& t=tiles[slot];
                if(!t.touched)active[count++]=slot;
                auto bits=mask(std::max(0,x-64*cx),std::min(64,x+w-64*cx));
                t.touched|=((1u<<end)-1)^((1u<<first)-1);
                for(int row=first;row<end;++row)t.rows[row]|=bits;
            }
        }
    }
    bool touches(unsigned slot,int x,int y,int w,int h)const{
        const Tile& t=tiles[slot];
        x-=64*int(slot%16);y-=16*int(slot/16);
        int first=std::max(0,y),end=std::min(16,y+h);
        if(x>=64||x+w<=0||first>=end)return false;
        unsigned rows=(((1u<<end)-1)^((1u<<first)-1))&t.touched;
        if(!rows)return false;
        const auto bits=mask(std::max(0,x),std::min(64,x+w));
        while(rows){
            if(t.rows[__builtin_ctz(rows)]&bits)return true;
            rows&=rows-1;
        }
        return false;
    }
    template<class F> void drain(F check){
        while(count){
            unsigned slot=active[--count];
            check(slot);
            tiles[slot]={};
        }
    }
};
}
