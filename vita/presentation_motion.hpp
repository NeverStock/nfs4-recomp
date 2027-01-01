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
void correct_basis(Lane* axes,const Lane* raw,bool force=false){
    if(!force&&!std::memcmp(axes,raw,9*sizeof(Lane)))return;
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
        if(look_test::quick){
            if(!look_test::rear_test(frame))return;
        }else if((frame<look_test::start&&!look_test::stationary(frame))||
                 (frame>=look_test::end&&!look_test::observe(frame)))return;
        const auto& input=look::input[0];
        const Lane cx=Lane(m.ReadU32(car+0xa0)),cz=Lane(m.ReadU32(car+0xa8));
        const float dx=float(std::int64_t(cx)-x),dz=float(std::int64_t(cz)-z);
        const float heading=std::atan2(float(Lane(m.ReadU32(car+0x108))),float(Lane(m.ReadU32(car+0x110))));
        auto degrees=[](float a){return int(std::lround(std::remainder(a,look::turn)*360000.f/look::turn));};
        // Angles in millidegrees: direct input, displayed arm and view
        // relative to the displayed car, and car heading in world space.
        const char* label=look_test::quick?"QuickRear":frame<look_test::start?"Still":frame<look_test::sweep?"Look":
                          frame<look_test::end?"Sweep":"PadView";
        log_line("%s %u %u %d %d %d %d %d %d %d %d %d",label,frame,clock.last,
            int(std::lround(128+input.sampledX)),int(std::lround(128-input.sampledY)),
            degrees(input.angle),degrees(std::atan2(dx,dz)-heading),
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
// Suspension contacts can be older than the displayed chassis. Only
// filter each clearance in the car's moving frame. Filtering the
// absolute height would drag the shadow behind the car on slopes.
struct ContactHeight {
    Lane recent=0,older=0,oldest=0;
    Lane sample(Lane value,bool reset){
        const auto change=std::int64_t(value)-recent;
        if(reset||change>32768||change< -32768){
            recent=older=oldest=value;
            return 0;
        }
        // Two- and three-sample moving averages in series. A kerb can
        // change clearance by over 1/8 unit between suspension updates.
        // Bound the offset and leave settled inclines unchanged.
        const Lane delta=((oldest-value)+2*(older-value)+2*(recent-value))/6;
        oldest=older;
        older=recent;
        recent=value;
        return std::clamp(delta,-8192,8192);
    }
};
struct Vehicle {
    // Newton predicts the four contact heights between suspension updates.
    // Sample that common displacement at the same instant as the contacts.
    static constexpr unsigned lift=lanes();
    PoseHistory<lift+4> poses;
    ContactHeight height[4];
    u32 owner=0,last=0;
    Lane input[lift+4],output[lift+4];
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
            const u32 age=m.ReadU32(0x8011f368)-m.ReadU32(car+0x9c);
            const Lane prediction=Lane(u32(Lane(m.ReadU32(car+0xb0))/64)*age);
            if(last+1!=frame||owner!=car||cut(poses.latest(),input))poses.reset();
            last=frame;
            owner=car;
            const bool reset=!poses.latest();
            // The contact Y words are the second lanes of four seven-word
            // groups. Do not change any wheel, chassis or road coordinates.
            // The near and far axles have different projected scales. A
            // single average lets a step on one axle rock the shadow even
            // when the other axle cancels it in the arithmetic mean.
            for(unsigned w=0;w<4;++w){
                const Lane relative=Lane(u32(input[lift-27+w*7])+u32(prediction)-u32(input[1]));
                input[lift+w]=Lane(u32(prediction)+u32(height[w].sample(relative,reset)));
            }
            poses.sample(clock,input,output);
            for(unsigned w=0;w<4;++w)input[lift+w]=prediction;
            if(testing&&player==car&&look_test::capture&&!look_test::quick&&frame>=look_test::sweep&&frame<look_test::end)
                log_line("ContactPose %u %d %d %d %d %d %d %d %d %d",frame,int(clock.lag*1000),
                         output[1],output[31],output[32],output[33],
                         output[lift-27]+output[lift]-output[1],output[lift-20]+output[lift+1]-output[1],
                         output[lift-13]+output[lift+2]-output[1],output[lift-6]+output[lift+3]-output[1]);
            // Physics can repeat the same orientation for several ticks.
            // Keep the body's scale the same on those ticks and between
            // them, including its inverse used for attached parts.
            correct_basis(output+3,input+3,true);
            correct_basis(output+12,input+12,true);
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

// Newton_CalcRealShadowCoordinates adds the latest prediction to all four
// sampled contacts. Replace only that term before projection, leaving
// suspension, velocity, timestamps and wheel placement untouched.
void motion_shadow(Memory& m,u32 car){
    using namespace presentation;
    for(const auto& pose:cars){
        if(!pose.active||pose.owner!=car||pose.last!=frame)continue;
        for(unsigned i=0;i<4;++i){
            const u32 delta=u32(pose.output[Vehicle::lift+i])-u32(pose.input[Vehicle::lift+i]);
            if(!delta)continue;
            const u32 y=car+0x1ec+i*12;
            m.WriteU32(y,m.ReadU32(y)+delta);
        }
        return;
    }
}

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
    look_test::capture=false;
    invalidate();
}

void motion_frame(Memory& m){
    using namespace presentation;
    if(!frame)testing=race_test_enabled();
    else if(testing&&frame%1024==0)report();
    ++frame;
    look::begin(frame);
    trace.valid=false;
    look_test::capture=false;
    rawView=false;
#ifdef __vita__
    constexpr float cadence=nfs4::graphics::FrameTiming::RaceHz*1.001f/60.f;
#else
    constexpr float cadence=nfs4::graphics::FrameTiming::RaceHz/60.f;
#endif
    if(!presentation::clock.advance(m.ReadU32(0x8011f394),cadence))invalidate();
    // A reset or a projected word in the player's pose makes that pose
    // unusable. Keep the primary eye at the same instant as the vehicle.
    const auto player=m.ReadU32(0x80110d0c);
    const auto count=m.ReadU32(0x8013dae8);
    if(player&&count<=16)for(unsigned i=0;i<count;++i){
        if(m.ReadU32(0x80110ca0+4*i)!=player)continue;
        if(!cars[i].follows(m,player))presentation::clock.Cut();
        break;
    }
}

namespace presentation {
// Retain the sampled heading while respecting the latest wall clearance.
static void limit_orbit(const Lane* checked,Lane* shown,bool blocked){
    const float x=float(std::int64_t(checked[0])-checked[12]);
    const float z=float(std::int64_t(checked[2])-checked[14]);
    const float sx=float(std::int64_t(shown[0])-shown[12]);
    const float sz=float(std::int64_t(shown[2])-shown[14]);
    const float limit=x*x+z*z,reach=sx*sx+sz*sz;
    if(reach<limit){
        // On release the arm can grow from 3 to 8 m within one tick.
        // Blending pitch and radius separately would miss the car. When
        // the checked ray points at the pivot, intersect the sampled ray
        // with the same target at the current camera height.
        const float fx=checked[9],fy=checked[10],fz=checked[11];
        const float axis=fx*fx+fz*fz,dot=-(fx*x+fz*z);
        if(dot<=0||dot*dot<.99999f*axis*limit||std::abs(shown[10])<1024)return;
        const float rise=float(std::int64_t(checked[1])-checked[13]-shown[1]+shown[13])+fy*dot/axis;
        const float distance=rise/shown[10];
        const float dx=-distance*shown[9],dz=-distance*shown[11];
        if(distance>0&&dx*dx+dz*dz<limit){
            shown[0]=shown[12]+Lane(dx);
            shown[2]=shown[14]+Lane(dz);
        }
        return;
    }
    if(!blocked||reach==limit)return;

    // On entry use the checked height and pitch together. Turning that
    // whole pose about the displayed car keeps the target in the same
    // place on screen. A collapsed arm has no heading to recover.
    // Derive yaw from the forward axes. Blending arm vectors of unlike
    // lengths would give the distant sample too much angular weight.
    const float fx=checked[9],fz=checked[11],tx=shown[9],tz=shown[11];
    const float dot=fx*tx+fz*tz,cross=fz*tx-fx*tz;
    std::memcpy(shown+3,checked+3,9*sizeof(Lane));
    for(unsigned j=0;j<3;++j)
        shown[j]=Lane(std::int64_t(shown[12+j])+checked[j]-checked[12+j]);
    if(dot<=0)return;
    const float inv=1.f/std::sqrt(dot*dot+cross*cross);
    look::Rotation align;
    align.mode=2;
    align.c=dot*inv;
    align.s=cross*inv;
    rotate_view(shown,align,false,false);
    // Round the limited arm towards the pivot, never beyond the wall.
    shown[0]=shown[12]+Lane(x*align.c+z*align.s);
    shown[2]=shown[14]+Lane(z*align.c-x*align.s);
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
    if(reset&&!id&&!player)presentation::clock.Cut();
    rawView=reset;
    eye.last=frame;eye.mode=mode;eye.owner=owner;
    eye.poses.sample(presentation::clock,raw,shown);
    if(turning){
        if(!presentation::clock.lag)std::memcpy(shown,base,48);
        else rotate_view(shown,r,stick.mirror,false);
        std::memcpy(raw,base,48);
    }
    // A clipped sample can remain in the four-pose history during release.
    static unsigned walls[2][4]{};
    auto& wall=walls[player][id];
    if(reset||!turning)wall=0;
    if(blocked)wall=frame;
    if(wall&&frame-wall<4&&presentation::clock.lag)
        limit_orbit(raw,shown,blocked);
    // The original fixed-point normalization leaves different scales on
    // up and forward. A one-bit interpolation difference must not switch
    // the camera between two magnifications. Correct the final driving
    // basis even on exact ticks and after a wall has replaced the pose.
    correct_basis(shown+3,raw+3,mode<=7&&owner!=0);
    if(testing&&!id&&!player)cameraCheck.add(raw,shown,reset);
    if(testing&&look_test::enabled&&!id&&!player&&driving&&mode>=2){
        trace={shown[0],shown[2],shown[9],shown[11],true,blocked};
        look_test::capture=look_test::quick||look_test::stationary(frame)||(frame>=look_test::start&&frame<look_test::end)||
                           look_test::observe(frame);
        look_test::screen={};
        if(look_test::stationary(frame))
            log_line("Pitch %u %d %d %d %d %d %d %d %d %d %d %d",frame,
                int(presentation::clock.lag*10000),int(reset),raw[1],raw[10],raw[13],shown[1],
                shown[10],shown[13],int(m.ReadU32(camera+12)),int(m.ReadU32(camera+0x54)),
                int(m.ReadU32(camera+0x74)));
    }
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
