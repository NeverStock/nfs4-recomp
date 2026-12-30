#pragma once
#include <algorithm>
#include <cstdint>

namespace nfs4::graphics {

// The preview uses byte UVs. Resolve the same triangle footprint for
// asynchronous warm-up and submission, including windowed reflections.
struct PreviewMaterial {
    unsigned page,clut;
    int l,t,r,b,blend;
    bool two;

    template<class Layer>
    static PreviewMaterial resolve(const Layer& layer,bool semi,bool reflection,bool subtract){
        const auto& uv=layer.uv;
        int l=std::min({uv[0],uv[2],uv[4]}),r=std::max({uv[0],uv[2],uv[4]});
        int t=std::min({uv[1],uv[3],uv[5]}),b=std::max({uv[1],uv[3],uv[5]});
        if(reflection){l&=~63;t&=~63;r|=63;b|=63;}
        int blend=semi?int((layer.page>>5)&3):-1;
        return {layer.page&0x19fu,((layer.page>>7)&3)>=2?0u:layer.palette&0x7fffu,
                l,t,r,b,blend,blend==1||blend==3||(blend==2&&subtract)};
    }
};

} // namespace nfs4::graphics
