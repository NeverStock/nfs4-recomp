#include "game.hpp"
#include "../shared/graphics/effect_rules.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "vehicle_state.hpp"
#endif
#include "precision.hpp"
#include "projection.hpp"
#include "projected_state.hpp"
#include "phase.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#ifdef NFS4_DIRECT_DRAWS
#include "direct_draw.hpp"
#include "simulation_profile.hpp"
#if defined(__vita__) || defined(__SWITCH__)
#include "presentation_motion.hpp"
#endif
#if defined(__vita__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#endif
#include "road_mesh.hpp"
#include "draw_packet.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace nfs4vita {
namespace PgxpGte { extern u32 ProjectionOwner; void SetLastSurfaceDecal(float); }
namespace PgxpMemory { const PgxpValue* projected_vertex(u32,u32); bool integer_half(u32,int16_t); void Store(u32,const PgxpValue&,u32); }
namespace PgxpMemory { void correct_road_corner(u32,u32,const geometry::Vec3&,int,float,float); }
namespace {
using geometry::Vec3;
std::array<Vec3,4> corners{};
// Subdividing one road quad repeatedly reuses a small set of guest addresses.
// Keep the entries across quads to avoid allocating four hash nodes per face.
struct Corner {
    u32 address;
    Vec3 point,screen;
    bool projected;
    unsigned grid,next;
};
std::vector<Corner> vertices;
struct CornerBucket {unsigned serial=0,head=0;};
std::array<CornerBucket,128> corner_slots{};
unsigned road_serial=0;
static CornerBucket& corner_slot(u32 address){return corner_slots[(address>>4)&127];}
Corner* find_corner(u32 address){
    const auto& slot=corner_slot(address);
    if(slot.serial==road_serial)for(unsigned i=slot.head;i;i=vertices[i-1].next)
        if(vertices[i-1].address==address)return &vertices[i-1];
    return nullptr;
}
void set_corner(u32 address,Vec3 point,unsigned grid){
    if(auto* prior=find_corner(address)){prior->point=point;prior->projected=false;prior->grid=grid;}
    else{
        auto& slot=corner_slot(address);
        vertices.push_back({address,point,{},false,grid,slot.serial==road_serial?slot.head:0});
        slot={road_serial,unsigned(vertices.size())};
    }
}
unsigned next_corner=0;
int transform=0;
float scale=0,bias=0,projection=0,center_x=0,center_y=0;
struct CachedGridPoint {Vec3 screen; unsigned serial=0;};
std::array<CachedGridPoint,81> grid_points{};
std::array<RoadBasis,256> road_bases{};
bool weighted_draw=false;
struct RoadPacket {
    u32 address,serial;
    unsigned count;
    std::array<u8,4> grid;
    Vec3 screen[4];
};
std::array<RoadPacket,8192> road_packets{};
struct DirectRoad {
    RoadProjection view{};
    RoadBasis::Point points[4];
    u32 command=0;
};
std::array<DirectRoad,2048> direct_quads{};
DirectRoad& direct_slot(u32 address){return direct_quads[((address>>2)*2654435761u)>>21];}
RoadPacket& packet_slot(u32 address){return road_packets[((address>>2)*2654435761u)>>19];}
std::array<PgxpValue,17> top_ring{},bottom_ring{};
void store_screen(Memory& m,u32 dest,PgxpValue value,float x,float y,float z){
    value.Value=value.ProjectedWord=m.ReadU32(dest);
    value.X=x;value.Y=y;value.Z=z;
    PgxpMemory::Store(dest,value,value.Value);
}
PgxpValue project_ring(PgxpValue v,const int16_t* r,const int* tr,const int* view,int x,int y,int z){
    float pos[3];
    for(unsigned i=0;i<3;++i)
        pos[i]=(int64_t(r[i*3])*x+int64_t(r[i*3+1])*y+int64_t(r[i*3+2])*z)/4096.f+tr[i];
    v.Z=std::max({1.f,pos[2],view[0]*.5f});
    v.X=view[1]/65536.f+pos[0]*view[0]/v.Z;
    v.Y=view[2]/65536.f+pos[1]*view[0]/v.Z;
    return v;
}
Corner* store_corner(Memory& m,u32 vertex){
    auto* corner=find_corner(vertex);
    if(!corner)return nullptr;
    if(!corner->projected){
        auto& cached=grid_points[corner->grid<81?corner->grid:0];
        if(corner->grid<81 && cached.serial==road_serial)corner->screen=cached.screen;
        else{
            const auto& camera=corner->point;
            const float w=std::max(projection*.125f,camera.Z);
            if(w<=0)return nullptr;
            const float factor=projection/w;
            corner->screen={center_x+camera.X*factor,center_y+camera.Y*factor,w};
            if(corner->grid<81){
                cached={corner->screen,road_serial};
                if(weighted_draw)
                    road_bases[road_serial%road_bases.size()].camera[corner->grid]={camera.X,camera.Y,camera.Z};
            }
        }
        corner->projected=true;
    }
    const u32 dest=vertex+8,word=m.ReadU32(dest);
    PgxpMemory::correct_road_corner(dest,word,corner->screen,transform,scale,bias);
    return corner;
}
}
void Enhancements_FitCamera(Memory& m,u32 view){
    constexpr double scale_x=(4.0/3)/(960.0/544);
    for(u32 i=0;i<12;i+=4){
        const u32 a=view+12+i;
        m.WriteU32(a,int32_t(std::nearbyint(int32_t(m.ReadU32(a))*scale_x)));
    }
}
void Enhancements_StoreSkyVertex(Memory& m,u32 dest){
    // The game replaces projected screen Y with a quarter of camera
    // space Y. Keep both panel axes in the same perspective as the PC path.
    const u32 xy=Gte_Read(14);
    m.WriteU32(dest,xy);
    if(Pgxp_MemoryTracking)PgxpMemory::Store(dest,PgxpGte::screen(2),xy);
}
void Enhancements_CaptureHorizon(Memory& m,u32 ring,u32 stack){
    // GP+0x133c points to the original SVECTOR array. Use each column's
    // depth for both heights, including the duplicate at the panorama seam.
    if(!Pgxp_MemoryTracking)return;
    int16_t r[9];int tr[3],view[3];
    const bool valid=ring&&m.mapped_span(ring,8*top_ring.size(),false)&&
        geometry::Snapshot(PgxpGte::screen(2).Transform,r,tr,view);
    const int top=int16_t(m.ReadU16(stack+0x2a)),bottom=int16_t(m.ReadU16(stack+0x32));
    for(unsigned i=0;i<top_ring.size();++i){
        top_ring[i]=bottom_ring[i]={};
        const u32 a=0x1f800058+4*i;
        PgxpValue v{};
        if(!valid||!PgxpMemory::TryProjected(a,m.ReadU32(a),v))continue;
        const int x=int16_t(m.ReadU16(ring+8*i)),z=int16_t(m.ReadU16(ring+8*i+4));
        top_ring[i]=project_ring(v,r,tr,view,x,top,z);
        bottom_ring[i]=project_ring(v,r,tr,view,x,bottom,z);
    }
}
void Enhancements_StoreHorizon(Memory& m){
    if(!Pgxp_MemoryTracking)return;
    for(unsigned i=0;i<top_ring.size();++i){
        const auto& a=top_ring[i];const auto& b=bottom_ring[i];
        if(a.Transform<=0 || int32_t(m.ReadU32(0x1f800124+4*i))<=0)continue;
        store_screen(m,0x1f800014+4*i,a,a.X,a.Y,a.Z);
        store_screen(m,0x1f800058+4*i,b,b.X,b.Y,b.Z);
    }
}
void Enhancements_InterpolateHorizon(Cpu& c,Memory& m){
    using nfs4::graphics::EffectRules;
    u32 dest=c.A0,a=c.A1,b=c.A2,coeff=c.A3;
    const int n=int32_t(m.ReadU32(c.SP+16));const bool per=m.ReadU32(c.SP+20)!=0;
    nfs4_Horizon_InterpolateLineSCoords__FP7DVECTORN20Piii(c,m);
    if(!Pgxp_MemoryTracking)return;
    for(int i=0;i<n;++i,dest+=4,a+=4,b+=4){
        PgxpValue p{},q{};
        if(PgxpMemory::TryProjected(a,m.ReadU32(a),p)&&PgxpMemory::TryProjected(b,m.ReadU32(b),q)&&p.Transform==q.Transform){
            const int weight=int32_t(m.ReadU32(coeff));
            const float z=EffectRules::HorizonDepth(p.Z,q.Z,weight);
            if(z>0)store_screen(m,dest,p,EffectRules::HorizonCoordinate(p.X,q.X,weight),
                                EffectRules::HorizonCoordinate(p.Y,q.Y,weight),z);
        }
        if(per)coeff+=4;
    }
}
void Enhancements_PlaceLensPiece(Memory& m,u32 dest,u32 origin,u32 distance){
    PgxpValue center{};
    if(!PgxpMemory::TryProjected(origin,m.ReadU32(origin),center))return;
    float t=int32_t(distance)/65536.f;
    store_screen(m,dest,center,center.X+t*(320-2*center.X),center.Y+t*(240-2*center.Y),center.Z);
}
void Enhancements_PlaceFlareCorners(Memory& m,u32 dest,u32 origin){
    const u32 xy=m.ReadU32(origin);PgxpValue p{};
    if(!PgxpMemory::TryProjected(origin,xy,p))return;
    for(unsigned i=0;i<4;++i,dest+=4){
        u32 v=m.ReadU32(dest);
        store_screen(m,dest,p,p.X+int16_t(v)-int16_t(xy),p.Y+int16_t(v>>16)-int16_t(xy>>16),p.Z);
    }
}
float TrackGeometry_WorldScale(Memory& m,u32 cache){return m.ReadU32(cache+0xec)==m.ReadU32(0x8013eaa4)?4.f:1.f;}
void TrackGeometry_DrawCarPart(Cpu& c,Memory& m,GameFunction draw){
    const u32 owner=PgxpGte::ProjectionOwner;PgxpGte::ProjectionOwner=c.S3;draw(c,m);PgxpGte::ProjectionOwner=owner;
}
bool car_face_winding(Memory& m,u32 cache,u32& flip,u32& winding){
    // The five car material loops all store MAC0 in the same scratch word.
    // Their original GTE call includes the PC port's subpixel winding test.
    if(cache!=0x1f800000u||projection_tags::word(0x1f80000cu)||
       projection_tags::coprocessor_precise(24)||projection_tags::regs.has(10))return false;
    Gte_Nclip();
    const u32 area=Gte_Read(24);
    m.WriteU32(0x1f800044u,area);projection_tags::word(0x1f800044u)=0;
    flip=m.ReadU32(0x1f80000cu);
    winding=flip?0u-area:area;
    projection_tags::regs.general&=~0xcu;
    return true;
}
static void record_corner(int& index,float world_scale,float depth_bias){
    if(!Pgxp_MemoryTracking)return;
    if(depth_bias)PgxpGte::SetLastSurfaceDecal(depth_bias);
    unsigned i=index++&3;corners[i]=geometry::ProjectedCamera;
    if(!i){next_corner=0;scale=world_scale;bias=depth_bias;transform=PgxpGte::screen(2).Transform;}
}
void TrackGeometry_ProjectCorner(int& index,float world_scale,float depth_bias){
    geometry::TrackRtps(world_scale);
    record_corner(index,world_scale,depth_bias);
}
#ifdef NFS4_WIDE_MESH_PROJECTION
namespace geometry { void project_wide_mesh_vertex(float,int,int,int); }
static std::array<int,3> mesh_origin{};
void TrackGeometry_SetMeshOrigin(Memory& memory,u32 position,u32 camera,int shift){
    for(unsigned i=0;i<mesh_origin.size();++i)
        mesh_origin[i]=int32_t(memory.ReadU32(position+4*i)-memory.ReadU32(camera+4*i))>>shift;
}
void TrackGeometry_ClearMeshOrigin(){mesh_origin={};}
void TrackGeometry_ProjectMeshCorner(int& index,float world_scale,u32 xy,u32 z){
    geometry::project_wide_mesh_vertex(world_scale,mesh_origin[0]+int16_t(xy),
        mesh_origin[1]+int16_t(xy>>16),mesh_origin[2]+int16_t(z));
    record_corner(index,world_scale,0);
}
#endif
#ifdef NFS4_PROFILE_FUNCTIONS
static unsigned road_paths[4]{};
static void count_road(unsigned index){++road_paths[index];}
namespace geometry {void report_track_cache();}
void report_world_profile(){
    log_line("Road quads native %u, projected input cache/control/vertex %u/%u/%u",
             road_paths[0],road_paths[1],road_paths[2],road_paths[3]);
    for(auto& count:road_paths)count=0;
    geometry::report_track_cache();
}
#else
static void count_road(unsigned){}
#endif
#ifdef NFS4_DIRECT_DRAWS
// The game rounds each signed product separately, before adding a row.
// Preserve the high/low pair, carry and scratch registers for the caller.
static inline void fixed_product(Cpu& c){
    const int64_t p=int64_t(int32_t(c.A0))*int32_t(c.A1);
    c.LO=u32(p);c.HI=u32(uint64_t(p)>>32);
    c.T0=c.LO+0x8000u;c.T1=c.HI+(c.T0<0x8000u);
    c.T2=c.T0>>16;c.T3=c.T1<<16;c.V0=c.T2|c.T3;
}
bool scalar_fixed_product(Cpu& c){
    auto& regs=projection_tags::regs;
    if(regs.general&0x30u)return false;
    fixed_product(c);
    regs.general&=~0xf04u;regs.special=0;
    return true;
}
static bool overlap(u32 a,unsigned n,u32 b,unsigned k){
    a&=0x1fffffu;b&=0x1fffffu;
    return a<b+k&&b<a+n;
}
bool scalar_vector_products(Cpu& c,Memory& m){
    const u32 tmp=c.SP+0x10;
    if(((c.S2|c.S3|tmp)&3)||overlap(c.S2,12,tmp,12)||overlap(c.S3,36,tmp,12)||
       projection_tags::regs.has(6))return false;
    const auto* v=m.mapped_span(c.S2,12,false);
    const auto* b=m.mapped_span(c.S3,36,false);
    if(!v||!b||!projection_tags::scalar_words<3>(c.S2)||!projection_tags::scalar_words<9>(c.S3))return false;
    auto* out=m.mapped_span(tmp,12,true);
    if(!out)return false;
    int32_t a[3],matrix[9];
    std::memcpy(a,v,sizeof(a));std::memcpy(matrix,b,sizeof(matrix));
    c.S4=c.A2;
    for(unsigned col=0;col<3;++col){
        auto product=[&](unsigned row){
            return u32((int64_t(a[row])*matrix[3*row+col]+0x8000)>>16);
        };
        c.S1=product(1);
        c.S0=product(0)+c.S1+product(2);
        std::memcpy(out+4*col,&c.S0,4);
    }
    c.A0=u32(a[2]);c.A1=u32(matrix[8]);c.RA=0x800eb900;
    fixed_product(c);
    auto& regs=projection_tags::regs;
    regs.general&=~(0x80000000u|0x130000u|0xf34u);regs.special=0;
    std::memset(&projection_tags::word(tmp),0,3);
    return true;
}
bool scalar_light_matrix(Cpu& c,Memory& m){
    if(((c.A0|c.SP)&3)||overlap(c.A0,36,c.SP,18))return false;
    const auto* src=m.mapped_span(c.A0,36,false);
    if(!src||!projection_tags::scalar_words<9>(c.A0))return false;
    auto* dst=m.mapped_span(c.SP,18,true);
    if(!dst||projection_tags::word(c.SP+16))return false;
    int32_t a[9];u16 packed[9];
    std::memcpy(a,src,sizeof(a));
    for(unsigned col=0;col<3;++col)for(unsigned row=0;row<3;++row)
        packed[3*col+row]=u16(a[3*row+col]>>4);
    std::memcpy(dst,packed,sizeof(packed));
    std::memset(&projection_tags::word(c.SP),0,4);
    c.V0=u32(a[2]>>4);c.V1=u32(a[5]>>4);c.A0=u32(a[8]>>4);c.A1=u32(a[7]>>4);
    projection_tags::regs.general&=~0x3cu;
    return true;
}
#endif
// Keep the original load order and live MIPS registers for a matrix dot
// product. Matrix coefficients are normally scalar even when the PC port
// tracks subpixel screen coordinates elsewhere in the same call.
bool TryMatrixProducts(Cpu& c,Memory& m){
    auto& regs=projection_tags::regs;
    const u32 rhs1=c.A1+c.T3,rhs2=c.A1+c.T4;
    if(regs.general&((1u<<5)|(1u<<11)|(1u<<12)))return false;
    for(u32 addr:{c.T7,c.T2,c.S0,rhs1,c.A2,rhs2})if(projection_tags::word(addr))return false;
    auto scaled=[](u32 word){return int32_t(word)>>3;};
    c.A0=m.ReadU32(c.T7);
    const u32 first=m.ReadU32(c.T2);
    c.T0=m.ReadU32(c.S0);
    const u32 second=m.ReadU32(rhs1);
    c.V1=u32(scaled(m.ReadU32(c.A2)));
    c.V0=u32(scaled(m.ReadU32(rhs2)));
    c.T5=u32(scaled(c.A0))*u32(scaled(first));
    c.A3=u32(scaled(c.T0))*u32(scaled(second));
    const int64_t product=int64_t(int32_t(c.V1))*int32_t(c.V0);
    c.LO=u32(product);c.HI=u32(uint64_t(product)>>32);
    regs.general&=~((1u<<2)|(1u<<3)|(1u<<4)|(1u<<7)|(1u<<8)|(1u<<13));regs.special=0;
    return true;
}
unsigned available_model_iterations(unsigned);
void consume_model_iterations(unsigned);
#ifdef NFS4_DIRECT_DRAWS
#include "simulation_fast.hpp"
#include "quad_search.hpp"
#include "simulation_contacts.hpp"
#include "vehicle_parts.hpp"
// The original routines save live registers and temporary results on the
// emulated stack. Preserve those writes, including the untouched gaps.
// The destination may be either operand, but cannot alias the stack.
template<unsigned Rows>
static bool transform_span(Cpu& c,Memory& m){
    constexpr unsigned words=Rows*3;
    constexpr bool matrix=Rows==3;
    static_assert(Rows==1||Rows==3);
    const u32 a=c.A0,b=c.A1,dst=c.A2,stack=c.SP-56;
    auto& regs=projection_tags::regs;
    constexpr u32 live=matrix?0x200f0070u:0xa01f0070u;
    if((regs.general&live)||((a|b|dst|stack)&3u)||
       overlap(stack,56,a,words*4)||overlap(stack,56,b,36)||overlap(stack,56,dst,words*4))return false;
    if(matrix&&available_model_iterations(12)!=12)return false;
    const auto* left=m.mapped_span(a,words*4,false);
    const auto* right=m.mapped_span(b,36,false);
    if(!left||!right||!projection_tags::scalar_words<words>(a)||!projection_tags::scalar_words<9>(b))return false;
    auto* out=m.mapped_span(dst,words*4,true);
    auto* save=m.mapped_span(stack,56,true);
    if(!out||!save)return false;
    int32_t lhs[words],rhs[9];
    u32 result[words];
    std::memcpy(lhs,left,sizeof(lhs));
    std::memcpy(rhs,right,sizeof(rhs));
    if constexpr(matrix){
        // Each term truncates to the low 32 bits before the signed shift.
#if defined(__vita__) && defined(__ARM_NEON)
        // Three columns at a time. The last load starts at element 5
        // to stay inside a 3x3 matrix, then rotates lanes to [6,7,8,5].
        const auto row=[](const int32_t* m,unsigned start){
            const auto v=vshrq_n_s32(vld1q_s32(m+(start==6?5:start)),3);
            return start==6?vextq_s32(v,v,1):v;
        };
        const auto r0=row(rhs,0),r1=row(rhs,3),r2=row(rhs,6);
        const auto product=[&](int32x4_t x){
            const auto lo=vget_low_s32(x);
            auto sum=vshrq_n_s32(vmulq_lane_s32(r0,lo,0),10);
            sum=vsraq_n_s32(sum,vmulq_lane_s32(r1,lo,1),10);
            sum=vsraq_n_s32(sum,vmulq_lane_s32(r2,vget_high_s32(x),0),10);
            return vreinterpretq_u32_s32(sum);
        };
        // Only lanes 0..2 are used. The next row overwrites lane 3.
        vst1q_u32(result,product(row(lhs,0)));
        vst1q_u32(result+3,product(row(lhs,3)));
        const auto tail=product(row(lhs,6));
        vst1_u32(result+6,vget_low_u32(tail));
        result[8]=vgetq_lane_u32(tail,2);
        lhs[6]>>=3;lhs[8]>>=3;rhs[2]>>=3;rhs[8]>>=3;
#else
        for(auto& x:lhs)x>>=3;
        for(auto& x:rhs)x>>=3;
        for(unsigned row=0;row<3;++row)for(unsigned col=0;col<3;++col){
            auto term=[&](unsigned j){
                return u32(int32_t(u32(lhs[3*row+j])*u32(rhs[3*j+col]))>>10);
            };
            result[row*3+col]=term(0)+term(1)+term(2);
        }
#endif
        const u32 saved[]={c.S0,c.S1,c.S2,c.S3};
        std::memcpy(save+40,saved,sizeof(saved));
        std::memcpy(save,result,sizeof(result));
        std::memset(&projection_tags::word(stack),0,9);
        std::memset(&projection_tags::word(stack+40),0,4);
        c.V0=result[6];c.V1=result[4];c.A0=result[5];c.A2=a+32;c.A3=result[8];
        c.T0=result[7];c.T1=3;c.T2=b+12;c.T3=24;c.T4=36;
        c.T5=u32(lhs[6])*u32(rhs[2]);c.T6=9;c.T7=a+36;c.T8=40;c.T9=44;
        const int64_t last=int64_t(lhs[8])*rhs[8];
        c.HI=u32(uint64_t(last)>>32);c.LO=u32(last);
        regs.general&=~0x0300fffcu;regs.special=0;
        consume_model_iterations(12);
    }else{
        for(unsigned col=0;col<3;++col){
            auto term=[&](unsigned j){return u32((int64_t(lhs[j])*rhs[3*j+col]+0x8000)>>16);};
            result[col]=term(0)+term(1)+term(2);
        }
        const u32 saved[]={c.S0,c.S1,c.S2,c.S3,c.S4,c.RA};
        std::memcpy(save+32,saved,sizeof(saved));
        std::memcpy(save+16,result,sizeof(result));
        std::memset(&projection_tags::word(stack+16),0,3);
        std::memset(&projection_tags::word(stack+32),0,6);
        c.A0=u32(lhs[2]);c.A1=u32(rhs[8]);fixed_product(c);
        c.V1=result[0];c.A3=result[1];c.T0=result[2];
        regs.general&=~0xffcu;regs.special=0;
    }
    std::memcpy(out,result,sizeof(result));
    std::memset(&projection_tags::word(dst),0,words);
    return true;
}
bool transform_vector(Cpu& c,Memory& m){return transform_span<1>(c,m);}
bool compose_matrices(Cpu& c,Memory& m){return transform_span<3>(c,m);}

// Advance over missing or hidden parts in the 57-slot vehicle table. Only
// combine iterations which cannot run an interrupt handler. Lights and
// visible parts continue through their original per-part material paths.
unsigned select_car_slot(Cpu& c,Memory& m){
    auto& regs=projection_tags::regs;
    if(c.S0>57||(c.SP&3)||(regs.general&0x00b10000u)||
       projection_tags::word(c.SP+0x30)||projection_tags::word(c.SP+0x34))return 0;
    const unsigned limit=available_model_iterations(58-c.S0);
    if(!limit)return 0;
    const u32 table=0x80117bc0u+200*c.S7+m.ReadU32(c.SP+0x30);
    if((table&3)||!m.mapped_span(table,4,false)||projection_tags::word(table))return 0;
    const u32 models=m.ReadU32(table);
    const auto* entries=m.mapped_span(models,57*4,false);
    const auto* visible=m.mapped_span(0x80117b64,57,false);
    if((models&3)||!entries||!visible||overlap(c.SP+0x34,4,models,57*4)||
       overlap(c.SP+0x34,4,table,4)||overlap(c.SP+0x34,4,0x80117b64,57))return 0;
    // Only the last inspected slot survives a run of hidden parts. Keep
    // the payload and register tags untouched until a whole slot passes
    // validation, including when the next iteration must service an IRQ.
    const auto* tags=&projection_tags::word(models);
    const u32 start=c.S0;
    u32 index=start,last=0,part=0,count=0;
    unsigned state=0,used=0;
    while(used<limit&&index<57){
        const u32 address=simulation::read(entries,index*4);
        const auto* size=m.mapped_span(address+2,2,false);
        if((address&1)||!size||tags[index]||projection_tags::word(address+2)||
           overlap(c.SP+0x34,4,address+2,2))break;
        u16 n;
        std::memcpy(&n,size,2);
        last=index;part=address;count=n;
        ++used;
        if(n&&visible[index]){state=1;break;}
        ++index;
    }
    if(used){
        c.A2=part;c.V1=count;c.T1=visible[last];
        c.V0=count?0x80110000u:0x80117b64u+last;
        c.T2=0x80117bc0u;
        regs.general&=~0x64cu;
    }
    if(index!=start){
        const unsigned skipped=index-start;
        c.S0=index;c.S5+=12*skipped;c.S4+=36*skipped;
        const u32 offset=m.ReadU32(c.SP+0x34)+3*skipped;
        m.WriteU32(c.SP+0x34,offset);
        if(!state)c.T2=offset;
    }
    if(index==57&&used<limit){
        c.V0=c.S7<<1;regs.general&=~4u;++used;state=2;
    }
    consume_model_iterations(used);
    return state;
}
#endif
bool TryScalarDivide(Cpu& c,Memory& m){
    auto& regs=projection_tags::regs;
    if(regs.general&((1u<<4)|(1u<<5)|(1u<<6)))return false;
    // With a reduced remainder and a divisor <= 2^31, the original shift
    // cannot overflow. Consume precisely the same 32 interrupt poll sites.
    if(c.A1<c.A2&&c.A2<=0x80000000u&&available_model_iterations(32)==32){
        const uint64_t dividend=(uint64_t(c.A1)<<32)|c.A0;
        const u32 quotient=u32(dividend/c.A2);
        c.A1=u32(dividend-uint64_t(quotient)*c.A2);
        c.T2=c.A0&1u;c.A0=0;c.T1=0xffffffffu;c.T3=1u-(quotient&1u);c.V0=quotient;
        regs.general&=~((1u<<2)|(1u<<9)|(1u<<10)|(1u<<11));
        consume_model_iterations(32);
        return true;
    }
    c.V0=0;c.T1=31;
    regs.general&=~((1u<<2)|(1u<<9));
    do{
        Interrupts_Poll(c,m);
        c.T2=c.A0>>31;
        c.A1=(c.A1<<1)|c.T2;
        c.A0<<=1;
        c.T3=c.A1<c.A2;
        c.V0=(c.V0<<1)|u32(!c.T3);
        if(!c.T3)c.A1-=c.A2;
        regs.general&=~((1u<<10)|(1u<<11));
    }while(c.T1--);
    return true;
}
static bool project_road_quad(Cpu& c,Memory& m,int& corner,float world_scale,float depth_bias,
                              const int* wide_origin){
    ScopedPhase timing(Phase::Road);
    // These four table entries contain integer model coordinates. Use the
    // translated sequence if the game supplies any subpixel input instead.
    const u32 base=m.ReadU32(c.S0+0xe0);
    const int dx=int16_t(m.ReadU16(c.S0+0xf4)),dy=int16_t(m.ReadU16(c.S0+0xf6)),dz=int16_t(m.ReadU16(c.S0+0xf8));
    if(wide_origin&&(dx!=wide_origin[0]||dy!=wide_origin[1]||dz!=wide_origin[2]))return false;
    u32 offsets[]={u32(m.ReadU8(c.T4+3))*8,u32(m.ReadU8(c.T4+2))*8,
                   u32(m.ReadU8(c.T4+5))*8,u32(m.ReadU8(c.T4+4))*8};
    if(!PgxpMemory::integer_half(c.S0+0xf4,dx)||!PgxpMemory::integer_half(c.S0+0xf6,dy)||
       !PgxpMemory::integer_half(c.S0+0xf8,dz)||
       projection_tags::word(c.S0+0xe0)){count_road(1);return false;}
    for(int reg=25;reg<=27;++reg)if(projection_tags::coprocessor_precise(reg)){count_road(2);return false;}
    for(u32 off:offsets)if(projection_tags::word(base+off)||projection_tags::word(base+off+4)){count_road(3);return false;}
    const auto ranges=std::minmax_element(offsets,offsets+4);
    const u32 first=*ranges.first,last=*ranges.second;
    const auto* inputs=m.mapped_span(base+first,last-first+8,false);
    auto* stack_data=m.mapped_span(c.SP+0x18,0x2c,true);
    auto* output_data=m.mapped_span(c.S0+0x98,60,true);
    if(!inputs||!stack_data||!output_data){count_road(1);return false;}
    u32 xy[4],z[4];
    for(unsigned i=0;i<4;++i){
        auto *source=inputs+(offsets[i]-first);
        std::memcpy(xy+i,source,4);std::memcpy(z+i,source+4,4);
        if(wide_origin){
            const int x=int16_t(xy[i])+dx,y=int16_t(xy[i]>>16)+dy,depth=int16_t(z[i])+dz;
            if(x!=int16_t(x)||y!=int16_t(y)||depth!=int16_t(depth))return false;
        }
    }
    count_road(0);
    auto* output_tags=&projection_tags::word(c.S0+0x98);
    std::memset(&projection_tags::word(c.SP+0x18),0,8);
    const auto pose=geometry::road_transform();
    for(unsigned i=0;i<4;++i){
        const u32 x=xy[i]+u32(dx),y=u32(int32_t(xy[i])>>16)+u32(dy);
        const u32 packed=(x&65535)|(y<<16),height=(z[i]&0xffff0000u)|u16(z[i]+dz);
        std::memcpy(stack_data+8*i,&packed,4);std::memcpy(stack_data+8*i+4,&height,4);
        u32 mac[3];
        geometry::project_road_point(pose,packed,height,world_scale,mac,i==3,offsets[i]/8);
        record_corner(corner,world_scale,depth_bias);
        std::memcpy(output_data+16*i,mac,sizeof(mac));
        std::memset(output_tags+4*i,0,3);
        if(i==0){
            auto& screen=PgxpGte::screen(2);
            std::memcpy(stack_data+0x28,&screen.Value,4);
            PgxpMemory::Store(c.SP+0x40,screen,screen.Value);
        }
        if(i==3){
            c.T2=x;c.T3=y;
            projection_tags::clear_coprocessor(0,packed);
            projection_tags::clear_coprocessor(1,height);
        }
    }
    c.T0=offsets[3];c.T1=base;c.A0=dz;c.A1=dy;c.A2=dx;c.A3=offsets[2];c.V0=c.S0+0xc8;c.V1=offsets[1];
    projection_tags::regs.general&=~0xffcu;
    return true;
}

#ifdef NFS4_DIRECT_DRAWS
// Each segment connects two pairs of vertices, in winding order 0,1,3,2.
// Keep four projection events (including hidden segments), the scratch MACs,
// the first projected vertex and both signed side-plane tests.
int project_skid_quad(Cpu& c,Memory& m,int& corner,float world_scale,Vertex& start,direct::TyreSegment& segment){
    segment={};
    using namespace simulation;
    u32 from=c.V1,to=c.V0;constexpr u32 macs=0x1f800098u;
    if(!(world_scale>0)||c.S1!=0x1f800000u||((from|to)&3)||((from|to)&0x1fffffffu)>=0x200000u||
       (projection_tags::regs.general&0x2020cu)||projection_tags::word(c.T1+40)||
       projection_tags::coprocessor_precise(25)||projection_tags::coprocessor_precise(26)||
       projection_tags::coprocessor_precise(27))return -1;
    const auto* first=m.mapped_span(from,16,false);
    const auto* second=m.mapped_span(to,16,false);
    if(!first||!second||!projection_tags::scalar_words<4>(from)||
       !projection_tags::scalar_words<4>(to))return -1;
    auto* dst=m.mapped_span(macs,60,true);
    if(!dst)return -1;
    const auto pose=geometry::road_transform();
    if(c.T7<3&&c.S0>=12&&c.S0<=32&&from==c.S2+16+28*c.T7)
        geometry::preview_skid_strip(m,c,pose);
    if(c.T7+1<c.S0){
        const unsigned consumed=geometry::skid_prefix(c,m,pose);
        if(consumed){
            corner+=int(4*consumed);
            from=c.V1;to=c.V0;
            first=m.mapped_span(from,16,false);second=m.mapped_span(to,16,false);
#ifdef __vita__
            if(full_race_test())simulation_profile::skid_quads+=consumed;
#endif
        }
    }
    u32 xyz[4][3];
    geometry::project_skid_points(pose,from,to,first,second,world_scale,xyz,corners.data(),unsigned(corner),start,segment);
    // Exactly one of the four original record_corner calls starts a group.
    corner+=4;next_corner=0;bias=4.f;transform=pose.serial;
    scale=world_scale;
    auto* tags=&projection_tags::word(macs);
    for(unsigned i=0;i<4;++i){
        std::memcpy(dst+16*i,xyz[i],12);
        std::memset(tags+4*i,0,3);
    }
    projection_tags::clear_coprocessor(0,read(second));
    projection_tags::clear_coprocessor(1,read(second,4));
    c.T8=to;
    projection_tags::regs.general&=~0x100000cu;
    auto inside=[&](bool negative){
        for(auto& point:xyz){
            const u32 x=negative?0u-point[0]:point[0];
            c.V1=point[2];
            if(int32_t(x)<int32_t(c.V1))return true;
        }
        return false;
    };
#ifdef __vita__
    if(full_race_test())++simulation_profile::skid_quads;
#endif
    c.V0=inside(false)&&inside(true);
    return int(c.V0);
}
#endif

bool ProjectRoadQuad(Cpu& c,Memory& m,int& corner,float world_scale,float depth_bias){
    return project_road_quad(c,m,corner,world_scale,depth_bias,nullptr);
}

bool ProjectRoadQuad(Cpu& c,Memory& m,int& corner,float world_scale){
    return ProjectRoadQuad(c,m,corner,world_scale,0);
}
#ifdef NFS4_WIDE_MESH_PROJECTION
bool ProjectWideRoadQuad(Cpu& c,Memory& m,int& corner,float world_scale){
    return project_road_quad(c,m,corner,world_scale,0,mesh_origin.data());
}
#endif
// Reserve the next GT3/GT4 and prepend it to the original 24-bit ordering
// chain. Preserve the high byte even if the allocator, packet and bucket alias.
bool build_order_packet(Memory& m,u32 cursor_addr,u32 index_addr,u32 base_addr,
                        unsigned size,u32 code,u32& packet,u32& table,u32& header){
#ifdef NFS4_DIRECT_DRAWS
    direct::legacy("OT link",cursor_addr);
#endif
    if((cursor_addr|index_addr|base_addr)&3)return false;
    if(projection_tags::word(cursor_addr)||projection_tags::word(index_addr)||projection_tags::word(base_addr))return false;
    auto* cursor=m.mapped_span(cursor_addr,4,true);
    const auto* index=m.mapped_span(index_addr,4,false);
    const auto* base=m.mapped_span(base_addr,4,false);
    if(!cursor||!index||!base)return false;
    auto read=[](const u8* p){u32 word;std::memcpy(&word,p,4);return word;};
    auto write=[](u8* p,u32 word){std::memcpy(p,&word,4);};
    const u32 address=read(cursor),slot=read(base)+4*read(index);
    if((address|slot)&3)return false;
    auto* dest=m.mapped_span(address,4,true);
    auto* bucket=m.mapped_span(slot,4,true);
    if(!dest||!bucket)return false;
    write(cursor,address+size);
    header=(read(bucket)&0xffffffu)|code;
    write(dest,header);write(bucket,(read(bucket)&0xff000000u)|(address&0xffffffu));
    projection_tags::word(address)=0;projection_tags::word(slot)=0;
    packet=address;table=slot;
    return true;
}
// Resolve the quad's material and original ordering depth in one bounded
// read of the active track state. The animated material variant uses the same
// near/far threshold as the original draw routine.
bool select_road_material(Cpu& c,Memory& m){
    constexpr u32 far_table=0x8013eaa4u;
    if((c.S0&3)||(c.A2&1)||projection_tags::regs.has(20))return false;
    auto* state=m.mapped_span(c.S0+0x94,0x7b,true);
    const auto* quad=m.mapped_span(c.A2,4,false);
    if(!state||!quad||projection_tags::word(c.S0+0x94)||projection_tags::word(c.S0+0xec)||
       projection_tags::word(c.S0+0xfc)||projection_tags::word(far_table))return false;
    auto word=[](const u8* src){u32 value;std::memcpy(&value,src,4);return value;};
    auto half=[](const u8* src){int16_t value;std::memcpy(&value,src,2);return int(value);};
    const u32 record=word(state+0x68);
    const auto* table=m.mapped_span(record+12,4,false);
    const int index=half(quad+2);
    if(!table||projection_tags::word(record+12)||projection_tags::word(c.A2+2))return false;
    const u32 depth=word(state);
    int offset=index;
    if((c.S4&8)&&state[0x7a]){
        int alternate=half(state+0x48);
        if(projection_tags::word(c.S0+0xdc))return false;
        if(int32_t(depth)>=alternate)offset+=quad[1];
    }
    c.S2=word(table)+16*u32(offset);
    c.A1=depth;c.A0=word(state+0x58);c.V1=m.ReadU32(far_table);
    c.S3=u32(int32_t(depth)>>1);
    std::memcpy(state,&c.S3,4);
    if(c.A0==c.V1){c.S3<<=2;c.V0=c.A0+u32(int32_t(depth)>>4);}
    else c.V0=c.A0+c.S3;
    projection_tags::regs.general&=~((1u<<2)|(1u<<3)|(1u<<4)|(1u<<5)|(1u<<18)|(1u<<19));
    return true;
}
struct RoadTexture { u32 words[4],v0,v1,a0,a1; u8 command; };

// Resolve the road's four UV/CLUT words, including the depth-dependent
// palette table used by the original effect. The selected halfword replaces
// the sentinel in the packet while the guest still sees the lookup registers.
static bool snapshot_road_texture(Cpu& c,Memory& m,const u8* dst,RoadTexture& texture,
                                  const u8* shading_stack=nullptr){
    const auto* src=m.mapped_span(c.S2,16,false);
    auto overlaps=[](const u8* a,unsigned bytes,const u8* b,unsigned n){
        return uintptr_t(a)<uintptr_t(b)+n&&uintptr_t(b)<uintptr_t(a)+bytes;
    };
    if(!src||!projection_tags::scalar_words<4>(c.S2)||overlaps(src,16,dst,52)||
       (shading_stack&&overlaps(src,16,shading_stack,0x14)))return false;
    std::memcpy(texture.words,src,sizeof(texture.words));
    texture.command=src[14]|0x3c;
    texture.v0=0xffff;
    texture.v1=texture.words[0]>>16;
    texture.a0=texture.words[2];
    texture.a1=texture.words[3];
    if(texture.v1!=0xffff)return true;
    if(projection_tags::regs.has(19)||projection_tags::word(c.S0+0xdc))return false;
    const int offset=int16_t(m.ReadU16(c.S0+0xdc));
    const unsigned shift=m.ReadU16(c.S0+0xde)&31u;
    const int depth=int32_t((c.S3-u32(offset))<<4)>>shift;
    constexpr u32 table=0x8012236cu;
    const unsigned row=texture.words[2]>>16;
    const unsigned step=std::clamp(depth,0,15);
    const u32 address=table+32*row+2*step;
    const auto* palette=m.mapped_span(address,2,false);
    if(!palette||projection_tags::word(address)||overlaps(palette,2,dst,52)||
       (shading_stack&&overlaps(palette,2,shading_stack,0x14)))return false;
    u16 clut;std::memcpy(&clut,palette,2);
    texture.words[0]=(texture.words[0]&0xffffu)|(u32(clut)<<16);
    texture.v0=clut;texture.v1=32*row;texture.a0=table;texture.a1=step;
    return true;
}

static void complete_road_texture(Cpu& c,const RoadTexture& texture){
    auto* tags=&projection_tags::word(c.S1);tags[0]=tags[1]=0;
    for(unsigned i=0;i<4;++i)tags[3+3*i]=0;
    c.V0=texture.v0;c.V1=texture.v1;c.A0=texture.a0;c.A1=texture.a1;
    projection_tags::regs.general&=~0x3cu;
}

bool write_road_texture(Cpu& c,Memory& m){
    if((c.S1|c.S2)&3)return false;
    auto* dst=m.mapped_span(c.S1,52,true);
    RoadTexture texture;
    if(!dst||!snapshot_road_texture(c,m,dst,texture))return false;
#if defined(NFS4_PROJECTED_PRECISION) && defined(NFS4_DRAW_PACKET_VERIFY)
    const DrawPacketAudit audit(c);
    void RoadTextureReference(Cpu&,Memory&);
#endif
    dst[3]=u8(c.V0);dst[7]=texture.command;
    for(unsigned i=0;i<4;++i)std::memcpy(dst+12+12*i,texture.words+i,4);
    complete_road_texture(c,texture);
#if defined(NFS4_PROJECTED_PRECISION) && defined(NFS4_DRAW_PACKET_VERIFY)
    audit.verify(c,m,c.S1,52,RoadTextureReference);
#endif
    return true;
}
struct RoadShading { int constant; u32 palette,colours[4]; };

static bool prepare_road_shading(Cpu& c,Memory& m,RoadShading& shading){
    constexpr u32 palette_pointer=0x8013db0c;
    const int constant=int16_t(m.ReadU16(c.S0+0xd8));
    if(projection_tags::regs.general&((1u<<16)|(1u<<17)|(1u<<29)) ||
       projection_tags::word(palette_pointer)||projection_tags::word(c.SP+0x54)||
       !PgxpMemory::integer_half(c.S0+0xd8,constant))return false;
    for(int reg=20;reg<=22;++reg)if(projection_tags::coprocessor_precise(reg))return false;
    const u32 palette=m.ReadU32(palette_pointer);
    int indices[4]={constant};
    unsigned count=1;
    if(constant==-1){
        constexpr unsigned offsets[]={0x1e,0x26,0x36,0x2e};
        count=4;
        for(unsigned i=0;i<count;++i){
            const u32 addr=c.SP+offsets[i];indices[i]=int16_t(m.ReadU16(addr));
            if(!PgxpMemory::integer_half(addr,indices[i]))return false;
        }
    }
    shading.constant=constant;
    shading.palette=palette;
    for(unsigned i=0;i<count;++i){
        const u32 addr=palette+u32(indices[i])*4;
        const auto* source=m.mapped_span(addr,4,false);
        // An aliased colour table can be changed by a scratch/packet store.
        // The original routine interleaves its reads and writes in that case.
        const u32 offset=addr&0x1fffffu;
        if(!source||projection_tags::word(addr)||offset-(c.S1&0x1fffffu)<52 ||
           offset-((c.SP+0x58)&0x1fffffu)<16)return false;
        std::memcpy(shading.colours+i,source,4);
    }
    return true;
}

static void apply_road_shading(Cpu& c,Memory& m,const RoadShading& shading,DrawPacket* packet){
    const auto constant=shading.constant;
    const auto palette=shading.palette;
    const auto& colours=shading.colours;
    auto store=[&](u32 addr,u32 value){m.WriteU32(addr,value);projection_tags::word(addr)=0;};
    auto store_colour=[&](unsigned i,u32 value){
        const u32 address=c.S1+4+12*i;
        if(packet){
            packet->vertex[i].colour=value;
            projection_tags::word(address)=0;
        }else store(address,value);
    };
    auto write_gte=[&](int reg,u32 value){Gte_Write(reg,value);projection_tags::clear_coprocessor(reg,value);};
    c.T7=m.ReadU32(c.SP+0x54);write_gte(8,c.T7);
    u32 written=(1u<<15)|(1u<<2)|(1u<<3)|(1u<<4);
    if(constant!=-1){
        c.A0=u32(constant);c.V1=palette;
        write_gte(6,colours[0]);Gte_Dpcs(12,false);
        const u32 shade=Gte_Read(22);
        store(c.SP+0x64,shade);
        for(unsigned i=0;i<4;++i)store_colour(i,shade);
    }else{
        write_gte(6,colours[3]);Gte_Dpcs(12,false);
        store_colour(3,Gte_Read(22));
        for(unsigned i=0;i<3;++i){store(c.SP+0x58+4*i,colours[i]);write_gte(20+i,colours[i]);}
        write_gte(6,colours[2]);Gte_Dpct(12,false);
        for(unsigned i=0;i<3;++i)store_colour(i,Gte_Read(20+i));
        c.A0=c.S1+4;c.A1=palette;c.A2=c.SP+0x58;c.V1=c.S1+0x10;
        written|=(1u<<5)|(1u<<6);
    }
    c.V0=12;projection_tags::regs.general&=~written;
}

bool shade_road(Cpu& c,Memory& m){
    RoadShading shading;
    if(!prepare_road_shading(c,m,shading))return false;
    apply_road_shading(c,m,shading,nullptr);
    return true;
}

#ifdef NFS4_PROJECTED_PRECISION
bool defer_direct_road(Cpu& c,Memory& m){
    if((!native_polygons_enabled()&&!draw_packet_worker_active())||c.S0!=0x1f800000u||((c.S1|c.S2)&3)||
       (c.S1&0x1fffffffu)>=0x200000u||m.ReadU8(c.S0+0x106))return false;
    auto* destination=native_polygons_enabled()?m.native_geometry_destination(c.S1,52):m.mapped_span(c.S1,52,true);
    const auto* stack=m.mapped_span(c.SP+0x54,0x14,false);
    if(!destination||!stack||(uintptr_t(stack)<uintptr_t(destination)+52&&
                             uintptr_t(destination)<uintptr_t(stack)+0x14))return false;
    RoadTexture texture;
    if(!snapshot_road_texture(c,m,destination,texture,stack))return false;
    RoadQuadPositions positions;
    RoadShading shading;
    if(!capture_road_positions(c,m,positions,destination)||!prepare_road_shading(c,m,shading))return false;
#ifdef NFS4_DRAW_PACKET_VERIFY
    const DrawPacketAudit audit(c);
    void RoadDirectPacketReference(Cpu&,Memory&);
#endif
    DrawPacket input;
    input.count=4;
    input.full_texture=true;
    input.command=texture.command;
    for(unsigned i=0;i<4;++i)input.vertex[i].uv=texture.words[i];
    apply_road_positions(c,positions,&input);
    void capture_direct_road(u32);
    capture_direct_road(c.S1);
    c.V0=0;PgxpCpu_Invalidate(2);
    c.A0=c.S0;PgxpCpu_Move(4,16,c.A0);
    apply_road_shading(c,m,shading,&input);
    const bool native=queue_native_polygon(m,c.S1,destination,input);
    if(!native&&!queue_draw_packet(m,c.S1,input))write_draw_packet(m,c.S1,input);
    complete_road_texture(c,texture);
#ifdef NFS4_DRAW_PACKET_VERIFY
    if(!native)audit.verify(c,m,c.S1,52,RoadDirectPacketReference);
#endif
    return true;
}
#endif
bool road_quad_rejected(Cpu& c,Memory& m){
    const auto* mac=m.mapped_span(c.S0+0x98,60,false);
    // The native projector has already validated and populated this region.
    int32_t x[4],z[4];
    bool right=true,left=true;
    for(unsigned i=0;i<4;++i){
        std::memcpy(x+i,mac+16*i,4);std::memcpy(z+i,mac+16*i+8,4);
        right&=z[i]<x[i];left&=z[i]<int32_t(0u-u32(x[i]));
    }
    if(right){c.V0=1;c.V1=x[2];return true;}
    if(left){c.V0=0u-u32(x[2]);c.V1=1;return true;}
    c.V1=0;
    for(int depth:z){c.V0=u32(depth);if(depth>=0)return false;}
    return true;
}
void TrackGeometry_LoadCorner(u32 address){
    if(!Pgxp_MemoryTracking || next_corner>=4)return;
    if(!next_corner){
        vertices.clear();projection=Gte_ReadControl(26)&65535;
        center_x=int32_t(Gte_ReadControl(24))/65536.f;center_y=int32_t(Gte_ReadControl(25))/65536.f;
        if(!++road_serial){road_serial=1;grid_points={};road_packets={};road_bases={};corner_slots={};}
        weighted_draw=scale>0 && bias==0 && std::all_of(corners.begin(),corners.end(),
            [](const Vec3& v){return v.Z>=projection*.5f+2;});
        if(weighted_draw){
            auto& basis=road_bases[road_serial%road_bases.size()];
            basis.serial=road_serial;basis.scale=scale;
            basis.projection=projection;basis.center_x=center_x;basis.center_y=center_y;
        }
    }
    constexpr unsigned roots[]={0,8,80,72};
    set_corner(address,corners[next_corner],roots[next_corner]);++next_corner;
}
void TrackGeometry_Midpoint(u32 dest,u32 a,u32 b){
    const auto* u=find_corner(a);
    const auto* v=find_corner(b);
    if(!Pgxp_MemoryTracking||!u||!v)return;
    unsigned grid=81;
    if(u->grid<81 && v->grid<81){
        unsigned x=u->grid%9+v->grid%9,y=u->grid/9+v->grid/9;
        if(!((x|y)&1))grid=(y/2)*9+x/2;
    }
    set_corner(dest,{(u->point.X+v->point.X)*.5f,(u->point.Y+v->point.Y)*.5f,(u->point.Z+v->point.Z)*.5f},grid);
}
bool reference_road_subdivision=false;
namespace {
constexpr u32 subdivision_frame_size=0x78;
constexpr u32 subdivision_save_offset=0x50;
constexpr u32 subdivision_saved_registers=0xc0ff0000u; // S0–S7, FP, RA
}

bool enter_road_subdivision(Cpu& c,Memory& m){
    constexpr u32 inputs=subdivision_saved_registers|(1u<<29)|0xf0u;
    if(reference_road_subdivision||(c.SP&3)||(projection_tags::regs.general&inputs))return false;
    const u32 stack=c.SP-subdivision_frame_size;
    const u32 saved=stack+subdivision_save_offset;
    auto* frame=m.mapped_span(saved,0x38,true);
    if(!frame)return false;
    const u32 regs[]={c.S0,c.S1,c.S2,c.S3,c.S4,c.S5,c.S6,c.S7,c.FP,c.RA};
    std::memcpy(frame,regs,sizeof(regs));
    std::memset(&projection_tags::word(saved),0,10);
    std::memcpy(frame+0x2c,&c.A1,4);
    std::memcpy(frame+0x34,&c.A3,4);
    projection_tags::word(stack+0x7c)=projection_tags::word(stack+0x84)=0;
    c.SP=stack;c.S2=c.A0;c.S1=c.A2;
    return true;
}

bool leave_road_subdivision(Cpu& c,Memory& m){
    if(reference_road_subdivision||(c.SP&3)||projection_tags::regs.has(29))return false;
    const u32 saved=c.SP+subdivision_save_offset;
    const auto* frame=m.mapped_span(saved,40,false);
    if(!frame||!projection_tags::scalar_words<10>(saved))return false;
    u32 regs[10];
    std::memcpy(regs,frame,sizeof(regs));
    c.S0=regs[0];c.S1=regs[1];c.S2=regs[2];c.S3=regs[3];c.S4=regs[4];
    c.S5=regs[5];c.S6=regs[6];c.S7=regs[7];c.FP=regs[8];c.RA=regs[9];
    c.SP+=subdivision_frame_size;
    projection_tags::regs.general&=~subdivision_saved_registers;
    return true;
}

// One corner inside all five clipping planes is enough to pass the original
// common-plane tests. Resolve the LOD for both outcomes after that proof.
// The caller still owns the winding test, midpoint projection and emission.
int prepare_road_subdivision(Cpu& c,Memory& m){
    if(reference_road_subdivision||c.S2!=0x1f800000u||((c.S1|c.SP)&3)||
       (projection_tags::regs.general&((1u<<17)|(1u<<18)|(1u<<29))))return -1;
    const auto* camera=m.mapped_span(c.S2+0x10,0x13a,false);
    const auto* first=m.mapped_span(c.S1+4,8,false);
    if(!camera||!first||projection_tags::word(c.S2+0x10)||projection_tags::word(c.S2+0x148))return -1;
    auto half=[](const u8* p){int16_t v;std::memcpy(&v,p,2);return int(v);};
    const int x=half(first+4),y=half(first+6),z0=half(first);
    if(x<0||x>half(camera)||y<0||y>half(camera+2)||z0<0)return -1;
    auto* frame=m.mapped_span(c.SP+0x10,0x88,true);
    if(!frame)return -1;
    auto overlaps_frame=[&](const u8* data,unsigned n){
        const auto a=reinterpret_cast<uintptr_t>(frame),b=reinterpret_cast<uintptr_t>(data);
        return b<a+0x88&&a<b+n;
    };
    if(overlaps_frame(first,8)||overlaps_frame(camera,0x13a)||projection_tags::word(c.S1+4))return -1;
    auto word=[&](unsigned off){u32 v;std::memcpy(&v,frame+off-0x10,4);return v;};
    for(unsigned off:{0x38u,0x40u,0x7cu,0x84u,0x88u,0x8cu,0x90u,0x94u})
        if(projection_tags::word(c.SP+off))return -1;
    const u32 level=word(0x7c),address[]={word(0x84),word(0x88),word(0x8c)};
    if(level>3)return -1;
    int z[3];
    for(unsigned i=0;i<3;++i){
        const u32 addr=address[i]+4;
        const auto* p=m.mapped_span(addr,2,false);
        if(!p||(addr&1)||projection_tags::word(addr)||overlaps_frame(p,2))return -1;
        z[i]=half(p);
    }
    const int distance=((std::min({z0,z[0],z[1],z[2]})+1)>>1)+half(camera+0x138);
    const unsigned required=unsigned(distance<2049)+unsigned(distance<1281)+unsigned(distance<513);
    const u16 cursor=u16(half(frame+0x80)),test_winding=u16(half(frame+0x84));
    std::memcpy(frame+0x28,&cursor,2);std::memcpy(frame+0x30,&test_winding,2);
    std::memcpy(frame,&address[2],4);projection_tags::word(c.SP+0x10)=0;
    c.S0=0x80120918;c.S4=test_winding;c.FP=address[1];c.T9=address[2];c.T7=level;
    c.A0=c.S2;c.A1=c.S1;c.A2=u32(z[0]);c.A3=u32(z[1]);c.T0=u32(z[2]);
    c.V0=level<required;c.V1=required?u32(distance<513):u32(z[0]<z0);c.RA=0x800C622C;
    constexpr u32 outputs=0x1fcu|(1u<<15)|(1u<<16)|(1u<<20)|(1u<<25)|(1u<<30)|(1u<<31);
    projection_tags::regs.general&=~outputs;
    return int(c.V0);
}
// Interpolate the three signed positions, two texture coordinates and three
// colour channels of a Draw_SVertex with the guest's distinct rounding rules.
bool interpolate_road_vertex(Cpu& c,Memory& m){
    if((c.A0|c.A1|c.A2)&3)return false;
    auto* dest=m.mapped_span(c.A0,15,true);
    const auto* a=m.mapped_span(c.A1,15,false);
    const auto* b=m.mapped_span(c.A2,15,false);
    if(!a||!b||!dest)return false;
    for(unsigned off:{0u,4u})if(projection_tags::word(c.A0+off)||
           projection_tags::word(c.A1+off)||projection_tags::word(c.A2+off))return false;
    for(unsigned off=0;off<6;off+=2){
        int16_t u,v;std::memcpy(&u,a+off,2);std::memcpy(&v,b+off,2);
        int16_t mean=int16_t((int(u)+int(v)+1)>>1);std::memcpy(dest+off,&mean,2);
    }
    for(unsigned off:{6u,7u})dest[off]=u8((a[off]+b[off]+1)>>1);
    // Byte loads and stores explicitly invalidate register/word precision.
    projection_tags::word(c.A0+12)=0;
    for(unsigned off=12;off<=14;++off){
        c.V1=b[off];c.V0=(u32(a[off])+c.V1)>>1;dest[off]=u8(c.V0);
    }
    projection_tags::regs.general&=~0xcu;
    return true;
}
// The game constructs AB, BC, CD, DA and AC in consecutive Draw_SVertex
// records. Work directly in those records and retain the guest GTE FIFO,
// its flags, the stack outputs and the projected-coordinate metadata.
bool project_road_cell(Cpu& c,Memory& m){
    const u32 first=c.S3;
    if(c.A0!=first||c.S5!=first+16||c.S7!=first+32||c.S6!=first+48||c.A3!=first+64||
       c.A1!=c.S1||((first|c.SP)&3))return false;
    constexpr u32 required=(1u<<4)|(1u<<5)|(1u<<6)|(1u<<7)|(1u<<17)|(1u<<19)|
        (1u<<21)|(1u<<22)|(1u<<23)|(1u<<29)|(1u<<30);
    if(projection_tags::regs.general&required)return false;
    auto* frame=m.mapped_span(c.SP+0x20,0x70,true);
    auto* output=m.mapped_span(first,80,true);
    if(!frame||!output||projection_tags::word(c.SP+0x48)||projection_tags::word(c.SP+0x84)||
       projection_tags::word(c.SP+0x8c))return false;
    auto word=[](const u8* p){u32 n;std::memcpy(&n,p,4);return n;};
    if(word(frame+0x28)!=c.A3||word(frame+0x64)!=c.A2)return false;
    const u32 source[]={c.S1,c.A2,c.FP,word(frame+0x6c)};
    const u8* input[4];
    auto overlap=[](const u8* a,unsigned n,const u8* b,unsigned size){
        return uintptr_t(a)<uintptr_t(b)+size&&uintptr_t(b)<uintptr_t(a)+n;
    };
    if(overlap(frame,0x70,output,80))return false;
    for(unsigned i=0;i<4;++i){
        input[i]=m.mapped_span(source[i],16,false);
        if(!input[i]||(source[i]&3)||overlap(input[i],16,output,80)||overlap(input[i],16,frame,0x70)||
           !projection_tags::scalar_words<2>(source[i]))return false;
    }
    for(unsigned i=0;i<5;++i)if(!projection_tags::scalar_words<2>(first+16*i))return false;
    constexpr unsigned edges[5][2]={{0,1},{1,2},{2,3},{3,0},{0,2}};
    for(unsigned i=0;i<5;++i){
        const unsigned a=edges[i][0],b=edges[i][1];
        const u8 *left=input[a],*right=input[b];auto* out=output+16*i;
        u32 addr=first+16*i;
        TrackGeometry_Midpoint(addr,source[a],source[b]);
        for(unsigned off=0;off<6;off+=2){
            int16_t x,y;std::memcpy(&x,left+off,2);std::memcpy(&y,right+off,2);
            int16_t avg=int16_t((int(x)+int(y)+1)>>1);std::memcpy(out+off,&avg,2);
        }
        for(unsigned off:{6u,7u})out[off]=u8((left[off]+right[off]+1)>>1);
        for(unsigned off=12;off<15;++off)out[off]=u8((left[off]+right[off])>>1);
        const u32 xy=word(out),zuv=word(out+4);
        Gte_Write(0,xy);projection_tags::clear_coprocessor(0,xy);
        Gte_Write(1,zuv);projection_tags::clear_coprocessor(1,zuv);
        geometry::project_subdivision_midpoint();
        c.T4=Gte_ReadControl(31);
        std::memcpy(frame+4*i,&c.T4,4);projection_tags::word(c.SP+0x20+4*i)=0;
        out[15]=u8(c.T4>>31);projection_tags::word(addr+12)=0;
        if(i<4){
            u32 projected=Gte_Read(14);std::memcpy(out+8,&projected,4);
            if(projection_tags::coprocessor_precise(14))PgxpCpu_Swc2(14,addr+8,projected);
            else projection_tags::word(addr+8)=0;
        }
    }
    c.V0=1;c.V1=input[2][14];c.A0=c.T9=c.A3;c.A1=c.S1;c.A2=c.FP;c.RA=0x800C63D4;
    projection_tags::regs.general&=~((1u<<2)|(1u<<3)|(1u<<4)|(1u<<5)|(1u<<6)|(1u<<12)|(1u<<25)|(1u<<31));
    if(int32_t(c.T4)>=0){c.T7=c.T9;projection_tags::regs.set(15,false);}
    return true;
}
// Emit the original subdivided road facet from its per-vertex records. The
// owning packet retains its ordering link, unused UV bytes and projected XY.
bool emit_road_face(Cpu& c,Memory& m,bool quad){
#if defined(NFS4_PROJECTED_PRECISION) && defined(NFS4_DRAW_PACKET_VERIFY)
    const DrawPacketAudit audit(c);
    void RoadFace3Reference(Cpu&,Memory&);
    void RoadFace4Reference(Cpu&,Memory&);
#endif
    const unsigned count=quad?4:3,bytes=4+12*count;
    const auto* args=m.mapped_span(c.SP+16,quad?8:4,false);
    auto* packet=
#ifdef NFS4_PROJECTED_PRECISION
        native_polygons_enabled()?m.native_geometry_destination(c.A0,bytes):
#endif
        m.mapped_span(c.A0,bytes,true);
    if(!args||!packet||((c.SP|c.A0)&3)||projection_tags::word(c.SP+16)||
       (quad&&projection_tags::word(c.SP+20)))return false;
    auto read32=[](const u8* p){u32 v;std::memcpy(&v,p,4);return v;};
    auto read16=[](const u8* p){u16 v;std::memcpy(&v,p,2);return v;};
    auto overlaps=[&](const u8* p,unsigned n){
        auto a=reinterpret_cast<uintptr_t>(packet),b=reinterpret_cast<uintptr_t>(p);
        return a<b+n&&b<a+bytes;
    };
    const u32 fourth=read32(args),state=quad?read32(args+4):fourth;
    const auto* material=m.mapped_span(state+0x117,0x15,false);
    if(!material||overlaps(material,0x15)||projection_tags::word(state+0x11e)||
       projection_tags::word(state+0x12a)||(state&1))return false;
    const u32 address[4]={c.A1,c.A2,c.A3,fourth};
    const u8* vertex[4]{};
    const PgxpValue* position[4]{};
    static constexpr unsigned swap_quad[]={0,1,3,2};
    for(unsigned i=0;i<count;++i){
        const u32 a=address[i];
        vertex[i]=m.mapped_span(a,16,false);
        if(!vertex[i]||(a&3)||overlaps(vertex[i],16)||projection_tags::word(a+4)||
           projection_tags::word(a+12)||projection_tags::word(c.A0+12+12*i))return false;
        if(projection_tags::word(a+8)){
            position[i]=PgxpMemory::projected_vertex(a+8,read32(vertex[i]+8));
            if(!position[i])return false;
        }
    }
    bool queued=false,native=false;
#ifdef NFS4_PROJECTED_PRECISION
    if(native_polygons_enabled()||draw_packet_worker_active()){
        DrawPacket input;
        input.count=u8(count);
        input.command=material[0];
        input.clut=read16(material+7);
        input.page=read16(material+0x13);
        for(unsigned i=0;i<count;++i){
            const auto* src=vertex[i];
            input.vertex[quad?swap_quad[i]:i]={read32(src+8),read32(src+12),read16(src+6)};
        }
        native=queue_native_polygon(m,c.A0,packet,input);
        queued=native||queue_draw_packet(m,c.A0,input);
    }
#endif
    // A rejected deferred write has to restore untouched UV halves before
    // the normal per-field stores below.
#ifdef NFS4_PROJECTED_PRECISION
    if(native_polygons_enabled()&&!queued)packet=m.mapped_span(c.A0,bytes,true);
    if(!packet)return false;
#endif
    if(!queued)packet[3]=u8(count*3);
    projection_tags::word(c.A0)=0;
    for(unsigned i=0;i<count;++i){
        const unsigned slot=quad?swap_quad[i]:i,offset=4+slot*12;
        const auto* src=vertex[i];
        if(!queued){
            std::memcpy(packet+offset,src+12,4);
            std::memcpy(packet+offset+4,src+8,4);
            std::memcpy(packet+offset+8,src+6,2);
        }
        projection_tags::word(c.A0+offset)=0;
        const u32 dest=c.A0+offset+4,xy=read32(src+8);
        if(position[i])PgxpMemory::Store(dest,*position[i],xy);
        else projection_tags::word(dest)=0;
        // V0/V1 are immediately overwritten by the material loads. T0/T1
        // survive the function, including their subpixel provenance.
        if(i>=2){
            (i==2?c.T0:c.T1)=xy;
            unsigned reg=8+i-2;
            if(projection_tags::regs.set(reg,position[i]!=nullptr))PgxpCpu_Lw(reg,address[i]+8,xy);
        }
    }
    c.V0=material[0];c.V1=read16(material+0x13);c.A1=read16(material+7);
    if(!queued){
        packet[7]=u8(c.V0);
        std::memcpy(packet+0x1a,material+0x13,2);
        std::memcpy(packet+0xe,material+7,2);
    }
    u32 scalar=(1u<<2)|(1u<<3)|(1u<<5);
    if(quad){
        c.A2=read16(vertex[3]+6);c.T2=fourth;c.T3=state;
        scalar|=(1u<<6)|(1u<<10)|(1u<<11);
    }else{c.T1=state;scalar|=1u<<9;}
    projection_tags::regs.general&=~scalar;
#if defined(NFS4_PROJECTED_PRECISION) && defined(NFS4_DRAW_PACKET_VERIFY)
    if(queued&&!native)audit.verify(c,m,c.A0,bytes,quad?RoadFace4Reference:RoadFace3Reference);
#endif
    return true;
}

#ifdef NFS4_PROJECTED_PRECISION
bool defer_car_texture(Cpu& c,Memory& m,u32 packet,u32 record,bool second){
    if((!native_geometry_enabled&&!draw_packet_worker_active())||(record&1))return false;
    constexpr u32 cache=0x1f800000u;
    auto* destination=native_geometry_enabled?m.native_geometry_destination(packet,32):m.mapped_span(packet,32,true);
    const auto* face=m.mapped_span(record,12,false);
    if(!destination||!face||projection_tags::word(cache+0x60)||projection_tags::word(cache+0x8c))return false;
    const auto material=m.ReadU32(cache+0x60)+16u*face[2];
    const auto* texture=m.mapped_span(material,16,false);
    if(!texture)return false;
    const auto aliases=[&](const u8* data,unsigned size){
        const auto a=reinterpret_cast<uintptr_t>(data),b=reinterpret_cast<uintptr_t>(destination);
        return a<b+32&&b<a+size;
    };
    if(aliases(face,12)||aliases(texture,16))return false;
    // Palette and UV halfwords must be ordinary integer inputs. The original
    // stores combine them with the other half of each packet word.
    for(unsigned i=0;i<12;i+=2)if(projection_tags::word(record+i))return false;
    for(unsigned i:{2u,6u,14u})if(projection_tags::word(material+i))return false;
    for(unsigned i:{12u,20u,28u})if(projection_tags::word(packet+i))return false;
    auto half=[](const u8* data){u16 value;std::memcpy(&value,data,2);return value;};
    // The first face loop also handles number plates. Its special depth bias
    // needs the original path until the material is known to be ordinary.
    if(!second&&(half(texture+14)&0x7f))return false;
    const bool adjusted=second&&!(face[0]&1);
    const u32 u=adjusted?m.ReadU8(cache+0x3ee):0,v=adjusted?m.ReadU8(cache+0x3ef):0;
    u32 xy[3];
    if(!read_fifo_triangle(xy))return false;
    DrawPacket input;
    input.flat=true;
    input.command=u8(second?(face[0]&1?0x26:0x24):c.T3);
    input.clut=half(texture+2);
    input.page=half(texture+6);
    const auto colour=m.ReadU32(cache+0x8c);
    u32 values[3];
    for(unsigned i=0;i<3;++i){
        const auto* uv=face+6+2*i;
        values[i]=adjusted?uv[1]+v:half(uv);
        const u16 packed=adjusted?u16(u8(uv[0]+u)|(u16(u8(values[i]))<<8)):u16(values[i]);
        input.vertex[i]={xy[i],colour,packed};
    }
    if(!queue_native_polygon(m,packet,destination,input)&&!queue_draw_packet(m,packet,input))return false;
    tag_fifo_triangle(packet+8,8);
    for(unsigned i:{4u,12u,20u,28u})projection_tags::word(packet+i)=0;
    c.V0=values[0];c.V1=values[1];c.A0=values[2];
    u32 scalar=0x1cu;
    if(adjusted){
        c.A1=u;c.A2=v;
        scalar|=0x60u;
    }
    projection_tags::regs.general&=~scalar;
    return true;
}
#endif

void TrackGeometry_PrepareFace(Cpu& c,Memory& m,bool quad){
    if(!Pgxp_MemoryTracking)return;
    const u32 address[]={c.A1,c.A2,c.A3,quad?m.ReadU32(c.SP+16):0};
    const unsigned count=quad?4:3;
    const u32 command=(c.A0+4)&0x1fffff;
    auto& packet=packet_slot(command);
    packet.serial=0;
    bool eligible=weighted_draw;
    for(unsigned i=0;i<count;++i){
        auto* corner=store_corner(m,address[i]);
        if(!eligible)continue;
        if(!corner||!corner->projected||corner->grid>=81){eligible=false;continue;}
        const unsigned slot=quad&&i>=2?5-i:i;
        packet.grid[slot]=static_cast<u8>(corner->grid);
        packet.screen[slot]=corner->screen;
    }
    if(eligible){packet.address=command;packet.serial=road_serial;packet.count=count;}
}
const RoadBasis* road_mesh_lookup(u32 command,const Vertex* v,unsigned count,int ox,int oy,std::array<u8,4>& grid){
    command&=0x1fffff;
    const auto& p=packet_slot(command);
    if(!p.serial||p.address!=command||p.count!=count)return nullptr;
    const auto& basis=road_bases[p.serial%road_bases.size()];
    if(basis.serial!=p.serial)return nullptr;
    // Ordering tables and packet addresses are recycled. Also validate the
    // actual geometry taken by the rasterizer before substituting a basis.
    for(unsigned i=0;i<count;++i){
        const auto& xyz=p.screen[i];
        if(v[i].x!=xyz.X+ox||v[i].y!=xyz.Y+oy||v[i].q!=1.f/xyz.Z||
           v[i].inv_depth!=1.f/(xyz.Z*basis.scale)||v[i].owner||v[i].decal)return nullptr;
    }
    grid=p.grid;return &basis;
}
void capture_direct_road(u32 packet){
    const u32 command=(packet+4)&0x1fffff;
    auto& out=direct_slot(command);
    out.command=0;
    if(!Pgxp_MemoryTracking||!command||!(scale>0)||bias!=0)return;
    const float h=float(Gte_ReadControl(26)&65535);
    // Preserve the GTE near-plane and IR clamps on the original vertex path.
    constexpr unsigned order[]={0,1,3,2};
    for(unsigned i=0;i<4;++i){
        const auto& p=corners[order[i]];
        if(!(p.Z>h*.5f+2&&std::abs(p.X)<32767&&std::abs(p.Y)<32767))return;
        out.points[i]={p.X,p.Y,p.Z};
    }
    out.view={scale,h,int32_t(Gte_ReadControl(24))/65536.f,int32_t(Gte_ReadControl(25))/65536.f};
    out.command=command;
}
const RoadProjection* direct_road_lookup(u32 command,const Vertex* v,int ox,int oy,
                                        std::array<u8,4>& grid,RoadBasis::Point (&camera)[4]){
    command&=0x1fffff;
    const auto& packet=direct_slot(command);
    if(!command||packet.command!=command)return nullptr;
    const auto& view=packet.view;
    for(unsigned i=0;i<4;++i){
        const auto& p=packet.points[i];const auto& vertex=v[i];
        // Validate the actual GPU packet even when the guest reuses the same address.
        // Test in homogeneous coordinates to avoid another perspective divide.
        const float dx=(vertex.x-ox-view.center_x)*p.z-view.projection*p.x;
        const float dy=(vertex.y-oy-view.center_y)*p.z-view.projection*p.y;
        if(!(std::abs(dx)<=.00025f*p.z&&std::abs(dy)<=.00025f*p.z&&
             std::abs(vertex.q*p.z-1.f)<=1.e-7f&&vertex.inv_depth==vertex.q/view.scale)||
             vertex.owner||vertex.decal)return nullptr;
    }
    std::copy_n(packet.points,4,camera);grid={0,8,72,80};return &view;
}
#ifdef NFS4_PROJECTED_PRECISION
void store_ground_projection(unsigned reg,u32 address,u32 packed){
    if(!Pgxp_MemoryTracking)return;
    auto projected=PgxpGte::screen(reg-12);
    if(projected.Value!=packed||!(projected.Z>0)){
        projection_tags::word(address)=0;
        return;
    }
    projected.WorldDepthScale=1.f;
    projected.WorldDepthBias=std::min(16.f,.04f*projected.Z);
    projected.SurfaceDecal=true;
    projected.DepthOwner=0;
    PgxpMemory::Store(address,projected,packed);
}
#endif
void TrackGeometry_LicensePlate(Memory& m,u32 packet){
    if(!Pgxp_MemoryTracking)return;
    for(unsigned i=8;i<=24;i+=8){
        u32 a=packet+i,w=m.ReadU32(a);PgxpValue v{};
        if(PgxpMemory::TryProjected(a,w,v)){v.WorldDepthBias=6;PgxpMemory::Store(a,v,w);}
    }
}
void CarMaterials_BackHeadlamps(Memory& m,u32 shape,u32 car){
    if(m.ReadU16(car+0x8bc)!=15 || m.ReadU32(shape)!=0x50504853)return;
    u32 size=m.ReadU32(shape+4),n=m.ReadU32(shape+8);
    if(size<32||n>(size-16)/8)return;
    for(unsigned i=0;i<n;++i){
        u32 entry=shape+16+i*8,name=m.ReadU32(entry),offset=m.ReadU32(entry+4);
        if((name!=0x664f746c && name!=0x6e4f746c)||offset>size-32)continue;
        u32 block=m.ReadU32(shape+offset),next=block>>8;
        if((block&255)!=0x40||next<16||next>size-offset-32)continue;
        u32 pal=shape+offset+next;
        if(m.ReadU8(pal)==0x23 && m.ReadU16(pal+4)==16 && !m.ReadU16(pal+16))m.WriteU16(pal+16,0x0842);
    }
}
}
