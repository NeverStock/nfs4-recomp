#include "game.hpp"
#include "../shared/graphics/effect_rules.hpp"
#include "../shared/graphics/surface_rules.hpp"
#ifdef NFS4_DIRECT_DRAWS
#include "direct_commands.hpp"
#include "look_test.hpp"
#ifdef __vita__
#include "renderer.hpp"
#include <atomic>
#endif
#include "projected_cpu.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "projection.hpp"
#endif

namespace nfs4vita {
// Weather positions are signed integer vectors, not projected vertices.
// Keep the original reset function (including its RNG sequence) and let
// the translated tail execute the last iteration to restore live registers.
void advance_weather_particles(Cpu& c,Memory& m){
    if(c.S4<2||c.S4>4096||c.S0||c.S1!=c.S2+4)return;
    constexpr u32 bounds=0x801246f8;
    auto field=[&](int offset){return int16_t(m.ReadU16(bounds+offset));};
    const int width=field(0x20),lo_y=field(0x1a),hi_y=field(0x1c),
              lo_z=field(0x14),hi_z=field(0x16);
    const u32 tmp=c.SP+0x70;
    for(;c.S0+1<c.S4;++c.S0,c.S1+=8,c.S2+=8){
        Interrupts_Poll(c,m);
        const u32 drift=c.SP+0x88+8*(c.S0%12);
        auto axis=[&](unsigned i){
            return int16_t(m.ReadU16(c.S2+i)+m.ReadU16(c.SP+0x68+i)+m.ReadU16(drift+i));
        };
        const int x=axis(0),y=axis(2),z=axis(4);
        u32 xy=u16(x)|(u32(u16(y))<<16);
        u16 depth=u16(z);
        if(x < -width||x>width||y<lo_y||y>hi_y||z<lo_z||z>hi_z){
            m.WriteU32(tmp,xy);m.WriteU16(tmp+4,depth);
            PgxpCpu_InvalidateMem(tmp,xy);PgxpCpu_InvalidateMem(tmp+4,depth);
            c.A0=tmp;c.RA=0x800e3f70;
            PgxpCpu_Invalidate(4);PgxpCpu_Invalidate(31);
            nfs4_Weather_CheckAndResetParticles__FP7SVECTOR(c,m);
            xy=m.ReadU32(tmp);depth=m.ReadU16(tmp+4);
            if(u16(c.V0))m.WriteU8(c.S6+c.S0,0);
        }
        m.WriteU32(c.S2,xy);m.WriteU16(c.S1,depth);
        PgxpCpu_InvalidateMem(c.S2,xy);PgxpCpu_InvalidateMem(c.S1,depth);
    }
}
}

#ifdef __vita__
namespace nfs4vita {
static std::atomic<unsigned> spark_scene{};
bool recent_spark(unsigned scene){
    const auto last=spark_scene.load(std::memory_order_relaxed);
    return last&&last+1>=scene&&last<=scene+1;
}
}
#endif
namespace nfs4vita::direct {
using nfs4::graphics::SurfaceRules;
using nfs4::graphics::EffectRules;
namespace {
struct LampProjection { float x,y,rim,core; };
LampProjection active_lamp{};
void load(Memory& m,u32 address,int reg=0){
    for(int i=0;i<2;++i){
        auto a=address+i*4,word=m.ReadU32(a);
        Gte_Write(reg+i,word);PgxpCpu_Lwc2(reg+i,a,word);
    }
}
void project3(Memory& m,u32 a,u32 b,u32 c){
    load(m,a);load(m,b,2);load(m,c,4);Gte_Rtpt(12,false);
}
Vertex ground(int reg,u32 color,u16 uv,float scale=1.f){
    auto p=projected(reg,color,uv);
    if(p.q!=1){
        // DrawC_ShadowPrimClip multiplies the four corner coordinates
        // by four before subdividing. Restore track units for depth/slope.
        p.q/=scale;
        float z=1.f/p.q;
        p.inv_depth=1.f/std::max(1.f,z-SurfaceRules::GroundBias(z));p.decal=true;
    }
    return p;
}
Vertex light(Vertex p){
    if(active_lamp.rim>0)
        p.inv_depth=(p.r||p.g||p.b)?active_lamp.core:active_lamp.rim;
    return p;
}
Vertex lamp(Memory& m,u32 xy,u32 tint=0,u16 uv=0){
    // Lamp UVs are affine. Keep projected X/Y without computing a q
    // that would immediately be replaced by one.
    const auto word=m.ReadU32(xy);
    auto v=packed(word,tint,uv);
    PgxpValue p;
    if(PgxpMemory::TryProjected(xy,word,p)){v.x=p.X;v.y=p.Y;}
    return light(v);
}
Vertex light_center(Memory& m,u32 xy,u32 tint){
    auto p=lamp(m,xy,tint);
    if(active_lamp.rim>0){p.x=active_lamp.x;p.y=active_lamp.y;}
    return p;
}
Vertex corner(Cpu& c,Memory& m,u32 index){return lamp(m,c.SP+4*int16_t(m.ReadU16(index)));}
Draw window(u16 mode){auto d=page(mode);d.kind=Kind::Window;return d;}
u16 palette(Memory& m,unsigned clut,u32 cache,u32 tex,int z){
    if(clut!=65535)return u16(clut);
    return m.ReadU16(EffectRules::Palette(m.ReadU16(tex+10),z,
        int16_t(m.ReadU16(cache+0xdc)),int16_t(m.ReadU16(cache+0xde))));
}
void select_palette(Memory& m,Draw& d,u32 cache,u32 tex,int z){
    d.state.clut=palette(m,d.state.clut,cache,tex,z);
}
bool in_range(Memory& m,int z){return EffectRules::InRange(z,int(m.ReadU32(0x8013ea98)));}
void effect(Memory& m,u32 cache,Draw d,int bias){
    Gte_Avsz4();
    int z=EffectRules::ParticleLayer(int(Gte_Read(7)),bias);
    m.WriteU32(cache+20,z);
    // Souffle and additive effects are projected in track units (1/1024).
    // Their sorting bucket is not a replacement for per-vertex depth.
    for(unsigned i=0;i<d.count;++i)if(d.v[i].q!=1.f)d.v[i].inv_depth=d.v[i].q;
    if(in_range(m,z))queue(m,d,z,true);
}
Draw billboard(Memory& m,u32 uv,u32 tint,Vertex first){
    auto d=polygon(first,projected(12,tint,m.ReadU16(uv+4)),projected(14,tint,m.ReadU16(uv+8)),
                   projected(13,tint,m.ReadU16(uv+12)),true);
    texture(d,m,uv);return d;
}
}
bool DrawingSpikeBelt=false;
void BuildSpikeBelt(Cpu& c,Memory& m){
    u32 a=c.A0+0xfc,previous=m.ReadU32(a);
    m.WriteU32(a,0x8011f448);DrawingSpikeBelt=true;
    nfs4_func_800C7BC8(c,m);
    DrawingSpikeBelt=false;m.WriteU32(a,previous);
}
void SpikeBeltQuad(Cpu& c,Memory& m){
    u32 cache=c.S0,uv=c.S2,sp=c.SP;
    int z=m.ReadU32(cache+0x94);
    if(!z||!in_range(m,z))return;
    u32 colors=m.ReadU32(0x8013db0c);
    auto color=[&](int off){return m.ReadU32(colors+4*int16_t(m.ReadU16(sp+off)));};
    Gte_Write(8,m.ReadU32(sp+0x54));Gte_Write(6,color(0x2e));Gte_Dpcs(12,false);
    u32 last=Gte_Read(22);
    Gte_Write(20,color(0x1e));Gte_Write(21,color(0x26));Gte_Write(22,color(0x36));
    Gte_Write(6,color(0x36));Gte_Dpct(12,false);
    Draw d;texture(d,m,uv);
    int offsets[]={0x40,0x44,0x4c,0x48};
    for(int i=0;i<4;++i)d.v[i]=projected(m,sp+offsets[i],i==3?last:Gte_Read(20+i),m.ReadU16(uv+4*i));
    u16 flags=m.ReadU16(uv+14);
    d.state.semi=flags&2;d.state.raw=flags&1;d.after=true;
    select_palette(m,d,cache,uv,c.S3);
    enqueue(m.ReadU32(cache)+4*z,d);
}
void WeatherBlend(Memory& m){queue(m,window(0x20),0,true);}
void Rain(Cpu& c,Memory& m){
    load(m,c.A0);Gte_Rtps(12,false);
    u32 xy=Gte_Read(14);
    int x=int16_t(xy),y=int16_t(xy>>16);
    auto a=m.ReadU8(c.A2)?point(EffectRules::RainX(x,int16_t(m.ReadU16(c.A1))),
        EffectRules::RainY(y,int16_t(m.ReadU16(c.A1+2))),0):point(x,y,0);
    auto b=point(x,y,EffectRules::RainColor());
    if(EffectRules::DrawRain(b.x-a.x,b.y-a.y)){
        auto& d=effect_command(m,0);
        d.count=2;d.v[0]=a;d.v[1]=b;
    }
    m.WriteU32(c.A1,xy);m.WriteU8(c.A2,1);c.V0=xy;
}
void Snow(Cpu& c,Memory& m){
    // Build integer corners directly in the projection registers. All
    // four corners share Z. Arithmetic wraps independently in each lane.
    const u32 xy=m.ReadU32(c.A0),z=m.ReadU32(c.A0+4);
    const u32 right=(xy&0xffff0000u)|u16(xy+10);
    u32 uv=m.ReadU32(0x80113e34+(c.A0&4));
    auto& d=effect_command(m,0);
    texture(d,m,uv);
    // Weather_SetIdentMatrix flips Y. Under this transform all corners
    // have the same divisor and need only two projected X and two Y values.
    // The final flake still updates the projection FIFO and control flags.
    if(c.RA==0x800e4890&&c.S1+1<m.ReadU32(c.S3)&&
       Gte_ReadControl(0)==4096&&!Gte_ReadControl(1)&&Gte_ReadControl(2)==0xf000&&
       !Gte_ReadControl(3)&&Gte_ReadControl(4)==4096&&
       !(Gte_ReadControl(5)|Gte_ReadControl(6)|Gte_ReadControl(7))){
        const double h=u16(Gte_ReadControl(26));
        const double depth=std::max({1.e-6,double(int16_t(z)),h*.5});
        const double scale=std::min(131071./65536.,h/depth);
        auto project=[&](int reg,int a,int b){
            const double origin=int32_t(Gte_ReadControl(reg))/65536.;
            auto pixel=[&](int pos){
                return std::clamp(float(origin+std::min(pos,32767)*scale),-1024.f,1023.f);
            };
            return std::array<float,2>{pixel(a),pixel(b)};
        };
        const auto x=project(24,int16_t(xy),int16_t(right));
        const auto y=project(25,-int16_t(xy>>16),-int16_t((xy>>16)-10));
        const float q=1.f/float(depth);
        for(unsigned i=0;i<4;++i){
            auto& v=d.v[i];
            v=packed(0,EffectRules::SnowColor(),m.ReadU16(uv+4*i));
            v.x=x[i&1];v.y=y[i>>1];v.q=q;
        }
        c.V0=m.ReadU32(uv+12);
        return;
    }
    auto corner=[&](int reg,u32 p){
        Gte_Write(reg,p);PgxpCpu_Mtc2(reg,0,p);
        Gte_Write(reg+1,z);PgxpCpu_Mtc2(reg+1,0,z);
    };
    corner(0,xy);corner(2,right);corner(4,xy-(10u<<16));
    Gte_Rtpt(12,false);
    for(int i=0;i<3;++i)d.v[i]=projected(12+i,EffectRules::SnowColor(),m.ReadU16(uv+4*i));
    corner(0,right-(10u<<16));Gte_Rtps(12,false);
    d.v[3]=projected(14,EffectRules::SnowColor(),m.ReadU16(uv+12));
    c.V0=m.ReadU32(uv+12);
}
void RainSplash(Cpu& c,Memory& m){
    int x=int16_t(m.ReadU16(c.A0)),y=int16_t(m.ReadU16(c.A0+2)),size=EffectRules::SplashSize(x);
    int age=m.ReadU32(0x8011f368)-m.ReadU32(c.A0+4),spread=EffectRules::SplashSpread(age);
    auto uv=m.ReadU32(0x80113e3c);
    queue(m,textured(m,uv,x-spread,y,x+size+spread,y+size+3*spread,EffectRules::SplashColor(age)),0,true);
    c.V0=m.ReadU32(uv+12);
}
void LightningGlow(Cpu& c,Memory& m){
    int x=int16_t(m.ReadU16(c.A0)),y=int16_t(m.ReadU16(c.A0+2));
    auto uv=m.ReadU32(0x80113e4c+4*u8(c.A1));
    queue(m,textured(m,uv,x,y,x+16,y+16,EffectRules::Intensity(c.A2)),m.ReadU32(c.A3+0x94));
    c.V0=m.ReadU32(uv+12);
}
void SkyDither(Cpu& c,Memory& m){queue(m,page(c.A0?0x300:0x100),c.A1);c.V0=0;}
void TrackLight(Cpu& c,Memory& m,GameFunction build){
    // Project the same unrounded camera-relative vector as NativeLights.cs.
    // Truncation before rotation makes the bright core jump inside its rim.
    double x=0,y=0,depth=0;
    for(int i=0;i<3;++i){
        const double delta=int(m.ReadU32(c.A3+4*i)-m.ReadU32(c.A0+8+4*i));
        x+=delta*int(m.ReadU32(c.A0+0x44+12*i));
        y-=delta*int(m.ReadU32(c.A0+0x48+12*i));
        depth+=delta*int(m.ReadU32(c.A0+0x4c+12*i));
    }
    const auto previous=active_lamp;
    const float z=EffectRules::LampDepth(depth);
    const float lens=(Gte_ReadControl(26)&65535)/z;
    active_lamp={int(Gte_ReadControl(24))/65536.f+lens*float(x/(65536.*1024)),
                 int(Gte_ReadControl(25))/65536.f+lens*float(y/(65536.*1024)),
                 1.f/std::max(1.f,z-EffectRules::LampBias(z)),
                 1.f/std::max(1.f,z-std::min(.01f*z,8.f))};
    build(c,m);active_lamp=previous;
}
void FlareBlend(Memory& m){queue(m,page(0x120),0,true);}
void FlareMode(Memory& m,u16 mode,u32 z){queue(m,window(mode),z,EffectRules::AfterSky(horizon));}
void HaloMode(Cpu& c,Memory& m,bool restore){FlareMode(m,EffectRules::HaloPage(restore,c.S3),m.ReadU32(c.SP+0xc0));}
void FlareSpike(Cpu& c,Memory& m){
    auto& d=effect_command(m,c.T6);
    d.v[0]=corner(c,m,c.A2);d.v[1]=lamp(m,c.T5,m.ReadU32(c.GP+0x131c));
    d.v[2]=corner(c,m,c.A3);d.v[3]=corner(c,m,c.T0);
}
void FlareTriangle(Cpu& c,Memory& m){
    auto& d=effect_command(m,c.A3);
    d.count=3;d.v[0]=lamp(m,c.A2);d.v[1]=light_center(m,c.A0,m.ReadU32(c.GP+0x1318));d.v[2]=lamp(m,c.A1);
    c.V0=m.ReadU32(c.A1);
}
void FlareRay(Cpu& c,Memory& m){
    auto& d=effect_command(m,c.A2);
    d.count=2;d.v[0]=lamp(m,c.A0,m.ReadU32(c.GP+0x131c));d.v[1]=lamp(m,c.A1);
    d.v[0].light=LightShape::Ray;
    c.V0=m.ReadU32(c.A1);
}
void FlareFan(Cpu& c,Memory& m,u32 origin,u32 tint,u32 z){
    auto& d=effect_command(m,z,EffectRules::AfterSky(horizon));
    d.count=3;d.v[0]=corner(c,m,c.A2);d.v[1]=light_center(m,origin,tint);d.v[2]=corner(c,m,c.A3);
}
void FlareOctagonSpikes(Cpu& c,Memory& m){
    u32 z=c.T9/4,i=c.T3*2;
    auto& spike=effect_command(m,z,EffectRules::AfterSky(horizon));
    spike.v[0]=corner(c,m,c.T4);spike.v[1]=light_center(m,c.A0,c.S1);
    spike.v[2]=corner(c,m,c.T6);spike.v[3]=corner(c,m,c.T5);
    auto& fan=effect_command(m,z,EffectRules::AfterSky(horizon));
    fan.count=3;fan.v[0]=corner(c,m,0x80121100+i);fan.v[1]=light_center(m,c.A0,c.S2);
    fan.v[2]=corner(c,m,0x80121110+i);
}
void FlareBeam(Cpu& c,Memory& m){
    auto a=light_center(m,c.A0,m.ReadU32(c.GP+0x131c));
    a.light=LightShape::Ray;
    for(u32 v=0x80121158;v<0x80121198;v+=8){
        Interrupts_Poll(c,m);load(m,v);
#ifdef NFS4_INDEPENDENT_SIM
        geometry::project_lamp_vertex();
#else
        Gte_Rtps(12,false);
#endif
        auto& d=effect_command(m,c.A1,EffectRules::AfterSky(horizon));
        d.count=2;d.v[0]=a;d.v[1]=light(projected(14,0));
    }
    c.V0=0;
}
static void flare(Cpu& c,Memory& m,bool semi,bool ring,bool tex,bool after){
    u32 color=m.ReadU32(c.A1),uv=tex?m.ReadU32(0x80113e40+4*u8(c.A2)):0;
    Draw d;d.state.semi=semi;
    d.additive=semi;
    if(tex)texture(d,m,uv);
    for(int i=0;i<4;++i)d.v[i]=lamp(m,c.A0+4*i,ring?EffectRules::RingColor(color,i):color,tex?m.ReadU16(uv+i*4):0);
    queue(m,d,tex?c.A3:c.A2,after);c.V0=m.ReadU32((tex?uv:c.A0)+12);
}
void FlareQuad(Cpu& c,Memory& m){
    flare(c,m,true,false,true,EffectRules::FlareTextureAfterScene(horizon,c.A3));
}
void FlareSolidQuad(Cpu& c,Memory& m){flare(c,m,true,false,false,true);}
void FlareRingQuad(Cpu& c,Memory& m){flare(c,m,true,true,false,true);}
void FlareOpaqueQuad(Cpu& c,Memory& m){flare(c,m,false,false,false,EffectRules::AfterSky(horizon));}

void AdditiveEffect(Cpu& c,Memory& m){
    u32 cache=m.ReadU32(c.SP+16),uv=c.A0,p=c.A1;
    if(m.ReadU32(cache+4)>=m.ReadU32(cache+8))return;
    u32 tint=EffectRules::ParticleColor(c.A2,!(c.A2&2)&&m.ReadU32(0x801144f8));
    load(m,p);Gte_Rtps(12,false);
    auto a=projected(14,tint,m.ReadU16(uv));
    project3(m,p+8,p+16,p+24);
    auto d=billboard(m,uv,tint,a);
    d.state.page=EffectRules::BlendPage(d.state.page,EffectRules::ParticleBlend(c.A2));
    effect(m,cache,d,c.A3);
#ifdef __vita__
    if((c.A2&2)&&defect_capture_enabled()&&in_range(m,int(m.ReadU32(cache+20))))
        spark_scene.store(graphics_scene_number(),std::memory_order_relaxed);
#endif
}
void SouffleRibbon(Cpu& c,Memory& m,u32 third,u32 fourth,u32 color,int blend){
    u32 uv=m.ReadU32(0x80113e0c+4*(6-m.ReadU8(c.S2+3)));
    auto b=projected(14,color,m.ReadU16(uv+4));
    project3(m,c.S1,third,fourth);
    auto d=billboard(m,uv,color,projected(12,color,m.ReadU16(uv)));
    d.v[1]=b;d.state.page=EffectRules::BlendPage(d.state.page,blend);
    effect(m,c.S3,d,50);
}
void SouffleQuad(Cpu& c,Memory& m){
    u32 uv=m.ReadU32(0x8013e4f0),color=m.ReadU32(c.S2+64);
    auto a=projected(14,color,m.ReadU16(uv));
    project3(m,c.SP+48,c.SP+56,c.SP+64);
    auto d=billboard(m,uv,color,a);
    d.state.semi=color&0x2000000;d.state.raw=color&0x1000000;
    effect(m,c.S3,d,15);
}
Vertex CaptureSkidStart(){return ground(14,0,0,tyre_scale);}
static Draw decal(Memory& m,u32 uv,Vertex a,u32 start,u32 end,float scale=1.f){
    auto d=polygon(a,ground(12,start,m.ReadU16(uv+4),scale),
                   ground(14,end,m.ReadU16(uv+8),scale),ground(13,end,m.ReadU16(uv+12),scale),true);
    texture(d,m,uv);d.after=true;return d;
}
void prepared_tyre(Memory& m,u32 seg,u32 tint,int raw,const TyreSegment& segment){
    const u32 flags=m.ReadU32(seg+36);
    const u32 uv=m.ReadU32(0x8013e4c4+(flags&1)*4);
    const u32 start=flags?tint:m.ReadU32(seg+32);
    const u32 end=flags?tint:m.ReadU32(m.ReadU32(seg+40)+16);
    const u16 clut=palette(m,m.ReadU16(uv+2),0x1f800000u,uv,raw);
    queue_tyre(m,EffectRules::SkidLayer(raw),
               {{segment.first[0],segment.first[1],segment.second[0],segment.second[1]},
                {start,end},{m.ReadU16(uv),m.ReadU16(uv+4),m.ReadU16(uv+8),m.ReadU16(uv+12)},
                m.ReadU16(uv+6),clut});
}
bool Skidmark(Cpu& c,Memory& m,Vertex a,const TyreSegment& segment){
    u32 cache=c.S1,seg=c.T1;
    Gte_Avsz4();int raw=int(Gte_Read(7))>>5,z=EffectRules::SkidLayer(raw);
    m.WriteU32(cache+0x94,z);
    if(!z||!in_range(m,z))return false;
    if(segment.first){
        prepared_tyre(m,seg,c.S3,raw,segment);
        return true;
    }
    const u32 flags=m.ReadU32(seg+36);
    u32 uv=m.ReadU32(0x8013e4c4+(flags&1)*4);
    u32 start=flags?c.S3:m.ReadU32(seg+32),end=flags?c.S3:m.ReadU32(m.ReadU32(seg+40)+16);
    SetColor(a,start);a.u=m.ReadU8(uv);a.v=m.ReadU8(uv+1);
    auto d=decal(m,uv,a,start,end,tyre_scale);
    select_palette(m,d,cache,uv,raw);
    queue(m,d,z,true);return true;
}
// The contact quad follows the collision plane. At a crest the rendered
// road can be closer than the interpolated quad. Keep the correction
// local to contact shadows. Do not move UVs, the road, or skid marks.
static void contact_depth(Draw& d){
    for(auto& p:d.v)if(p.decal&&p.inv_depth>0.f){
        const float z=1.f/p.inv_depth;
        p.inv_depth=1.f/std::max(1.f,z-SurfaceRules::ContactBias(z));
    }
}
namespace {
// The four Draw_tVertex records are shared scratch, overwritten for each
// car. Retain their signed 16.16 coordinates only on the scene producer.
constexpr u32 shadow_base=0x80117ba0;
struct ShadowSource {
    u32 owner=0,count=0;
    int32_t xyz[4][3]{};
} shadow_source;

// ShadowPrimClip puts the corners and midpoints in the car cache at
// four times the normal scale. Its centre lies on the 0--3 diagonal.
bool shadow_pair(u32 off,unsigned& a,unsigned& b){
    switch(off){
    case 0xac:a=b=0;break;
    case 0xb4:a=b=1;break;
    case 0xbc:a=b=3;break;
    case 0x3d0:a=b=2;break;
    case 0x3d8:a=0;b=1;break;
    case 0x3e0:a=1;b=3;break;
    case 0x3e8:a=3;b=2;break;
    case 0x3f0:a=2;b=0;break;
    case 0x3f8:a=0;b=3;break;
    default:return false;
    }
    return true;
}

// Replace only the draw's projected values. Preserve the integer GTE
// FIFO, clipping decisions, UVs, depth layer and guest memory.
void refine_shadow(Memory& m,Draw& d,u32 owner,u32 cache,const u32 (&addresses)[4]){
    const auto& source=shadow_source;
    if(!owner||owner!=source.owner||source.count!=4)return;
    float points[4][3];
    for(unsigned i=0;i<4;++i){
        if(!d.v[i].decal)return;
        unsigned a=i,b=i;
        if(cache&&!shadow_pair(addresses[i]-cache,a,b))return;
        for(unsigned k=0;k<3;++k){
            const auto x=source.xyz[a][k],y=source.xyz[b][k];
            const int expected=cache?2*((x>>10)+(y>>10)):(x>>10);
            if(expected!=int16_t(m.ReadU16(addresses[i]+2*k)))return;
            points[i][k]=(float(x)+float(y))*(cache?1.f/512:1.f/2048);
        }
    }
    // Both shadow paths load their own GTE transform. Use its actual
    // signs, translation and lens, including mirrored and widescreen views.
    float r[10],t[3];
    for(int i=0;i<5;++i){
        const u32 pair=Gte_ReadControl(i);
        r[2*i]=int16_t(pair)/4096.f;r[2*i+1]=int16_t(pair>>16)/4096.f;
    }
    for(int i=0;i<3;++i)t[i]=float(int32_t(Gte_ReadControl(5+i)));
    const float h=u16(Gte_ReadControl(26));
    const float ox=int32_t(Gte_ReadControl(24))/65536.f,oy=int32_t(Gte_ReadControl(25))/65536.f;
    for(unsigned i=0;i<4;++i){
        auto& v=d.v[i];
        const auto& p=points[i];
        auto axis=[&](int k){return t[k]+p[0]*r[3*k]+p[1]*r[3*k+1]+p[2]*r[3*k+2];};
        const float w=std::max({1.e-6f,axis(2),h*.5f});
        const float factor=std::min(131071.f/65536.f,h/w);
        auto pixel=[&](int k,float origin){
            return std::clamp(origin+std::clamp(axis(k),-32768.f,32767.f)*factor,-1024.f,1023.f);
        };
        v.x=pixel(0,ox);v.y=pixel(1,oy);
        const float depth=w*SurfaceRules::ShadowScale(cache!=0);
        v.q=1.f/depth;
        v.inv_depth=1.f/std::max(1.f,depth-SurfaceRules::GroundBias(depth));
    }
    if(look_test::capture&&owner==m.ReadU32(0x80110d0c))look_test::screen.precise+=4;
}
}

void ShadowCorner(Cpu& c,Memory& m){
    auto& source=shadow_source;
    const unsigned i=c.S1;
    if(i==0)source.count=0;
    if(i>=4||c.S2!=shadow_base+8*i||i!=source.count){source.count=0;return;}
    const u32 owner=c.S3-0x1e8-12*i;
    if(!i)source.owner=owner;
    if(owner!=source.owner){source.count=0;return;}
    for(unsigned k=0;k<3;++k)
        source.xyz[i][k]=int32_t(m.ReadU32(c.SP+0x10+4*k)+m.ReadU32(c.S4+4*k));
    ++source.count;
}

// The race car draw keeps its Car_tObj in S3. ShadowPrim preserves it,
// but ShadowPrimClip saves S3 at SP+0x34 before reusing it for subdivision.
// DivideShadowPrim enters the direct path before allocating a stack frame.
static inline void capture_shadow(Cpu& c,Memory& m,const Draw& d,bool divided){
    if(!look_test::capture)return;
    const u32 owner=divided?m.ReadU32(c.SP+0x34):c.S3;
    if(!owner||owner!=m.ReadU32(0x80110d0c))return;
    for(const auto& p:d.v)look_test::shadow(p.x,p.y);
}
void CarShadow(Cpu& c,Memory& m){
    u32 uv=c.S2,tint=m.ReadU32(c.S0+0x8c);
    auto a=ground(14,tint,m.ReadU16(uv));
    project3(m,c.S1+8,c.S1+24,c.S1+16);
    auto d=decal(m,uv,a,tint,tint);
    if(c.S1==shadow_base)
        refine_shadow(m,d,c.S3,0,{c.S1,c.S1+8,c.S1+16,c.S1+24});
    contact_depth(d);
    Gte_Avsz4();int z=SurfaceRules::ShadowLayer(int(Gte_Read(7)),false);
    m.WriteU32(c.S0+0x3c,z);
    if(in_range(m,z)){
        capture_shadow(c,m,d,false);
        enqueue(m.ReadU32(c.S0)+4*z,d);
    }
}
void DividedShadow(Cpu& c,Memory& m){
    u32 cache=m.ReadU32(c.SP+36),color=m.ReadU32(cache+0x8c);
    if(m.ReadU32(cache+4)>=m.ReadU32(cache+8))return;
    auto uv=[&](int off){return m.ReadU16(m.ReadU32(c.SP+off));};
    load(m,c.A0);Gte_Rtps(12,false);
    constexpr float scale=SurfaceRules::ShadowScale(true);
    auto a=ground(14,color,uv(16),scale);
    project3(m,c.A1,c.A2,c.A3);
    auto d=polygon(a,ground(12,color,uv(20),scale),ground(14,color,uv(28),scale),ground(13,color,uv(24),scale),true);
    if(cache)refine_shadow(m,d,m.ReadU32(c.SP+0x34),cache,{c.A0,c.A1,c.A3,c.A2});
    contact_depth(d);
    int z=0;
    if(!m.ReadU32(0x8013e608)){
        Gte_Avsz4();z=SurfaceRules::ShadowLayer(int(Gte_Read(7)),true);
        if(!in_range(m,z))return;
    }
    m.WriteU32(cache+0x3c,z);
    if(int16_t(m.ReadU16(c.A0+4))<0&&int16_t(m.ReadU16(c.A1+4))<0&&
       int16_t(m.ReadU16(c.A2+4))<0&&int16_t(m.ReadU16(c.A3+4))<0)return;
    texture(d,m,m.ReadU32(c.SP+32));d.after=Display_RaceActive&&!Display_MenuModelFrame;
    capture_shadow(c,m,d,true);
    enqueue(m.ReadU32(cache)+4*z,d);
}
void ShowroomQuad(Cpu& c,Memory& m){
    u32 cache=c.S0,uv=c.S1,color=c.A3?m.ReadU32(c.T5+4*int8_t(m.ReadU8(c.T1))):0x300a00;
    auto a=projected(14,color,m.ReadU16(uv));
    project3(m,c.T7,c.T6,cache+0xbc);
    enqueue(m.ReadU32(cache)+4*m.ReadU32(cache+0x3c),billboard(m,uv,color,a));
}
void Spotlight(Cpu& c,Memory& m){
    auto d=triangle(projected(12,m.ReadU32(c.S2+0x8c)),projected(13,0),projected(14,0),true);
    enqueue(m.ReadU32(c.S2)+4*m.ReadU32(c.S2+0x3c),d);
}
void SpotlightMode(Cpu& c,Memory& m,bool dither){
    m.WriteU32(c.S2+0x3c,0);enqueue(m.ReadU32(c.S2),page(dither?0x320:0x120));
}
void StampImage(Cpu& c,Memory& m){
    auto mode=m.ReadU32(c.GP+0xe70),buffer=m.ReadU32(0x8013ea9c);
    int x=(mode&4)?int(c.A0):0,base=((mode&2)?buffer:1-buffer)?0x110:0x115;
    for(int i=0;i<5;++i,x+=64){
        Interrupts_Poll(c,m);
        auto d=rectangle(x,0,x+64,240,0x808080,true);
        for(int j=0;j<4;++j){d.v[j].u=(j&1)*64;d.v[j].v=(j&2)*120;}
        texture(d,0,base+i);queue(m,d,c.A1,true);
    }
    c.V0=0;
}
void DepthOfFieldBlend(Cpu& c,Memory& m){
    u32 z=m.ReadU32(c.GP+0xe68);
    queue(m,rectangle(0,0,320,240,0,true),z,true);
    Draw d;d.kind=Kind::Mask;d.state.set=true;
    queue(m,d,z,true);queue(m,window(0x130),z,true);
}
}

namespace nfs4vita {
// Four sides share one centre and four projected corners. Keep the same
// winding, draw order, depth and scratch writes as the original fan.
bool draw_quad_flare(Cpu& c,Memory& m){
    const u32 frame=c.SP-56;
    auto& regs=projection_tags::regs;
    if((regs.general&0xa01f0030u)||(frame&3u)||!m.mapped_span(c.A0,4,false))return false;
    const u32 off=frame&0x1fffffu;
    auto aliases=[&](u32 a,unsigned n){a&=0x1fffffu;return a<off+56&&off<a+n;};
    if(aliases(c.A0,4)||aliases(c.GP+0x1318,4)||aliases(0x80121238,32))return false;
    auto* stack=m.mapped_span(frame+32,24,true);
    if(!stack||!m.mapped_span(frame+16,12,true))return false;
    const u32 saved[]={c.S0,c.S1,c.S2,c.S3,c.S4,c.RA};
    std::memcpy(stack,saved,sizeof(saved));
    std::memset(&projection_tags::word(frame+32),0,6);
    auto corner=[&](unsigned i,unsigned slot){
        direct::load(m,0x80121238+8*i);
#ifdef NFS4_INDEPENDENT_SIM
        geometry::project_lamp_vertex();
#else
        Gte_Rtps(12,false);
#endif
        const u32 xy=Gte_Read(14),address=frame+slot;
        m.WriteU32(address,xy);
        PgxpCpu_Swc2(14,address,xy);
        return direct::lamp(m,address);
    };
    const auto first=corner(0,24);
    const auto second=corner(1,20);
    const auto centre=direct::light_center(m,c.A0,m.ReadU32(c.GP+0x1318));
    auto emit=[&](const Vertex& a,const Vertex& b){
        direct::queue(m,direct::triangle(b,centre,a,true),c.A1,true);
    };
    emit(first,second);
    const auto third=corner(2,16);
    emit(second,third);
    const auto last=corner(3,20);
    emit(third,last);
    emit(last,first);
    c.A3=c.A1;c.A1=frame+20;c.A2=frame+24;c.V0=m.ReadU32(c.A1);
    regs.general&=~0xe4u;
    return true;
}
}
#endif
