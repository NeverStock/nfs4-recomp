#pragma once
#include "../shared/graphics/presentation_clock.hpp"
#include "platform.hpp"
#include "projected_state.hpp"
#include "look_input.hpp"
#include "look_test.hpp"
#include <cmath>
#include <cstring>

namespace nfs4vita {
namespace presentation {
using nfs4::graphics::PoseHistory;
using Lane=std::int32_t;
nfs4::graphics::PresentationClock clock;
bool testing=false;
unsigned frame=0;
bool rawView=false;

// All snapshots belong to the scene producer. The GPU worker only sees
// the sealed commands. No pointer into guest memory survives a world view.
struct Eye {
    PoseHistory<15> poses; // eye, axes and the XYZ orbit pivot
    u32 owner=0,mode=0,last=0;
};
Eye eyes[2][4];

// World-space orbit for a chase camera, local right/forward rotation for
// the cockpit. Rotate displacements, never large absolute map coordinates.
void rotate_view(Lane* v,const look::Rotation& r,bool mirror,bool undo){
    const float c=r.c,s=undo?-r.s:r.s;
    if(r.mode<=1){
        const float local=mirror?-s:s;
        for(int i=3;i<6;++i){
            const float x=v[i],z=v[i+6];
            v[i]=Lane(std::nearbyint(x*c-z*local));
            v[i+6]=Lane(std::nearbyint(z*c+x*local));
        }
        return;
    }
    for(int i=0;i<12;i+=3){
        const auto px=i?0:v[12],pz=i?0:v[14];
        const float x=float(std::int64_t(v[i])-px),z=float(std::int64_t(v[i+2])-pz);
        v[i]=Lane(std::int64_t(px)+std::lround(x*c+z*s));
        v[i+2]=Lane(std::int64_t(pz)+std::lround(z*c-x*s));
    }
}

bool cut(const Lane* a,const Lane* b){
    if(!a)return false;
    for(unsigned i=0;i<3;++i)
        if(std::abs(float(a[i])-float(b[i]))>16*65536.f)return true;
    float rotation=0;
    for(unsigned i=3;i<12;++i){
        const float d=float(a[i])-float(b[i]);
        rotation+=d*d;
    }
    return rotation>65536.f*65536.f; // also catches handedness flips
}

// One polar iteration removes the small shrink of a linear rotation blend.
// It preserves the sign of the determinant for mirrored races.
void correct_basis(Lane* axes,const Lane* raw){
    if(!std::memcmp(axes,raw,9*sizeof(Lane)))return;
    float a[3][3],d[3][3];
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)a[i][j]=axes[3*i+j]/65536.f;
    for(int i=0;i<3;++i)for(int j=0;j<3;++j){
        const float err=(i==j?1.f:0.f)-(a[i][0]*a[j][0]+a[i][1]*a[j][1]+a[i][2]*a[j][2]);
        if(std::abs(err)>.15f)return;
        d[i][j]=.5f*err;
    }
    for(int i=0;i<3;++i)for(int j=0;j<3;++j){
        const float v=65536.f*(a[i][j]+d[i][0]*a[0][j]+d[i][1]*a[1][j]+d[i][2]*a[2][j]);
        axes[3*i+j]=Lane(v+(v<0?-.5f:.5f));
    }
}

// Test drives only. Compare the distance of each isolated two-tick
// interval with the mean of the adjacent single-tick intervals.
struct DistanceCheck {
    Lane previous[2][3]{};
    float before[2]{},last[2]{},total[2]{};
    u32 tick=0,step=0,prior=0,seen=0,count=0,spikes[2]{};
    void add(const Lane* raw,const Lane* shown,bool reset){
        if(reset)seen=0;
        const u32 span=clock.last-tick;
        tick=clock.last;
        float distance[2]{};
        for(unsigned k=0;k<2;++k){
            for(unsigned i=0;i<3;++i){
                const Lane x=(k?shown:raw)[i];
                const float d=float(x)-float(previous[k][i]);
                distance[k]+=d*d;
                previous[k][i]=x;
            }
            distance[k]=std::sqrt(distance[k]);
        }
        if(seen>=3&&prior==1&&step==2&&span==1&&
           before[0]>3277&&before[1]>3277&&distance[0]>3277&&distance[1]>3277){
            ++count;
            for(unsigned k=0;k<2;++k){
                const float ratio=2*last[k]/(distance[k]+before[k]);
                total[k]+=ratio;
                if(ratio>1.7f)++spikes[k];
            }
        }
        for(unsigned k=0;k<2;++k){before[k]=last[k];last[k]=distance[k];}
        prior=step;step=span;++seen;
    }
    void report(const char* label){
        if(count)log_line("Motion %s scene %u pairs %u raw1000 %u shown1000 %u jumps %u %u",
            label,frame,count,unsigned(total[0]*1000/count+.5f),unsigned(total[1]*1000/count+.5f),
            spikes[0],spikes[1]);
    }
};
DistanceCheck cameraCheck,playerCheck;

struct LookTrace {
    Lane x,z,fx,fz;
    bool valid=false,blocked=false;
    void record(Memory& m,u32 car){
        if(!valid||!car)return;
        valid=false;
        PadSample pad;
        if(!look_test::sample(frame,pad))return;
        const Lane cx=Lane(m.ReadU32(car+0xa0)),cz=Lane(m.ReadU32(car+0xa8));
        const float dx=float(std::int64_t(cx)-x),dz=float(std::int64_t(cz)-z);
        const float heading=std::atan2(float(Lane(m.ReadU32(car+0x108))),float(Lane(m.ReadU32(car+0x110))));
        auto degrees=[](float a){return int(std::lround(std::remainder(a,look::turn)*360000.f/look::turn));};
        // Angles in millidegrees: filtered input, displayed arm and view
        // relative to the displayed car, and car heading in world space.
        log_line("Look %u %u %u %u %d %d %d %d %d %d %d",frame,clock.last,pad.rx,pad.ry,
            degrees(look::input[0].angle),degrees(std::atan2(dx,dz)-heading),
            degrees(std::atan2(float(fx),float(fz))-heading),degrees(heading),cx,cz,int(blocked));
    }
};
LookTrace trace;

// Only inputs to DrawC, wheel contact, light and shadow placement. Mutable
// render outputs (wheel spin, light caches, visibility, etc.) stay intact.
struct Field {unsigned offset,words;};
constexpr Field fields[]={
    {0xa0,3},{0xf0,9},{0x1c4,9}, // position, orientation and inverse
    {0x150,3},{0x168,3},{0x188,1}, // road normal, point and height
    {0x450,1},{0x848,2},{0x858,1}, // steering, pitch/roll and heave
    {0x28c,6},{0x2b4,1},{0x2bc,6},{0x2e4,1}, // front contacts and compression
    {0x2ec,6},{0x314,1},{0x31c,6},{0x344,1}  // rear
};
constexpr unsigned lanes(){
    unsigned n=0;
    for(auto f:fields)n+=f.words;
    return n;
}
struct Vehicle {
    PoseHistory<lanes()> poses;
    u32 owner=0,last=0;
    Lane input[lanes()],output[lanes()];
    u8* active=nullptr;

    static bool readable(u32 car){
        for(auto f:fields)for(unsigned j=0;j<f.words;++j)
            if(projection_tags::word(car+f.offset+4*j))return false;
        return true;
    }
    bool follows(Memory& m,u32 car) const{
        if(owner!=car||last+1!=frame||!poses.latest()||!readable(car))return false;
        const auto* base=m.mapped_span(car,0x85c,true);
        if(!base)return false;
        Lane body[12];
        std::memcpy(body,base+0xa0,12);
        std::memcpy(body+3,base+0xf0,36);
        return !cut(poses.latest(),body);
    }
    void apply(Memory& m,u32 car,u32 player){
        auto* base=car?m.mapped_span(car,0x85c,true):nullptr;
        if(!base)return;
        if(last!=frame){
            if(!readable(car))return;
            unsigned n=0;
            for(auto f:fields){
                std::memcpy(input+n,base+f.offset,4*f.words);
                n+=f.words;
            }
            if(last+1!=frame||owner!=car||cut(poses.latest(),input))poses.reset();
            last=frame;
            owner=car;
            const bool reset=!poses.latest();
            poses.sample(clock.last,clock.lag,input,output);
            correct_basis(output+3,input+3);
            correct_basis(output+12,input+12);
            if(testing&&player==car)playerCheck.add(input,output,reset);
        }
        if(rawView||owner!=car||!std::memcmp(input,output,sizeof(input)))return;
        unsigned n=0;
        for(auto f:fields){
            std::memcpy(base+f.offset,output+n,4*f.words);
            n+=f.words;
        }
        active=base;
    }
    void restore(){
        if(!active)return;
        unsigned n=0;
        for(auto f:fields){
            std::memcpy(active+f.offset,input+n,4*f.words);
            n+=f.words;
        }
        active=nullptr;
    }
};
Vehicle cars[16];
void invalidate(){
    for(auto& views:eyes)for(auto& eye:views)eye.poses.reset();
    for(auto& car:cars){car.poses.reset();car.last=0;}
}
void report(){
    cameraCheck.report("eye");
    playerCheck.report("car");
}
} // namespace presentation

void motion_restore(){
    for(auto& car:presentation::cars)car.restore();
}

void motion_reset(){
    using namespace presentation;
    motion_restore();
    if(testing)report();
    cameraCheck={};playerCheck={};
    testing=false;
    presentation::clock.reset();
    frame=0;
    look::begin(0);
    invalidate();
}

void motion_frame(Memory& m){
    using namespace presentation;
    if(!frame)testing=race_test_enabled();
    else if(testing&&frame%1024==0)report();
    ++frame;
    look::begin(frame);
    trace.valid=false;
    rawView=false;
#ifdef __vita__
    constexpr float cadence=64.f*1.001f/60.f;
#else
    constexpr float cadence=64.f/60.f;
#endif
    if(!presentation::clock.advance(m.ReadU32(0x8011f394),cadence))invalidate();
    // A reset or a projected word in the player's pose makes that pose
    // unusable. Keep the primary eye at the same instant as the vehicle.
    const auto player=m.ReadU32(0x80110d0c);
    const auto count=m.ReadU32(0x8013dae8);
    if(player&&count<=16)for(unsigned i=0;i<count;++i){
        if(m.ReadU32(0x80110ca0+4*i)!=player)continue;
        if(!cars[i].follows(m,player))presentation::clock.lag=0;
        break;
    }
}

void motion_camera(Memory& m,u32 player,u32 view){
    using namespace presentation;
    rawView=true;
    if(!frame||player>=2||view<8)return;
    const auto id=m.ReadU32(view-8);
    if(id>=4)return;
    auto* base=m.mapped_span(view,48,true);
    if(!base||!projection_tags::scalar_words<12>(view))return;
    const u32 camera=0x80110570+272*player;
    const u32 mode=m.ReadU16(camera+0x70),owner=m.ReadU32(camera);
    auto& eye=eyes[player][id];
    Lane raw[15]{},shown[15];
    std::memcpy(raw,base,48);
    const auto& r=look::pending[player];
    const auto& stick=look::input[player];
    const bool driving=r.view==view&&r.owner==owner&&r.mode==mode;
    const bool turning=driving&&(r.s!=0||r.c!=1);
    const bool blocked=turning&&mode>=2&&(raw[0]!=r.requestedX||raw[2]!=r.requestedZ);
    if(owner&&mode>=2&&mode<=7){
        raw[12]=Lane(m.ReadU32(owner+0xa0));
        raw[13]=Lane(m.ReadU32(owner+0xa4));
        raw[14]=Lane(m.ReadU32(owner+0xa8));
    }
    // Wall, ground and target queries have already run with the actual
    // look direction. Only the simulation component belongs in tick history.
    if(turning)rotate_view(raw,r,stick.mirror,true);
    if(eye.last+1!=frame||eye.mode!=mode||eye.owner!=owner||cut(eye.poses.latest(),raw))eye.poses.reset();
    const bool reset=!eye.poses.latest();
    // Never interpolate a new shot against the old one. Restart the phase
    // for the main camera. A new secondary view can bypass it independently.
    if(reset&&!id&&!player)presentation::clock.lag=0;
    rawView=reset;
    eye.last=frame;eye.mode=mode;eye.owner=owner;
    eye.poses.sample(presentation::clock.last,presentation::clock.lag,raw,shown);
    correct_basis(shown+3,raw+3);
    if(turning){
        if(blocked||!presentation::clock.lag){
            // Respect the current wall limit even if older samples were
            // unobstructed. Translate the checked arm with the shown pivot.
            std::memcpy(shown,base,48);
            for(unsigned i=0;i<3;++i)shown[i]+=shown[i+12]-raw[i+12];
        }else rotate_view(shown,r,stick.mirror,false);
        std::memcpy(raw,base,48);
    }
    if(testing&&!id&&!player)cameraCheck.add(raw,shown,reset);
    if(testing&&look_test::enabled&&!id&&!player&&driving&&mode>=2)
        trace={shown[0],shown[2],shown[9],shown[11],true,blocked};
    // CalcView is a render scratch copy. Both transposes, widescreen fit,
    // translation, sky, lights and all subsequent projections use this pose.
    std::memcpy(base,shown,48);
}

void motion_vehicles(Memory& m){
    using namespace presentation;
    const u32 count=m.ReadU32(0x8013dae8);
    if(!frame||count>16)return;
    const u32 player=testing?m.ReadU32(0x80110d0c):0;
    for(unsigned i=0;i<count;++i)cars[i].apply(m,m.ReadU32(0x80110ca0+4*i),player);
    if(testing&&look_test::enabled)trace.record(m,player);
}
} // namespace nfs4vita
