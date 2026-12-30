#pragma once
#include "mesh.hpp"
#include <array>

namespace nfs4vita::mesh {
// Only loaded wheels that reach above the painted opening take this path.
// Keep the original vertex coordinates below the plane. The hardware still
// projects the triangles and interpolates the UVs in perspective.
inline void clip_wheel(std::vector<Vertex>& out,const Vertex* vertices,const std::uint16_t* indices,
                       unsigned count,const std::array<float,4>& plane,const Surface* surface=nullptr){
    out.clear();
    auto read=[&](unsigned i){
        const auto k=indices[i];
        Vertex v=vertices[k];
        if(surface){v.u=surface[k].u;v.v=surface[k].v;v.color=surface[k].color;}
        return v;
    };
    auto distance=[&](const Vertex& p){
        return p.x*plane[0]+p.y*plane[1]+p.z*plane[2]+plane[3];
    };
    for(unsigned i=0;i+2<count;i+=3){
        Vertex polygon[4];
        unsigned n=0;
        Vertex prev=read(i+2);
        float last=distance(prev);
        for(unsigned j=0;j<3;++j){
            const Vertex p=read(i+j);
            const float d=distance(p);
            if((d<0&&last>0)||(d>0&&last<0)){
                // Always start at the inside end, including on reversed
                // shared edges. This avoids subpixel cracks during spin.
                const Vertex& a=d>0?p:prev;
                const Vertex& b=d>0?prev:p;
                const float t=d>0?d/(d-last):last/(last-d);
                auto mix=[&](float u,float v){return u+(v-u)*t;};
                std::uint32_t color=a.color;
                if(color!=b.color){
                    color=0;
                    for(unsigned k=0;k<32;k+=8)
                        color|=std::uint32_t(mix((a.color>>k)&255,(b.color>>k)&255)+.5f)<<k;
                }
                polygon[n++]={mix(a.x,b.x),mix(a.y,b.y),mix(a.z,b.z),mix(a.w,b.w),
                              mix(a.u,b.u),mix(a.v,b.v),color};
            }
            if(d>=0)polygon[n++]=p;
            prev=p;last=d;
        }
        for(unsigned j=2;j<n;++j){
            out.push_back(polygon[0]);out.push_back(polygon[j-1]);out.push_back(polygon[j]);
        }
    }
}
}
