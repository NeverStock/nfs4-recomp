#pragma once
#include <cstddef>

// Blittable counterpart of GlCore.CarPass. End is exclusive, in vertices.
// The caller pins both arrays only while encoding this group.
struct CarPass {
    int end, filter, wheel, transparent, blend, window[4];
};
static_assert(sizeof(CarPass)==36 && offsetof(CarPass,window)==20);

template<class Params,class Draw>
inline void encodePrimRanges(const Params& base,int count,int wheel,const CarPass* passes,int n,Draw draw) {
    if (!n) {
        draw(base,0,count,wheel);
        return;
    }
    auto state=base;
    int first=0;
    for (int i=0;i<n;++i) {
        const auto& p=passes[i];
        state.filter=p.filter;
        state.blend=p.transparent ? p.blend : -1;
        for(int j=0;j<4;++j)state.window[j]=p.window[j];
        draw(state,first,p.end-first,p.wheel);
        first=p.end;
    }
}
