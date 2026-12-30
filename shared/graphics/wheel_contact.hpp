#pragma once
#include "wheel_depth.hpp"

namespace nfs4::graphics::wheel_contact {
using namespace wheel_depth;
inline Vec sub(const Vec& a,const Vec& b){return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
inline Vec scale(const Vec& a,float s){return {a[0]*s,a[1]*s,a[2]*s};}
inline Vec add(const Vec& a,const Vec& b){return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
inline Vec map(const CameraSpaceTransform& m,const Vec& p){
    return add(add(scale(m[0],p[0]),scale(m[1],p[1])),scale(m[2],p[2]));
}
inline Vec local(const CameraSpaceTransform& dual,const Vec& p){
    return {dot(dual[0],p),dot(dual[1],p),dot(dual[2],p)};
}
inline unsigned corner(unsigned slot){return (slot>=53?2:0)+((slot-47)&1);}

// Contact of a cylinder with the plane. Use the actual hub and both
// shoulders: the rear pivot can be at the axle centre or inside a tyre.
struct Tyre {
    Vec hub,axis,radial_y,radial_z;
    float left,right,radius;
    float distance(const Vec& n,float height)const{
        const float lean=dot(axis,n);
        const float y=dot(radial_y,n),z=dot(radial_z,n);
        const float radial=radius*std::sqrt(y*y+z*z);
        return height+dot(hub,n)+std::min(left*lean,right*lean)-radial;
    }
};

struct Pose {
    Vec travel_axis{};
    float travel[4]{},before[4]{},after[4]{};
    unsigned contacts=0;
    bool valid=false;

    // Lights and other effects use the game's original sprung body pose.
    // A tyre correction must never feed back into that pose or its axes.
    bool apply(unsigned slot,CameraSpaceTransform& t)const{
        if(!valid||!is_wheel(slot))return false;
        const float shift=travel[corner(slot)];
        if(!shift)return false;
        t[3]=add(t[3],scale(travel_axis,shift));
        return true;
    }

    void solve(unsigned i,const Tyre& tyre,const Vec& n,float height,float extent){
        // Move the hub along the suspension, never sideways along a bank.
        // Use the component along the contact normal to measure the residual.
        const float gap=before[i]=tyre.distance(n,height);
        const float limit=.25f*tyre.radius;
        const float clearance=std::max(2.f,height-extent);
        // Droop is limited so that a wheel in free flight stays attached.
        // Compression, on the other hand, must satisfy the contact plane
        // even when a collision rolls one side past the normal bump stop.
        travel[i]=gap<0 ? -gap/n[1] : std::clamp((clearance-gap)/n[1],-limit,0.f);
        Tyre moved=tyre;
        moved.hub[1]+=travel[i];
        after[i]=moved.distance(n,height);
    }
};

template<class Source>
inline Pose prepare(Source source,std::uint32_t owner,std::uint32_t axes,std::uint32_t origins,
                    const typename Source::View* view=nullptr){
    auto& m=source.memory;
    Pose pose;
    if(!owner||!axes||!origins||!m.mapped_span(owner,0x8be,false))return pose;
    const auto* visible=m.mapped_span(0x80117b64,57,false);
    const unsigned model=m.ReadU16(owner+0x8bc),region=m.ReadU8(owner+0x842)>>7;
    if(!visible||model>=50||!visible[47]||!visible[48])return pose;
    const std::uint32_t table=m.ReadU32(0x80117bc0+4*(model+50*region));
    if(!table||!m.mapped_span(table,57*4,false))return pose;
    auto transform=[&](unsigned s,CameraSpaceTransform& t){
        return visible[s]&&source.transform(axes+36*s,origins+12*s,t);
    };
    CameraSpaceTransform body;
    if(!transform(visible[41]?41:visible[42]?42:0,body))return pose;
    CameraSpaceTransform dual;
    const float det=dot(body[0],cross(body[1],body[2]));
    if(std::abs(det)<.01f)return pose;
    for(unsigned i=0;i<3;++i)dual[i]=scale(cross(body[(i+1)%3],body[(i+2)%3]),1.f/det);
    // The ground quad and its normal are world coordinates in 16.16.
    auto vector=[&](unsigned off){
        auto read=[&](std::uint32_t x){return std::int32_t(m.ReadU32(owner+off+x))/65536.f;};
        return Vec{read(0),read(4),read(8)};
    };
    Vec up=vector(0x150);
    const float length=dot(up,up);
    if(length<.75f||length>1.25f)return pose;
    up=scale(up,1.f/std::sqrt(length));
    // Recover world-space axes and offset from the central road sample.
    // The camera includes non-uniform projection scales. Use its inverse.
    CameraSpaceTransform world;
    if(view){
        std::array<std::int32_t,3> ground;
        for(unsigned i=0;i<3;++i)ground[i]=std::int32_t(m.ReadU32(owner+0x168+4*i));
        const auto camera=source.camera(*view,ground);
        const float determinant=dot(camera[0],cross(camera[1],camera[2]));
        if(std::abs(determinant)<.01f)return pose;
        CameraSpaceTransform inverse;
        for(unsigned i=0;i<3;++i)
            inverse[i]=scale(cross(camera[(i+1)%3],camera[(i+2)%3]),1.f/determinant);
        for(unsigned i=0;i<3;++i)world[i]=local(inverse,body[i]);
        world[3]=local(inverse,sub(body[3],scale(camera[3],4)));
    }else{
        world={vector(0xf0),vector(0xfc),vector(0x108),scale(sub(vector(0xa0),vector(0x168)),256.f)};
    }
    Vec n=local(world,up);
    float height=dot(world[3],up);
    const float norm=dot(n,n);
    if(norm<.75f||norm>1.25f)return pose;
    n=scale(n,1.f/std::sqrt(norm));
    height/=std::sqrt(norm);
    const float extent=std::int32_t(m.ReadU32(owner+0x138))/256.f;
    const float half_length=std::int32_t(m.ReadU32(owner+0x13c))/256.f;
    const Vec centre=vector(0x168);
    // Avoid stale ground data, vehicles in flight and overturned cars.
    if(n[1]<.80f||extent<=0||height<.70f*extent||height>1.35f*extent)return pose;
    for(unsigned i=0;i<4;++i){
        unsigned slot=i<2?49+i:51+i;
        if(!visible[slot])slot+=2;
        CameraSpaceTransform t;
        if(!transform(slot,t))return pose;
        const auto v=points(m,m.ReadU32(table+4*slot));
        if(!v.data)return pose;
        Tyre tyre{};
        tyre.hub=local(dual,sub(t[3],body[3]));
        tyre.axis=local(dual,t[0]);
        const float len=dot(tyre.axis,tyre.axis);
        if(len<.6f||len>1.4f)return pose;
        tyre.radial_y=local(dual,t[1]);
        tyre.radial_z=local(dual,t[2]);
        // Disc meshes include the transparent corners of a square. Use
        // the half-width, not the length of the diagonal, as rolling radius.
        tyre.left=tyre.right=v[0][0];
        for(unsigned j=0;j<v.count;++j){
            const auto p=v[j];
            tyre.left=std::min(tyre.left,float(p[0]));
            tyre.right=std::max(tyre.right,float(p[0]));
            tyre.radius=std::max(tyre.radius,float(std::max(std::abs(int(p[1])),std::abs(int(p[2])))));
        }
        if(tyre.radius<8||tyre.radius>extent*1.5f||std::abs(tyre.distance({0,1,0},extent))>tyre.radius)return pose;
        // Newton_FindGroundElevationAndNormal stores four separate hits,
        // front left/right then rear left/right. A kerb may be under just
        // one tyre. Fast/distant cars may have no current corner samples.
        const unsigned hit=0x28c+0x30*i;
        const Vec surface=vector(hit+12);
        const float length2=dot(surface,surface);
        if(length2>=.75f&&length2<=1.25f){
            const Vec delta=scale(sub(vector(hit),centre),256.f);
            const Vec hub=add(tyre.hub,scale(tyre.axis,.5f*(tyre.left+tyre.right)));
            const Vec offset=sub(sub(delta,world[3]),map(world,hub));
            const Vec normal=local(world,surface);
            const float mag=dot(normal,normal);
            // Discard stale hits after a reset or when changing simulation
            // detail. Allow for one physics tick of forward movement.
            const float reach=std::max(4*tyre.radius,half_length);
            if(mag>=.75f&&mag<=1.25f&&dot(offset,offset)<reach*reach&&
               std::abs(dot(offset,world[0]))<1.5f*tyre.radius){
                const float inv=1.f/std::sqrt(mag);
                const Vec axis=scale(normal,inv);
                const float distance=dot(sub(world[3],delta),surface)*inv;
                if(axis[1]>=.80f&&std::abs(distance-height)<=tyre.radius){
                    pose.solve(i,tyre,axis,distance,extent);
                    pose.contacts|=1u<<i;
                    continue;
                }
            }
        }
        pose.solve(i,tyre,n,height,extent);
    }
    pose.travel_axis=body[1];
    pose.valid=true;
    return pose;
}

// Slot 5 is the authored translucent arch gradient. A steered tyre's near
// shoulder advances by another radius * sin(steer) beyond the disc centre.
// Keep the gradient in front of that swept edge, not at a fixed layer.
template<class Source>
inline float arch_depth(Source source,std::uint32_t owner,std::uint32_t axes,std::uint32_t origins,const CameraSpaceTransform& arch){
    auto& m=source.memory;
    const float side=arch[0][2];
    const float fade=std::clamp((std::abs(side)-.45f)*2.5f,0.f,1.f);
    if(!fade)return 0;
    const unsigned slot=side>0?47:48;
    CameraSpaceTransform wheel;
    if(!source.transform(axes+36*slot,origins+12*slot,wheel))return 0;
    const unsigned model=m.ReadU16(owner+0x8bc),region=m.ReadU8(owner+0x842)>>7;
    if(model>=50)return 0;
    const std::uint32_t table=m.ReadU32(0x80117bc0+4*(model+50*region));
    if(!table||!m.ReadU8(0x80117b64+slot))return 0;
    const std::uint32_t mesh=m.ReadU32(table+4*slot);
    const auto v=points(m,mesh);
    if(!v.data)return 0;
    const float bias=offset(source,owner,slot,axes+36*slot,origins+12*slot,mesh,wheel);
    const float det=dot(arch[0],cross(arch[1],arch[2]));
    if(std::abs(det)<.01f)return 0;
    const auto x=scale(cross(arch[1],arch[2]),1.f/det);
    const float a=dot(x,wheel[1]),b=dot(x,wheel[2]);
    float r=0;
    for(unsigned i=0;i<v.count;++i){
        auto p=v[i];r=std::max(r,float(std::max(std::abs(int(p[1])),std::abs(int(p[2])))));
    }
    return std::min(.1f*std::max(0.f,arch[3][2]),fade*(bias+4.f+r*std::sqrt(a*a+b*b)));
}
}
