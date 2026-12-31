#pragma once
#include "controls.hpp"
#include <algorithm>
#include <cmath>

namespace nfs4vita::look_test {
// Opt-in one-shot driving test. Supply ordinary 8-bit stick coordinates at
// the same boundary as a hardware poll. All steering and physics stay live.
inline bool enabled=false;
constexpr unsigned start=1000, length=820;
inline bool sample(unsigned frame,PadSample& pad){
    const unsigned i=frame-start;
    if(!enabled||i>=length)return false;
    int x=0,y=0;
    if(i<60||(i>=160&&i<220))x=21+int(i%2);
    else if(i<160)x=std::min(int(i-60),int(159-i));
    else if(i<620){
        const float a=.03490658504f*float(i<420?i-220:620-i);
        x=int(std::lround(124*std::sin(a)));
        y=int(std::lround(124*std::cos(a)));
    }else if(i>=660&&i<780){
        y=-32;
        if(i>=720)x=-4-int(i%2);
        else if(i>=700)x=i%2?1:-1;
    }
    pad.rx=u8(128+x);pad.ry=u8(128-y);
    return true;
}
} // namespace nfs4vita::look_test
