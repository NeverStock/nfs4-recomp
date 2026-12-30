#pragma once
#include "wheel_contact.hpp"

namespace nfs4::graphics {

// A borrowed part descriptor for one draw. Addresses refer to the current
// game snapshot. No geometry or simulation state is retained by the part.
struct VehiclePart {
    std::uint32_t owner,slot,axes,origin,mesh;
    using Pose=wheel_contact::Pose;
    using Transform=wheel_depth::CameraSpaceTransform;

    enum class Result { unavailable, unchanged, moved };

    // Resident draws keep the whole transform. A projected draw only needs
    // to read it here for parts whose depth or wheel position can change.
    template<bool Resident,class Source>
    Result prepare(Source source,const typename Source::View* camera,bool first,Pose& pose,
                   Transform& part,float& depth,wheel_depth::Vec& gradient,std::array<float,4>& clip) const {
        if(slot>=57)return Result::unavailable;
        if(first)pose=begin(source,camera);
        if((Resident||controls_depth())&&!source.transform(axes,origin,part))
            return Result::unavailable;
        return controls_depth() && present(source,pose,part,depth,gradient,clip)
               ?Result::moved:Result::unchanged;
    }

    bool wheel() const {return wheel_depth::is_wheel(slot);}
    bool controls_depth() const {return slot==3||slot==5||wheel();}

    // Start a new pose even when a mirror reuses the same car and scratch
    // space. A view owns the returned value, never a pointer into scratch.
    template<class Source>
    Pose begin(Source source,const typename Source::View* view) const {
        return wheel_contact::prepare(source,owner,axes-36*slot,origin-12*slot,view);
    }

    // The returned flag refers only to the transform. Even a stationary
    // wheel still needs its depth slope and signed clipping plane.
    template<class Source>
    bool present(Source source,const Pose& pose,Transform& part,float& depth,
                 wheel_depth::Vec& gradient,std::array<float,4>& clip) const {
        if(wheel()){
            const bool moved=pose.apply(slot,part);
            depth=wheel_depth::offset(source,owner,slot,axes,origin,mesh,part,&gradient,&clip);
            return moved;
        }
        if(slot==3)depth=wheel_depth::liner_offset(source.memory,mesh,part);
        else if(slot==5)depth=wheel_contact::arch_depth(source,owner,axes-36*slot,origin-12*slot,part);
        return false;
    }
};
}
