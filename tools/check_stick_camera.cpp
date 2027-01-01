// Compile controls.cpp as a host object (no SDK). Use the generated game.hpp.
// c++ -std=c++17 -O2 -Ivita -Ibuild/vita/generated -c vita/controls.cpp -o controls.o
// c++ -std=c++17 -O2 -Ivita tools/check_stick_camera.cpp vita/memory.cpp controls.o -o check-stick
// Repeat the second command with -D__vita__ for the 59.94 Hz clock.
// If using NFS4_PROJECTED_PRECISION, define it and NFS4_DIRECT_DRAWS on
// both commands, since the former changes the layout of Memory.
#include "controls.hpp"
#include "presentation_motion.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace nfs4vita {
void Driving_Orbit(Memory&,u32,u32,u32);
void Driving_LookFromCar(Memory&,u32,u32,u32);
void select_overlay(Overlay){std::abort();}
bool race_test_enabled(){return false;}
void log_line(const char*,...){}
unsigned graphics_scene_number(){return presentation::frame;}
#ifdef NFS4_DIRECT_DRAWS
namespace direct {
u32 watch_first=0,watch_limit=0;
void check_write(u32,unsigned){std::abort();}
}
#endif
}

namespace {
using namespace nfs4vita;
struct NoDevices final : Memory::Bus {
    u32 read(u32,unsigned) override {std::abort();}
    void write(u32,unsigned,u32) override {std::abort();}
} bus;
Memory m(bus);
constexpr u32 car=0x80190000,cam=0x80110570,view=0x8011823c,forcedLook=0x8013e508;
constexpr double rad=3.141592653589793/180;
constexpr int unit=65536;
#ifdef __vita__
constexpr unsigned period=1001;
#else
constexpr unsigned period=1000;
#endif
unsigned tick(unsigned i){return i*64*period/60000;}
int read(u32 a){return std::int32_t(m.ReadU32(a));}
void write(u32 a,double x){m.WriteU32(a,u32(std::lround(x)));}
double difference(double a,double b){return std::remainder(a-b,360.);}
void check(bool ok,const char* message,unsigned i){
    if(!ok){
        std::fprintf(stderr,"Stick camera failed at %.2f Hz, mode %d frame %u: %s\n",
                     60000./period,m.ReadU16(cam+0x70),i,message);
        std::exit(1);
    }
}
void basis(u32 a,double angle=0){
    const auto s=unit*std::sin(angle*rad),c=unit*std::cos(angle*rad);
    const double values[]={c,0,-s,0,unit,0,s,0,c};
    for(unsigned i=0;i<9;++i)write(a+4*i,values[i]);
}
void start(bool orbit,bool mirror=false){
    motion_reset();
    m.WriteU32(0x8013dae8,1);
    m.WriteU32(0x80110ca0,car);
    m.WriteU32(0x80110d0c,car);
    m.WriteU32(0x801144d0,mirror);
    m.WriteU32(forcedLook,0);
    m.WriteU32(cam,car);
    m.WriteU32(cam+4,car);
    m.WriteU16(cam+0x70,orbit?3:0);
    basis(car+0xf0);
    basis(car+0x1c4);
}

struct Pose {double command,yaw,radius;};
// Follow the ordering in Camera_GetViewInfo. The host supplies a straight
// road and optionally a wall between Driving_Orbit and target acquisition.
Pose sample(unsigned i,int rx,int ry,int offset=0,bool wall=false,unsigned id=0){
    const bool orbit=m.ReadU16(cam+0x70)==3;
    const int t=int(tick(i));
    const int x=offset+t*8192,y=offset?t*4096:0,z=-offset+t*71680;
    if(!id){
        PadSample pad;
        pad.rx=u8(128+rx);pad.ry=u8(128-ry);
        set_pad_sample(0,pad);
        m.WriteU32(0x8011f394,tick(i));
        write(car+0xa0,x);write(car+0xa4,y);write(car+0xa8,z);
        motion_frame(m);
    }
    const auto v=view+0x100*id;
    m.WriteU32(v-8,id);
    write(v,x);write(v+4,y+unit*2);write(v+8,z-(orbit?8*unit:0));
    basis(v+12);
    Driving_Orbit(m,0,cam,v);
    const double command=std::atan2(double(x-read(v)),double(z-read(v+8)))/rad;
    if(orbit){
        if(wall){
            write(v,x+.375*(read(v)-x));
            write(v+8,z+.375*(read(v+8)-z));
        }
        basis(v+12,std::atan2(double(x-read(v)),double(z-read(v+8)))/rad);
    }
    Driving_LookFromCar(m,0,cam,v);
    if(m.ReadU32(0x801144d0))for(unsigned k=0;k<3;++k)write(v+12+4*k,-read(v+12+4*k));
    motion_camera(m,0,v);
    motion_vehicles(m);
    const int dx=read(car+0xa0)-read(v),dz=read(car+0xa8)-read(v+8);
    const double yaw=std::atan2(double(read(v+36)),double(read(v+44)))/rad;
    const double radius=std::hypot(dx,dz)/unit;
    check(read(v+4)-read(car+0xa4)==2*unit,"camera height changed on a slope",i);
    if(!orbit)check(dx==0&&dz==0,"interior camera detached from body",i);
    else
        check(std::abs(difference(yaw,std::atan2(double(dx),double(dz))/rad))<.05,
              "orbit no longer aimed at moving car",i);
    motion_restore();
    check(read(car+0xa0)==x&&read(car+0xa4)==y&&read(car+0xa8)==z,"vehicle physics was changed",i);
    return {command,yaw,radius};
}

void rotation(bool orbit){
    constexpr int frames=1500;
    std::vector<Pose> reference;
    double lo=100,hi=-100,sum[3]{};
    unsigned n[3]{},wraps=0;
    for(unsigned pass=0;pass<3;++pass){
        const bool mirror=pass==1;
        start(orbit,mirror);
        for(unsigned i=0;i<frames;++i){
            const double phase=i*4*rad;
            const int rx=int(std::lround(127*std::sin(phase)));
            const int ry=int(std::lround(127*std::cos(phase)));
            const bool wall=orbit&&pass==2&&i>=700&&i<780;
            const auto pose=sample(i,rx,ry,pass==2?0x30000000:0,wall);
            if(pass==2){
                // The other view is built on the same presentation. It
                // must not integrate another sample from the physical pad.
                const auto second=sample(i,rx,ry,0x30000000,wall,1);
                check(std::abs(difference(second.yaw,pose.yaw))<.03,"extra rotation in secondary view",i);
            }
            if(!pass){
                reference.push_back(pose);
                if(i<300)continue;
                const double previous=reference[i-1].yaw;
                const double step=difference(pose.yaw,previous);
                if(pose.yaw<previous-180)++wraps;
                lo=std::min(lo,step);hi=std::max(hi,step);
                const unsigned group=tick(i)-tick(i-1)==2?0:tick(i-1)-tick(i-2)==2?1:2;
                sum[group]+=step;++n[group];
            }else{
                const double sign=mirror?-1:1;
                const auto& ref=reference[i];
                check(std::abs(difference(pose.command,sign*ref.command))<.03,
                      "orbit input depends on absolute position, wall or mirror",i);
                check(std::abs(difference(pose.yaw,sign*ref.yaw))<.03,
                      "yaw depends on absolute position, wall or mirror",i);
                // A new wall limits this view immediately. When it clears,
                // the previous clipped sample can still be in pose history.
                if(orbit&&i>300&&(i<780||i>=784))
                    check(std::abs(pose.radius-(wall?3.:8.))<.04,"incorrect orbit radius",i);
            }
        }
    }
    for(unsigned k=0;k<3;++k){
        check(n[k]>60,"missing double simulation ticks",k);
        sum[k]/=n[k];
    }
    std::printf("%.2f Hz %s, step %.3f..%.3f deg, double %.3f, following %.3f, ordinary %.3f\n",
                60000./period,orbit?"orbit":"interior",lo,hi,sum[0],sum[1],sum[2]);
    check(wraps>=12&&lo>2.5&&hi<5.5,"irregular turn or discontinuity at 180 degrees",frames);
    for(double mean:sum)check(std::abs(mean-4)<.35,"turn speed depends on tick grouping",frames);
}

void directInput(bool orbit){
    // Compare the projected view, not just the signal at the pad hook.
    for(bool mirror:{false,true}){
        start(orbit,mirror);
        constexpr int input[][2]={{0,0},{0,-127},{0,0},{127,0},{0,-127},{-127,0},
                                  {0,0},{21,0},{22,0},{21,0},{1,-32},{-1,-32},
                                  {0,0},{0,-22},{0,-21},{-128,128},{0,0}};
        for(unsigned i=0;i<300;++i){
            const auto& xy=input[i%(sizeof(input)/sizeof(input[0]))];
            const int x=xy[0],y=xy[1];
            const double target=x*x+y*y>21*21?std::atan2(mirror?-double(x):double(x),double(y))/rad:0;
            const auto pose=sample(i,x,y);
            check(std::abs(difference(pose.yaw,target))<.05,"input delayed, suppressed or animated",i);
        }
    }
}

void parkedScale(){
    start(true);
    // Camera_AcquireTarget uses a piecewise linear square root. For the
    // parked Switch capture (arm 314884, rise 86442 in 16.16) the axes
    // have different lengths. Rounding a low bit after removing yaw
    // must not switch between two apparent sizes of the same car.
    write(car+0xa0,0);write(car+0xa4,0);write(car+0xa8,0);
    write(view-8,0);
    double lo=1000,hi=-1000;
    for(unsigned i=0;i<600;++i){
        PadSample pad;
        const double phase=std::max(0,int(i)-30)*2*rad;
        pad.rx=u8(128+std::lround(124*std::sin(phase)));
        pad.ry=u8(128-std::lround(124*std::cos(phase)));
        set_pad_sample(0,pad);
        write(0x8011f394,tick(i));
        motion_frame(m);
        write(view,0);write(view+4,86442);write(view+8,-314884);
        basis(view+12);
        Driving_Orbit(m,0,cam,view);
        const double angle=std::atan2(-read(view),-read(view+8));
        const double s=std::sin(angle),c=std::cos(angle);
        const double axes[]={65086*c,0,-65086*s,255*s,65007,255*c,66055*s,-260,66055*c};
        for(unsigned j=0;j<9;++j)write(view+12+4*j,axes[j]);
        Driving_LookFromCar(m,0,cam,view);
        motion_camera(m,0,view);
        motion_vehicles(m);
        auto cameraSpace=[](unsigned row){
            double v=0;
            for(unsigned j=0;j<3;++j)
                v+=double(read(view+12+12*row+4*j))*(read(car+0xa0+4*j)-read(view+4*j));
            return v;
        };
        const double depth=cameraSpace(2);
        check(depth>0,"parked car behind camera",i);
        const double y=120-190.*(0xdc00/double(unit))*cameraSpace(1)/depth;
        lo=std::min(lo,y);hi=std::max(hi,y);
        motion_restore();
    }
    std::printf("  parked car Y %.4f..%.4f px\n",lo,hi);
    check(hi-lo<.02,"parked car changed scale during orbit",600);
}

void forcedView(){
    start(true);
    // During forced look, the game temporarily owns the camera. Keep
    // feeding the stick so its first frame after handoff needs a pivot.
    for(unsigned i=0;i<180;++i){
        const bool forced=i>=30&&i%30<15;
        m.WriteU32(forcedLook,forced);
        const auto pose=sample(i,96,48,0x30000000);
        check(std::abs(pose.radius-8)<.03,"orbit pivot jumped across forced look",i);
        if(forced)check(std::abs(pose.command)<.01,"stick displaced forced camera",i);
        if(i%30==29)check(std::abs(pose.command)>50,"manual orbit did not resume",i);
    }
    m.WriteU32(forcedLook,0);
}

void cornerWall(){
    // Accelerate into a 40 m bend on an incline. A steady sideways look
    // must follow the displayed heading even when a wall clips the eye.
    start(true);
    PadSample pad;pad.rx=218;pad.ry=38;
    set_pad_sample(0,pad);
    double last=0,lo=100,hi=-100,drift=0;
    for(unsigned i=0;i<900;++i){
        const double t=tick(i);
        const double heading=t<320?t*t/1280:.5*(t-160);
        const double s=std::sin(heading*rad),c=std::cos(heading*rad);
        const int x=0x28000000+int(std::lround(40*unit*(1-c)));
        const int z=-0x28000000+int(std::lround(40*unit*s)),y=int(t)*4096;
        write(car+0xa0,x);write(car+0xa4,y);write(car+0xa8,z);
        basis(car+0xf0,heading);basis(car+0x1c4,-heading);
        m.WriteU32(0x8011f394,tick(i));
        motion_frame(m);
        m.WriteU32(view-8,0);
        write(view,x-8*unit*s);write(view+4,y+2*unit);write(view+8,z-8*unit*c);
        Driving_Orbit(m,0,cam,view);
        // Repeated wall entry, then alternate the smallest possible
        // correction with an unobstructed view at the edge of the road.
        const bool shortArm=i<600&&i%150>=50;
        if(shortArm){
            write(view,x+.375*(read(view)-x));
            write(view+8,z+.375*(read(view+8)-z));
        }else if(i>=600&&i%2)write(view,read(view)+1);
        const int dx=x-read(view),dz=z-read(view+8);
        const double checked=std::hypot(dx,dz);
        const double aim=std::atan2(double(dx),double(dz));
        const double pitch=std::atan2(2*unit,checked);
        const double sn=std::sin(aim),cs=std::cos(aim),up=std::sin(pitch),f=std::cos(pitch);
        const double axes[]={cs,0,-sn,sn*up,f,cs*up,sn*f,-up,cs*f};
        for(unsigned j=0;j<9;++j)write(view+12+4*j,unit*axes[j]);
        Driving_LookFromCar(m,0,cam,view);
        motion_camera(m,0,view);
        motion_vehicles(m);
        const int ax=read(car+0xa0)-read(view),az=read(car+0xa8)-read(view+8);
        const double reach=std::hypot(ax,az);
        const double shown=std::atan2(double(read(view+36)),double(read(view+44)))/rad;
        const double body=std::atan2(double(read(car+0x108)),double(read(car+0x110)))/rad;
        check(read(view+4)-read(car+0xa4)==2*unit,"height changed on the bend",i);
        if(shortArm)check(reach<=checked+1,"camera passed the wall",i);
        const double pitchOut=std::atan2(-read(view+40),std::hypot(read(view+36),read(view+44)));
        check(std::abs(pitchOut-std::atan2(2*unit,reach))<.001,"lost vertical target at wall",i);
        check(std::abs(difference(shown,std::atan2(double(ax),double(az))/rad))<.05,
              "lost horizontal target at wall",i);
        if(i>=100)drift=std::max(drift,std::abs(difference(shown-body,45)));
        if(t>325){
            const double step=difference(shown,last);
            lo=std::min(lo,step);hi=std::max(hi,step);
        }
        last=shown;
        motion_restore();
    }
    std::printf("  wall turn step %.3f..%.3f deg, relative drift %.3f deg\n",lo,hi,drift);
    check(lo>.48&&hi<.59&&drift<.05,"unsmoothed turn at a wall",900);
}
}

int main(){
    for(bool orbit:{false,true}){
        rotation(orbit);
        directInput(orbit);
    }
    parkedScale();
    forcedView();
    cornerWall();
    motion_reset();
    std::puts("PASS stick camera, moving target, mirror, slope, wall, dead zone, release, angle wrap and forced look");
}
