#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace nfs4vita::look {
constexpr float turn=6.2831853071795864769f;

// The right stick is sampled per displayed frame, not per physics tick.
// Cache a single result even if Draw builds several views of one player.
struct Input {
    unsigned last=0, owner=0, mode=0;
    bool mirror=false,engaged=false;
    float angle=0, correction=0, speedLimit=0;
    void update(unsigned frame,unsigned car,unsigned cameraMode,bool flipped,int x,int y,float offset){
        if(owner!=car||mode!=cameraMode||mirror!=flipped||(last!=frame&&last+1!=frame)){
            *this={};
            owner=car;mode=cameraMode;mirror=flipped;
        }
        if(frame&&last==frame)return;
        last=frame;
        // Hysteresis avoids re-entering free look on one count of noise.
        const int r2=x*x+y*y;
        const bool active=engaged?r2>22*22:r2>=26*26;
        if(active!=engaged)speedLimit=0;
        engaged=active;
        if(!active&&angle==0&&correction==0)return;
        // Ease angular speed, never scale a signed heading. +pi and -pi
        // must remain the same direction even on a shallow deflection.
        const float pressure=active?std::clamp((std::sqrt(float(r2))-26.f)/18.f,0.f,1.f):1.f;
        speedLimit=std::min(speedLimit+.035f,.12f+.09f*pressure);
        const float target=active?std::atan2(float(flipped?-x:x),float(y)):0.f;
        const float delta=std::remainder(target-angle,turn);
        angle=std::abs(delta)<.0001f?target:std::remainder(angle+
            std::clamp((.24f+.21f*pressure)*delta,-speedLimit,speedLimit),turn);
        // Keep the chase-camera offset tied to the simulated car. Bound
        // only the hand-off from automatic tracking or a large spin.
        const float desired=active?offset:0.f;
        const float error=std::remainder(desired-correction,turn);
        const float limit=std::min(speedLimit,.07f);
        correction=std::abs(error)<=limit?desired:std::remainder(
            correction+std::copysign(limit,error),turn);
    }
};

// A scratch view is valid only between the driving hook and the final
// camera hook. Never retain pointers into guest RAM across frames.
struct Rotation {
    unsigned view=0,owner=0,mode=0;
    float s=0,c=1;
    std::int32_t requestedX=0,requestedZ=0;
};
inline Input input[2];
inline Rotation pending[2];
inline unsigned frameNumber=0;
inline void begin(unsigned frame){
    frameNumber=frame;
    for(auto& p:pending)p={};
    if(!frame)for(auto& i:input)i={};
}
} // namespace nfs4vita::look
