#include "game.hpp"
#include "../shared/graphics/effect_rules.hpp"
#include "race_scene.hpp"
#ifdef NFS4_DIRECT_DRAWS
#include "direct_commands.hpp"
#include "texture_decode.hpp"
#include "frontend_profile.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "projection.hpp"
#include "projected_state.hpp"
#include <cstring>
namespace nfs4vita { extern bool Pgxp_Culling; namespace geometry { int TransformSerial(); } }
#endif

namespace nfs4vita::direct {
static u32 owner=0;
static bool preview=false;
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
static bool collecting=false;
#endif
static Draw modes[2][2];
Vertex projected(int reg,u32 color,u16 uv){
    const auto xy=Gte_Read(reg);
    auto v=packed(xy,color,uv);
    const auto& p=PgxpGte::screen(reg-12);
    if(p.Value==xy&&p.Z>0&&std::isfinite(p.Z)){
        v.x=p.X;v.y=p.Y;v.q=1.f/p.Z;
    }
    return v;
}
Vertex projected(Memory& m,u32 address,u32 color,u16 uv){
    const auto xy=m.ReadU32(address);
    auto v=packed(xy,color,uv);
    PgxpValue p;
    if(PgxpMemory::TryProjected(address,xy,p)){
        v.x=p.X;v.y=p.Y;v.q=1.f/p.Z;
    }
    return v;
}
void Render(Cpu& c,Memory& m){
#ifdef __vita__
    front_profile::Timer timing(front_profile::model_us);
#endif
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    collecting=begin_materials();
#endif
    preview=true;
    for(auto& pair:modes)for(auto& mode:pair)mode=page(0);
    nfs4_R3DCar_InsertCarFacetMenuII__FP8Car_tObji(c,m);
    preview=false;
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    if(collecting)finish_materials();
    collecting=false;
#endif
}
void RenderRacePart(Cpu& c,Memory& m,u32 car){
    owner=car;
    nfs4_DrawC_PrimMenu__FP10matrixtdefP8coorddefP16Transformer_zObjP20Transformer_zOverlayiP13Draw_CarCache(c,m);
    owner=0;
}
void KeepMaterialState(Cpu& c,Memory& m){
    auto d=page((c.A3&0x9ff)|(c.A2?0x200:0));
    if(u32 w=m.ReadU32(c.SP+16)){
        d.kind=Kind::Window;
        auto& s=d.state;
        s.um=(-m.ReadU16(w+4))&248;s.vm=(-m.ReadU16(w+6))&248;
        s.uo=m.ReadU8(w)&s.um;s.vo=m.ReadU8(w+2)&s.vm;
    }
    modes[!preview&&(c.RA==0x800c0758||c.RA==0x800c0780)][c.A0!=c.S3+0x48]=d;
}
void SubmitGroup(Cpu& c,Memory& m){
    merge_group(m.ReadU32(c.T1+0x38),m.ReadU32(c.T1)+4*c.A0);
}
struct MenuPoint {float x,y,q;int sz;};
struct MenuTriangle {const MenuPoint *p[3];u32 depth;};
template<bool Menu> static bool draw_model_face(Cpu& c,Memory& m,const MenuTriangle* triangle=nullptr){
    const u32 cache=c.S1,face=c.T0,flags=c.T3;
    const auto group=m.ReadU32(cache+0x38),depth=triangle?triangle->depth:m.ReadU32(cache+0x3c);
    // The reflection and paint use the same projected positions. Read the
    // three scratchpad records once, preserving their subpixel coordinates.
    PreviewFace* batch=nullptr;
    if constexpr(Menu){
        batch=&preview_face(group,depth,c.S4&1);
        for(int i=0;i<3;++i){
            if(triangle){
                const auto& p=*triangle->p[i];
                batch->points[i]={p.x,p.y,p.q};
            }else{
                const auto p=projected(m,cache+0xc4+4*i,0,0);
                batch->points[i]={p.x,p.y,p.q};
            }
        }
    }
    auto emit=[&](const Draw& d){car_face(m,group,depth,d);};
    auto vertex=[&](int i,u32 color,int u,int v,float bias){
        const u16 uv=u8(u)|(u8(v)<<8);
        auto p=projected(12+i,color,uv);
        if(p.q!=1)p.inv_depth=1.f/std::max(1.f,0.25f/p.q-bias);
        p.owner=owner;return p;
    };
    if(c.S4&1){
        const auto tint=m.ReadU32(cache+UiRules::ReflectionTintOffset(flags));
        for(int second=Menu?0:1;second>=0;--second){
            const u32 tex=cache+(second?0x74:0x64);
            if(!Menu&&!m.ReadU32(tex))continue;
            Draw d;
            if constexpr(Menu){
                auto mode=[](const Draw& draw){
                    const auto& s=draw.state;
                    return PreviewFace::Mode{u16(s.page),u8(s.um),u8(s.vm),u8(s.uo),u8(s.vo),draw.kind==Kind::Window};
                };
                batch->setup=mode(modes[0][0]);batch->restore=mode(modes[0][1]);
                batch->glint={tint,m.ReadU16(tex+2),m.ReadU16(tex+6),{}};
            }else{
                d.count=3;d.state.semi=true;texture(d,m,tex);
            }
            u32 normal[]={c.T2,c.T1,c.A2};
            const int start_u=m.ReadU8(tex)+64,start_v=m.ReadU8(tex+1);
            for(int i=0;i<3;++i){
                int u=start_u,v=start_v;
                if(second){
                    u32 a=m.ReadU32(c.S3+20)+6*m.ReadU8(face+3+i);
                    u=SurfaceRules::SecondaryU(m.ReadU8(tex),int16_t(m.ReadU16(a+2)));
                    v=SurfaceRules::SecondaryV(v,m.ReadU8(cache+0x84),int16_t(m.ReadU16(a+4)));
                }else{
                    if constexpr(Menu){
                        u=UiRules::PreviewUV(u,m.ReadU8(normal[i]+0xd6));
                        v=UiRules::PreviewUV(v,m.ReadU8(normal[i]+0xd7));
                    }else{
                        u=SurfaceRules::PrimaryU(u,u&128,int8_t(m.ReadU8(normal[i]+0xd6)));
                        v=SurfaceRules::PrimaryV(v,m.ReadU8(normal[i]+0xd7));
                    }
                }
                if constexpr(Menu){
                    batch->glint.uv[2*i]=u8(u);batch->glint.uv[2*i+1]=u8(v);
                }else d.v[i]=vertex(i,tint,u,v,.25f);
            }
            if constexpr(!Menu){
                emit(modes[second][1]);emit(d);emit(modes[second][0]);
            }
        }
    }
    u32 index=m.ReadU8(face+2),variant=UiRules::PreviewVariant(c.A1);
    if constexpr(!Menu)variant=car_has_overlays(c.S4)&&c.S5?
        car_material_variant(m.ReadU16(0x801207f8+2*index),m.ReadU16(face)):0;
    const bool shift=SurfaceRules::UseSkin(Menu?(c.S4&2)!=0:car_has_skin_shift(c.S4),flags);
    int u=0,v=0;
    if(variant){
        u32 a=c.S5+SurfaceRules::OverlayOffset(index,variant);
        index+=int16_t(m.ReadU16(a));u=m.ReadU8(a+2);v=m.ReadU8(a+3);
    }else if(shift){
        u=m.ReadU8(cache+0x3ee);v=m.ReadU8(cache+0x3ef);
    }
    u32 tex=m.ReadU32(cache+0x60)+index*16,color=m.ReadU32(cache+0x8c);
    if constexpr(Menu){
        batch->paint={color,m.ReadU16(tex+2),m.ReadU16(tex+6),{}};
        batch->semi=flags&1;
        for(int i=0;i<3;++i){
            batch->paint.uv[2*i]=u8(u+m.ReadU8(face+6+2*i));
            batch->paint.uv[2*i+1]=u8(v+m.ReadU8(face+7+2*i));
        }
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
        if(collecting)collect_materials(*batch);
#endif
    }else{
        const u16 bits=m.ReadU16(tex+14);
        const bool plate=SurfaceRules::UsePlate(variant,shift,bits);
        if(plate){
            auto pos=cache+SurfaceRules::PlateOffset(bits);
            u=m.ReadU8(pos);v=m.ReadU8(pos+1);
        }
        Draw d;
        d.count=3;d.state.semi=flags&1;texture(d,m,tex);
        for(int i=0;i<3;++i)d.v[i]=vertex(i,color,u+m.ReadU8(face+6+2*i),v+m.ReadU8(face+7+2*i),plate?6.f:0.f);
        emit(d);
    }
    return true;
}

#ifdef NFS4_INDEPENDENT_SIM
#include "menu_faces.hpp"
#endif
bool TryDrawFace(Cpu& c,Memory& m){
    if(owner)return draw_model_face<false>(c,m);
    return preview&&draw_model_face<true>(c,m);
}

using nfs4::graphics::EffectRules;
void DrawDomePanel(Cpu& c,Memory& m){
    u32 sky=m.ReadU32(c.GP+0x1338),i=c.T1*4,ring=c.S1+i;
    bool tex=m.ReadU32(sky)==1,shade=EffectRules::ShadeSky(tex,tex?m.ReadU32(sky+4):0);
    u32 uv=tex?m.ReadU32(c.S3+4*m.ReadU8(c.T5)):0;
    u32 xy[]={ring+0x44,ring+0x48,ring,ring+4};
    u32 tint[]={c.T7+i,c.T7+i+4,c.T9+i,c.T8+i};
    Draw d;d.state.horizon=true;
    if(tex)texture(d,m,uv);
    for(int j=0;j<4;++j)d.v[j]=projected(m,xy[j],m.ReadU32(shade?tint[j]:sky+8),tex?m.ReadU16(uv+4*j):0);
    // Filtering must end on the same colour on both sides of a join.
    // Follow the ring, including mirrored UVs and palette changes. Do
    // this at command creation, before the game reuses its sky cache.
    if(tex && !(d.state.page&0x180u) && d.v[0].u!=d.v[1].u &&
       d.v[0].v==d.v[1].v && d.v[2].v==d.v[3].v && d.v[2].v>d.v[0].v){
        const unsigned column=c.T1%17;
        for(unsigned end=0;end<2;++end){
            const auto tile=m.ReadU8(c.T5-column+dome_neighbour(c.T1,end!=0));
            const u32 next=m.ReadU32(c.S3+4*tile);
            if(!next||!m.mapped_span(next,16,false))continue;
            const u32 side=next+4*(1-end);
            const unsigned u=m.ReadU8(side),v=m.ReadU8(side+9);
            if(m.ReadU8(side+8)!=u || int(v)-m.ReadU8(side+1)!=d.v[2].v-d.v[0].v)continue;
            auto& edge=d.v[end].u<d.v[1-end].u?d.state.horizon_left:d.state.horizon_right;
            edge=EffectRules::DomeEdge(d.state.page,d.state.clut,m.ReadU16(next+6),m.ReadU16(next+2),u,v);
        }
    }
    enqueue(m.ReadU32(c.S0)+4*m.ReadU32(0x8013ea98)-8,d);
}
void DrawHorizonPanel(Cpu& c,Memory& m){
    u32 ring=c.S2+c.S6,a=c.S2+c.FP,mid=c.SP+0x38;
    bool right=m.ReadU8(m.ReadU32(c.GP+0x1334)+c.S4+32)<8;
    u32 xy[4];
    for(int j=0;j<4;++j)xy[j]=EffectRules::HorizonPoint(j,right,ring,c.S3,mid);
    u32 tint[]={a,a+4,a-0x44,c.S2+0x80121ae8};
    Draw d;texture(d,m,c.S1);
    for(int i=0;i<4;++i)d.v[i]=projected(m,xy[i],m.ReadU32(tint[i]),m.ReadU16(c.S1+4*i));
    // The sixteen entries form a ring. The texture order can be mirrored
    // and is independent of the physical order of atlas pages.
    unsigned neighbour_rows[2]{};
    if(c.S4<16&&((d.state.page>>7)&3)==1&&d.v[0].v==d.v[1].v&&d.v[2].v==d.v[3].v&&
       d.v[0].u==d.v[2].u&&d.v[1].u==d.v[3].u&&d.v[0].u!=d.v[1].u){
        const u32 order=m.ReadU32(c.GP+0x1334)+32;
        for(unsigned end=0;end<2;++end){
            const bool next=right?end:!end;
            const unsigned n=EffectRules::HorizonNeighbour(c.S4,next);
            const auto direction=m.ReadU8(order+n);
            if(direction>=16)continue;
            const u32 other=m.ReadU32(0x80121aa4+4*n);
            if(!other||!m.mapped_span(other,16,false))continue;
            const unsigned side=EffectRules::HorizonSide(direction,next);
            const u32 page=m.ReadU16(other+6)&0x19fu;
            if(((page>>7)&3)!=1||m.ReadU16(other+2)!=d.state.clut)continue;
            const unsigned top=m.ReadU8(other+4*side+1);
            const auto edge=m.ReadU16(other+8+4*side);
            if((edge&255)!=m.ReadU8(other+4*side)||
               !EffectRules::HorizonJoin(d.v[0].v,d.v[2].v,top,edge>>8))continue;
            neighbour_rows[end]=(edge>>8)-top;
            auto& id=d.v[end].u<d.v[1-end].u?d.state.horizon_left:d.state.horizon_right;
            id=EffectRules::HorizonEdge(page,edge);
        }
    }
    // The strips have different crop heights. At a shared column the
    // clipped top must lie on the projected vertical through its own foot.
    // Interpolate reciprocal depth along the same line in screen space.
    const auto tops=std::array{projected(m,xy[2]-0x44,0,0),projected(m,xy[3]-0x44,0,0)};
    const unsigned fixed=right?0:1;
    float fraction=0.f;
    if((d.state.horizon_left||d.state.horizon_right)&&d.v[2].v==d.v[3].v&&
       tops[fixed].q!=1.f&&d.v[fixed].q!=1.f&&d.v[fixed+2].q!=1.f)
        fraction=horizon_fraction(d.v[fixed+2].y,tops[fixed].y,d.v[fixed].y,d.v[fixed+2].v-d.v[fixed].v);
    for(unsigned i=0;i<2;++i){
        const auto& foot=d.v[i+2];
        const auto& top=tops[i];
        auto& cut=d.v[i];
        if(top.q==1.f||foot.q==1.f||cut.q==1.f||std::abs(top.y-foot.y)<1.f)continue;
        const float t=fraction>0.f&&foot.q>0.f&&top.q>0.f?
            horizon_project(fraction,foot.q,top.q):(cut.y-foot.y)/(top.y-foot.y);
        const float q=foot.q+t*(top.q-foot.q);
        if(t<0.f||t>1.01f||!(q>0.f))continue;
        cut.x=foot.x+t*(top.x-foot.x);
        if(fraction>0.f)cut.y=foot.y+t*(top.y-foot.y);
        cut.q=q;
    }
    if(d.state.horizon_left||d.state.horizon_right){
        const float foot_x[]={d.v[2].x,d.v[3].x};
        for(unsigned i=0;i<2;++i){
            const float margin=horizon_margin(neighbour_rows[i],d.v[i+2].v-d.v[i].v,foot_x[i],foot_x[1-i]);
            d.v[i].x+=margin;
            d.v[i+2].x+=margin;
        }
    }
    queue(m,d,m.ReadU32(0x8013ea98)-2);
}
void DrawStar(Cpu& c,Memory& m){
    const auto color=m.ReadU32(m.ReadU32(c.GP+0x1328)+4*c.A2);
    // StoreSkyVertex retains the dome projection even though the visibility
    // test uses packed XY. Stars are screen-space and do not write depth.
    auto p=projected(m,c.SP+32,color);
    p.q=1;
    Draw d=polygon(p,p,p,p);
    d.v[0].light=LightShape::Star;
    d.v[1].x+=1;d.v[2].y+=1;d.v[3].x+=1;d.v[3].y+=1;
    queue(m,d,c.S3);
}
void SetSunBlend(Cpu& c,Memory& m){queue(m,page(0x120),c.S0);}
}
#endif
