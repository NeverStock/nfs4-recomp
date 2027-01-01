#pragma once
#include <array>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstring>
#if defined(__ARM_NEON) && (defined(__vita__) || defined(NFS4_DESKTOP_MESH))
#define NFS4_WHEEL_NEON
#include <arm_neon.h>
#elif defined(NFS4_DESKTOP_MESH) && (defined(__SSE2__) || defined(_M_X64))
#define NFS4_WHEEL_SSE2
#include <emmintrin.h>
#endif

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

#if defined(NFS4_WHEEL_SSE2)
// Four packed XYZ triples occupy exactly 24 bytes. The loads overlap by
// eight bytes so even a group ending at a page boundary is safe.
struct FourPoints { __m128i xy,z; };
inline FourPoints load_four(const std::uint8_t* src){
    __m128i a,b;
    std::memcpy(&a,src,16);
    std::memcpy(&b,src+8,16);
    const auto p01=_mm_unpacklo_epi16(a,_mm_srli_si128(a,6));
    const auto p23=_mm_unpacklo_epi16(_mm_srli_si128(b,4),_mm_srli_si128(b,10));
    return {_mm_unpacklo_epi32(p01,p23),_mm_unpackhi_epi32(p01,p23)};
}
inline __m128 to_float4(__m128i v){
    return _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(v,v),16));
}
#endif

// Only process complete groups. NEON also needs halfword alignment.
struct TyreBounds {int left,right,radius;};
inline TyreBounds tyre_bounds(const Points& v){
    if(!v.count)return {};
    TyreBounds b{32767,-32768,0};
    unsigned i=0;
#if defined(NFS4_WHEEL_NEON)
    if(v.count>=4&&!(reinterpret_cast<std::uintptr_t>(v.data)&1)){
        auto lo=vdup_n_s16(32767),hi=vdup_n_s16(-32768);
        auto radius=vdup_n_u16(0);
        for(;i+4<=v.count;i+=4){
            const auto xyz=vld3_s16(reinterpret_cast<const std::int16_t*>(v.data+6*i));
            lo=vmin_s16(lo,xyz.val[0]);
            hi=vmax_s16(hi,xyz.val[0]);
            // The magnitude of -32768 is representable only as unsigned.
            const auto y=vreinterpret_u16_s16(vabs_s16(xyz.val[1]));
            const auto z=vreinterpret_u16_s16(vabs_s16(xyz.val[2]));
            radius=vmax_u16(radius,vmax_u16(y,z));
        }
        lo=vpmin_s16(lo,lo);
        hi=vpmax_s16(hi,hi);
        radius=vpmax_u16(radius,radius);
        b={vget_lane_s16(vpmin_s16(lo,lo),0),vget_lane_s16(vpmax_s16(hi,hi),0),
           vget_lane_u16(vpmax_u16(radius,radius),0)};
    }
#elif defined(NFS4_WHEEL_SSE2)
    if(v.count>=4){
        auto lo=_mm_set1_epi16(32767),hi=_mm_set1_epi16(-32768);
        for(;i+4<=v.count;i+=4){
            const auto p=load_four(v.data+6*i);
            // Fold Y and Z into the upper lanes. Keep signed extrema until
            // the scalar reduction so abs(-32768) is computed in 32 bits.
            const auto xz=_mm_unpacklo_epi64(p.xy,p.z);
            lo=_mm_min_epi16(lo,_mm_min_epi16(p.xy,xz));
            hi=_mm_max_epi16(hi,_mm_max_epi16(p.xy,xz));
        }
        lo=_mm_min_epi16(lo,_mm_srli_epi64(lo,32));
        hi=_mm_max_epi16(hi,_mm_srli_epi64(hi,32));
        lo=_mm_min_epi16(lo,_mm_srli_epi64(lo,16));
        hi=_mm_max_epi16(hi,_mm_srli_epi64(hi,16));
        b={std::int16_t(_mm_extract_epi16(lo,0)),std::int16_t(_mm_extract_epi16(hi,0)),
           std::max(-int(std::int16_t(_mm_extract_epi16(lo,4))),int(std::int16_t(_mm_extract_epi16(hi,4))))};
    }
#endif
    for(;i<v.count;++i){
        const auto p=v[i];
        b.left=std::min(b.left,int(p[0]));
        b.right=std::max(b.right,int(p[0]));
        b.radius=std::max({b.radius,std::abs(int(p[1])),std::abs(int(p[2]))});
    }
    return b;
}

inline float arch_edge(const Points& skin,float side,float y,float z,float reach){
    float arch=0;
    unsigned i=0;
#if defined(NFS4_WHEEL_NEON)
    if(skin.count>=4&&!(reinterpret_cast<std::uintptr_t>(skin.data)&1)){
        const auto cy=vdupq_n_f32(y),cz=vdupq_n_f32(z),limit=vdupq_n_f32(reach);
        auto edge=vdupq_n_f32(0);
        for(;i+4<=skin.count;i+=4){
            const auto xyz=vld3_s16(reinterpret_cast<const std::int16_t*>(skin.data+6*i));
            const auto dy=vabdq_f32(vcvtq_f32_s32(vmovl_s16(xyz.val[1])),cy);
            const auto dz=vabdq_f32(vcvtq_f32_s32(vmovl_s16(xyz.val[2])),cz);
            const auto inside=vandq_u32(vcleq_f32(dy,limit),vcleq_f32(dz,limit));
            const auto x=vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(xyz.val[0])),side);
            edge=vmaxq_f32(edge,vbslq_f32(inside,x,vdupq_n_f32(0)));
        }
        const auto pair=vmax_f32(vget_low_f32(edge),vget_high_f32(edge));
        arch=vget_lane_f32(vpmax_f32(pair,pair),0);
    }
#elif defined(NFS4_WHEEL_SSE2)
    if(skin.count>=4){
        const auto cy=_mm_set1_ps(y),cz=_mm_set1_ps(z),limit=_mm_set1_ps(reach);
        const auto sign=_mm_set1_ps(-0.f),direction=_mm_set1_ps(side);
        auto edge=_mm_setzero_ps();
        for(;i+4<=skin.count;i+=4){
            const auto p=load_four(skin.data+6*i);
            const auto dy=_mm_andnot_ps(sign,_mm_sub_ps(to_float4(_mm_srli_si128(p.xy,8)),cy));
            const auto dz=_mm_andnot_ps(sign,_mm_sub_ps(to_float4(p.z),cz));
            const auto inside=_mm_and_ps(_mm_cmple_ps(dy,limit),_mm_cmple_ps(dz,limit));
            edge=_mm_max_ps(edge,_mm_and_ps(inside,_mm_mul_ps(to_float4(p.xy),direction)));
        }
        edge=_mm_max_ps(edge,_mm_movehl_ps(edge,edge));
        arch=_mm_cvtss_f32(_mm_max_ss(edge,_mm_shuffle_ps(edge,edge,0x55)));
    }
#endif
    for(;i<skin.count;++i){
        const auto p=skin[i];
        if(std::abs(p[2]-z)<=reach&&std::abs(p[1]-y)<=reach)
            arch=std::max(arch,side*p[0]);
    }
    return arch;
}

#undef NFS4_WHEEL_NEON
#undef NFS4_WHEEL_SSE2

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
    const auto bounds=tyre_bounds(tyre);
    const int edge=std::max(0,int(side)*(side<0?bounds.left:bounds.right));
    const int radius=bounds.radius;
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
    const float arch=arch_edge(skin,side,y,z,2.25f*radius);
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
