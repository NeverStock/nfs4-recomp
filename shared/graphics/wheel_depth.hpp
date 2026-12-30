#pragma once
#include <array>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace nfs4::graphics::wheel_depth {
using Vec=std::array<float,3>;
using CameraSpaceTransform=std::array<Vec,4>;

// The split front discs, both tread meshes and both rear meshes alternate
// left/right. The distant model has painted wheels and no such parts.
constexpr bool is_wheel(unsigned slot){return slot>=47&&slot<=56;}

inline float dot(const Vec& a,const Vec& b){
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
inline Vec cross(const Vec& a,const Vec& b){
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}

struct Points {
    const std::uint8_t* data=nullptr;
    unsigned count=0;
    std::array<std::int16_t,3> operator[](unsigned i) const{
        std::array<std::int16_t,3> p;
        std::memcpy(p.data(),data+6*i,6);
        return p;
    }
};
template<class Ram>
inline Points points(Ram& m,std::uint32_t mesh){
    if(!mesh||!m.mapped_span(mesh,28,false))return {};
    const unsigned count=m.ReadU16(mesh);
    const std::uint32_t addr=m.ReadU32(mesh+16);
    if(!addr||!count||count>256)return {};
    return {m.mapped_span(addr,count*6,false),count};
}

// Return model units for the depth test only. The camera transform contains
// non-uniform projection scales, so use its inverse, not its transpose.
// Some rear hubs are at the axle centre, others at the individual wheels.
inline float clearance(float side,const CameraSpaceTransform& body,const Points& skin,
                       const CameraSpaceTransform& wheel,const Points& tyre,Vec* gradient=nullptr,Points shade={},
                       std::array<float,4>* clip=nullptr){
    if(!tyre.data||!skin.data||wheel[3][2]<=0)return 0;
    const Vec normal=cross(body[1],body[2]);
    const float det=dot(normal,body[0]);
    if(std::abs(det)<.01f)return 0;
    const float inv=1.f/det;
    const Vec lateral={normal[0]*inv,normal[1]*inv,normal[2]*inv};
    const Vec delta={wheel[3][0]-body[3][0],wheel[3][1]-body[3][1],wheel[3][2]-body[3][2]};
    const float hub=side*dot(lateral,delta);
    int edge=0,radius=0;
    for(unsigned i=0;i<tyre.count;++i){
        const auto p=tyre[i];
        edge=std::max(edge,int(side)*p[0]);
        radius=std::max({radius,std::abs(int(p[1])),std::abs(int(p[2]))});
    }
    if(!edge||!radius)return 0;
    const float outer=hub+edge*dot(lateral,wheel[0]);
    // Use the face, not the steering axis, for visibility. Never bring the
    // far tyre through the shell, including when looking down the bonnet.
    const float distance2=dot(wheel[3],wheel[3])*dot(lateral,lateral);
    const float facing=(-side*dot(lateral,body[3])-outer)/std::sqrt(distance2);
    // At an oblique view only the inward correction is needed. Keep
    // the separate, positive arch-shading offset restricted to side views.
    if(facing<=(gradient ? .05f : .4f)&&!(clip&&shade.data&&gradient))return 0;
    const auto up=cross(body[2],body[0]);
    const float y=dot(up,delta)*inv;
    const float z=dot(cross(body[0],body[1]),delta)*inv;
    // The edges of a coarse flank may span the complete wheel opening.
    // Include their endpoints on either side, even under suspension travel.
    float arch=0;
    for(unsigned i=0;i<skin.count;++i){
        const auto p=skin[i];
        if(std::abs(p[2]-z)<=2.25f*radius&&std::abs(p[1]-y)<=2.25f*radius)
            arch=std::max(arch,side*p[0]);
    }
    if(!arch)return 0;
    // The lateral excursion of the circular face is invariant under spin.
    // Fade continuously at oblique angles and limit the shift near the lens.
    const float dy=dot(lateral,wheel[1]),dz=dot(lateral,wheel[2]);
    const float sweep=radius*std::sqrt(dy*dy+dz*dz);
    const float t=std::clamp((facing-.4f)*2.f,0.f,1.f);
    if(gradient){
        // Keep the upper shoulder behind the painted aperture and the
        // footprint in front of the road. Only clip Z is affected. Express
        // body up in the rotating wheel basis so the depth plane cannot spin.
        const float fade=t*t*(3.f-2.f*t);
        const float ray=std::max(.5f,facing);
        float centre=fade*std::clamp((arch-outer-.23f*radius-.55f*sweep)/ray,
                                        -.52f*radius,.12f*radius);
        const float foot=fade*std::clamp((arch-outer+.16f*radius+.3f*sweep)/ray,
                                      .14f*radius,.45f*radius);
        // A lowered or compressed wheel sweeps its shoulder through the
        // lip well before the top of the tyre reaches the top of the wing.
        // Find the crown of this opening in body space. Slot 5 is the
        // fixed arch shade, spanning both axles. Some LODs omit it.
        float crown=0.f,lip=arch-.23f*radius;
        bool found=false;
        for(unsigned i=0;i<shade.count;++i){
            const auto p=shade[i];
            if(std::abs(p[2]-z)>1.5f*radius||std::abs(side*p[0]-arch)>.5f*radius)continue;
            if(!found||p[1]>crown){
                found=true;
                crown=p[1];
                lip=std::min(arch-.23f*radius,side*p[0]-.05f*radius);
            }
        }
        // At the arch lip the outward excursion of a steered circular
        // disc is sweep * sqrt(1-h*h). Solve for the centre of the same
        // linear depth ramp, keeping its value at the footprint fixed.
        const float faceY=y+side*edge*inv*dot(up,wheel[0]);
        // A depth offset cannot hide a tyre above the silhouette of
        // a low wing. Trim only the portion above the authored opening,
        // in the rotating mesh's local coordinates. Never scale the disc.
        if(clip&&found){
            const Vec localUp={inv*dot(up,wheel[0]),inv*dot(up,wheel[1]),inv*dot(up,wheel[2])};
            const float limit=crown+.06f*radius-y;
            if(limit<radius*std::sqrt(dot(localUp,localUp))+edge*std::abs(localUp[0]))
                *clip={-localUp[0],-localUp[1],-localUp[2],limit};
        }
        if(facing<=.05f)return 0;
        const float h=std::clamp((crown-faceY)/radius,0.f,1.f);
        const float reach=sweep*std::sqrt(1.f-h*h);
        const float edgeDepth=(lip-outer-reach)/std::max(.25f,facing);
        const float bound=std::max(-.85f*radius,(edgeDepth+h*foot)/(1.f+h));
        const float sideView=std::clamp((facing-.05f)/.32f,0.f,1.f);
        centre=std::min(centre,sideView*sideView*(3.f-2.f*sideView)*bound);
        // In a hard impact the hub itself can reach the arch crown.
        // Beyond the rounded shoulder, allow for the wing curving
        // inwards over the wheel. Pivot about the same footprint so
        // the depth correction cannot bury the bottom of the tyre.
        if(found){
            const float compression=std::clamp(faceY+.75f*radius-crown,0.f,float(radius));
            centre=std::min(centre,-1.65f*compression);
        }
        for(unsigned i=0;i<3;++i)(*gradient)[i]=(centre-foot)*inv*dot(up,wheel[i])/radius;
        return centre;
    }
    const float recess=arch-outer+sweep;
    // The body pass can use up to two track units of layer separation.
    // Resolve lateral clearance along the view ray in car units (4:1).
    return t*t*(3.f-2.f*t)*std::clamp(recess/std::max(.5f,facing)+8.f,0.f,std::min(.65f*radius,.04f*wheel[3][2]));
}

// Only the plain inner wells use these materials. Some cars reuse slot
// 3 for painted geometry, which must retain normal body depth.
template<class Ram>
inline float liner_offset(Ram& m,std::uint32_t mesh,const CameraSpaceTransform& part){
    if(!mesh||!m.mapped_span(mesh,28,false))return 0;
    const unsigned count=m.ReadU16(mesh+2);
    const std::uint32_t faces=m.ReadU32(mesh+24);
    if(!faces||!count||count>4096)return 0;
    const auto* f=m.mapped_span(faces,12*count,false);
    if(!f)return 0;
    for(unsigned i=0;i<count;++i)if(f[12*i+2]!=20&&f[12*i+2]!=22)return 0;
    const auto v=points(m,mesh);
    if(!v.data)return 0;
    int width=0;
    for(unsigned i=0;i<v.count;++i)width=std::max(width,std::abs(int(v[i][0])));
    const float view=std::clamp((std::abs(part[0][2])-.25f)*2.5f,0.f,1.f);
    return -.58f*width*view;
}

template<class Source>
inline float offset(Source source,std::uint32_t owner,unsigned slot,std::uint32_t axes,std::uint32_t origin,std::uint32_t mesh,
                    const CameraSpaceTransform& wheel,Vec* gradient=nullptr,std::array<float,4>* clip=nullptr){
    auto& m=source.memory;
    if(clip)*clip={};
    if(gradient)*gradient={};
    if(!is_wheel(slot)||!owner||!m.mapped_span(owner+0x842,0x7c,false))return 0;
    const unsigned model=m.ReadU16(owner+0x8bc),country=m.ReadU8(owner+0x842)>>7;
    if(model>=50)return 0;
    const auto* visible=m.mapped_span(0x80117b64,57,false);
    const std::uint32_t table=m.ReadU32(0x80117bc0+4*(model+50*country));
    if(!visible||!table||!m.mapped_span(table,57*4,false)||m.ReadU32(table+slot*4)!=mesh)return 0;
    const unsigned flank=(slot&1)?41:42;
    const unsigned shell=visible[flank]?flank:0;
    if(!visible[shell])return 0;
    CameraSpaceTransform body;
    if(!source.transform(axes-36*(slot-shell),origin-12*(slot-shell),body))return 0;
    // Match the tread to the outer disc even when the low detail tyre is
    // narrower by a few units. Otherwise the two surfaces split on turns.
    const unsigned disc=47+((slot-47)&1);
    if(slot<53&&visible[disc])mesh=m.ReadU32(table+disc*4);
    Points shade;
    if(gradient&&visible[5]){
        const std::uint32_t part=m.ReadU32(table+4*5);
        const auto opening=points(m,part);
        if(opening.data&&m.ReadU16(part+2)){
            const std::uint32_t faces=m.ReadU32(part+24);
            const auto* first=faces?m.mapped_span(faces,3,false):nullptr;
            if(first&&first[2]==32&&(first[0]&1))shade=opening;
        }
    }
    return clearance((slot&1)?-1.f:1.f,body,points(m,m.ReadU32(table+4*shell)),wheel,points(m,mesh),gradient,shade,clip);
}
}
