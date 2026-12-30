#pragma once

namespace nfs4switch {
// The four original blend modes are 0..3. This extra mode keeps a binary
// mask in the atlas and applies the glass opacity in the blend unit.
inline constexpr int masked_glass=4;

template<class Sample>
int car_blend(int mode,int left,int top,int right,int bottom,Sample sample){
    if(mode!=0)return mode;
    bool solid=false,glass=false;
    for(int y=top;y<=bottom;++y)for(int x=left;x<=right;++x){
        const auto word=sample(x,y);
        // A real hole needs continuous coverage. Only use complementary
        // masks when every texel belongs to either paint or glass.
        if(!word)return mode;
        if(word&0x8000)glass=true;
        else solid=true;
    }
    return solid&&glass?masked_glass:mode;
}
}
