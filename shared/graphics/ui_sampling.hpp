#pragma once
#include <cstdint>

namespace nfs4::graphics {

struct UiSampling {
    using uint=std::uint32_t;
    // An inclusive mapping already runs from centre to centre. Translate
    // exclusive edges by half a texel in the direction of the smaller UV.
    static constexpr float TileBias(float span,float texels){
        float pixels=span<0 ? -span : span;
        float samples=texels<0 ? -texels : texels;
        if(span==0 || texels==0 || samples+1==pixels)return 0.0f;
        return (span<0)==(texels<0) ? -0.5f : 0.5f;
    }
};

} // namespace nfs4::graphics
