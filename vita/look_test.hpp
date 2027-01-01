#pragma once
#include "controls.hpp"
#include <algorithm>
#include <cmath>

namespace nfs4vita::look_test {
// Opt-in one-shot driving test. Supply ordinary 8-bit stick coordinates at
// the same boundary as a hardware poll. All steering and physics stay live.
inline bool enabled=false;
inline bool live=false,capture=false,parked=false,quick=false;
// The last track fly-by can still own the camera through scene 403.
// Capture both sides of the pulse once the driving camera owns the view.
constexpr unsigned firstRear=420, movingRear=880;
inline bool rear_test(unsigned frame){
    return quick&&(frame-(firstRear-1)<13 || frame-(movingRear-1)<13);
}
constexpr unsigned stationaryStart=500,stationaryEnd=924;
inline bool stationary(unsigned frame){
    return enabled&&parked&&frame>=stationaryStart&&frame<stationaryEnd;
}
constexpr unsigned start=1000, length=820;
constexpr unsigned sweep=start+length,end=sweep+520;
inline bool observe(unsigned frame){return enabled&&(live||parked)&&frame>=end&&frame<end+3600;}
inline bool physical(unsigned frame){return live&&observe(frame);}
struct Screen {
    float x=0,y=0,sx=0,sy=0;
    unsigned part=99,points=0;
    unsigned precise=0;
};
inline Screen screen;
inline void shadow(float x,float y){
    screen.sx+=x;screen.sy+=y;++screen.points;
}
inline bool sample(unsigned frame,PadSample& pad){
    if(quick){
        const bool down=frame-firstRear<10 || frame-movingRear<10;
        pad.rx=128;pad.ry=down?255:128;
        return true;
    }
    if(stationary(frame)){
        const unsigned n=frame-stationaryStart;
        const float a=.03490658504f*float(n<=212?n:424-n);
        pad.rx=u8(128+int(std::lround(124*std::sin(a))));
        pad.ry=u8(128-int(std::lround(124*std::cos(a))));
        return true;
    }
    const unsigned i=frame-start;
    if(!enabled||frame<start||frame>=end)return false;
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
    }else if(i>=length&&i<length+400){
        // Uneven HID deliveries, including one repeated poll in eight.
        const unsigned n=i-length;
        const unsigned tick=(n%8==7)?n-1:n;
        const float phase=(tick<200?tick:400-tick)+(tick%3==0?.22f:-.12f);
        const float a=phase*.03490658504f;
        x=int(std::lround(118*std::sin(a)));
        y=int(std::lround(118*std::cos(a)));
    }else if(i>=length+430&&i<length+500){
        // Enter directly across the atan2 seam with a noisy shallow tilt.
        x=i%2?3:-3;y=-32;
    }
    pad.rx=u8(128+x);pad.ry=u8(128-y);
    return true;
}
} // namespace nfs4vita::look_test
