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
    bool mirror=false;
    float angle=0, correction=0;
    float sampledX=0,sampledY=0;
    void update(unsigned frame,unsigned car,unsigned cameraMode,bool flipped,float x,float y,float offset){
        if(frame&&last==frame&&owner==car&&mode==cameraMode&&mirror==flipped)return;
        last=frame;owner=car;mode=cameraMode;mirror=flipped;
        sampledX=x;sampledY=y;
        // Match Driving.LookYaw on desktop. The requested angle, including
        // returning to centre, applies on this frame. Only the underlying
        // simulated car and chase pose belong in the presentation history.
        constexpr float deadZone=21.f;
        const bool active=x*x+y*y>deadZone*deadZone;
        angle=active?std::atan2(flipped?-x:x,y):0.f;
        correction=active?offset:0.f;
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
