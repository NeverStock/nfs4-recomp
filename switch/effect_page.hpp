#pragma once
#include <cstdint>

namespace nfs4switch {
// A 256 x 256 indexed page and its live palette. Addressing wraps in
// words on each scanline, including palettes that cross the right edge.
struct EffectPage {
    unsigned page,clut;
    unsigned left() const {return (page&15)*64;}
    unsigned top() const {return (page&16)*16;}
    unsigned palette_x() const {return (clut&63)*16;}
    unsigned palette_y() const {return (clut>>6)&511;}
    bool eight() const {return (page&128)!=0;}
    bool changed(unsigned x,unsigned y,unsigned w,unsigned h) const {
        const auto intersects=[&](unsigned start,unsigned count){
            return (x<start+count&&start<x+w)||(start+count>1024&&x<start+count-1024);
        };
        return (y<top()+256&&top()<y+h&&intersects(left(),eight()?128:64))||
               (y<=palette_y()&&palette_y()<y+h&&intersects(palette_x(),eight()?256:16));
    }
    template<class Expand>
    void decode(const std::uint16_t (&vram)[512][1024],std::uint32_t* out,Expand expand,
                unsigned x0=0,unsigned y0=0,unsigned x1=256,unsigned y1=256) const {
        std::uint32_t colors[256];
        const unsigned size=eight()?256:16;
        for(unsigned i=0;i<size;++i)colors[i]=expand(vram[palette_y()][(palette_x()+i)&1023]);
        for(unsigned y=y0;y<y1;++y){
            const auto* line=vram[top()+y];
            if(eight()){
                for(unsigned x=x0/2;x<x1/2;++x){
                    const unsigned v=line[(left()+x)&1023];
                    *out++=colors[v&255];*out++=colors[v>>8];
                }
            }else{
                for(unsigned x=x0/4;x<x1/4;++x){
                    const unsigned v=line[left()+x];
                    *out++=colors[v&15];*out++=colors[(v>>4)&15];
                    *out++=colors[(v>>8)&15];*out++=colors[v>>12];
                }
            }
        }
    }
};
}
