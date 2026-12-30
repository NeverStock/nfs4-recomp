#pragma once
#include <cstdint>

namespace nfs4::graphics {

// One stream may contain multiple ordered draws. Sharing storage never
// permits changing the draw order or skipping the coverage/depth pass.
struct CommandRules {
    using uint=std::uint32_t;
    static constexpr bool SameScope(uint ownerA,uint ownerB,bool depthA,bool depthB,
                                    bool decalA,bool decalB,bool sameClip) {
        return ownerA==ownerB && depthA==depthB && decalA==decalB && sameClip;
    }
    static constexpr bool Fits(uint used,uint additional,uint limit) {
        return used<=limit && additional<=limit-used;
    }
    static constexpr bool SameClip(int a,int b,int c,int d,int x,int y,int z,int w) {
        return a==x && b==y && c==z && d==w;
    }
};

}
