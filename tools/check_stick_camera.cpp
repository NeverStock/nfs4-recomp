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

void deadzone(bool orbit){
    start(orbit);
    double last=0;
    for(unsigned i=0;i<300;++i){
        const bool nearCentre=i<60||(i>=120&&i<180);
        const int x=nearCentre?21+int(i%2):(i<240?127:0);
        const auto pose=sample(i,x,0);
        const auto angle=pose.yaw;
        if(i<60)check(std::abs(angle)<.01,"21/22 jitter activated rotation",i);
        check(std::abs(angle-last)<35,"abrupt stick engagement or release",i);
        if(i==119||i==239)check(std::abs(angle-90)<.5,"stick failed to reach requested yaw",i);
        if(i>=240)check(std::abs(angle)<=std::abs(last)+.1,"nonmonotonic return",i);
        last=angle;
    }
    check(std::abs(last)<.01,"camera failed to centre",300);

    start(orbit);
    last=0;
    unsigned entered=0,released=0;
    for(unsigned i=0;i<120;++i){
        const bool engaging=i<60;
        const int x=(engaging?25:22)+int(i%2);
        const double angle=sample(i,x,0).yaw;
        if(last<45&&angle>=45)++entered;
        if(last>=45&&angle<45)++released;
        if(i==0)check(std::abs(angle)<.01,"25 activated free look from rest",i);
        check(engaging?angle>=last-.01:angle<=last+.01,"reversal at a dead-zone boundary",i);
        if(i%60>=45)
            check(std::abs(angle-(engaging?90:0))<.05,"unsteady boundary hold",i);
        last=angle;
    }
    check(entered==1&&released==1,"unexpected number of free-look transitions",120);
}

void partialStick(bool orbit){
    // Slight stick noise close to the rear direction used to alternate
    // between the two branches of atan2 at intermediate deflections.
    for(bool cross:{false,true}){
        start(orbit);
        double previous=0,onset=0,transition=0,steady=0;
        for(unsigned i=0;i<105;++i){
            const bool odd=i%2!=0;
            const int x=i<45?0:(cross?(odd?-1:1):(odd?-4:-5));
            const double angle=sample(i,x,-32).yaw;
            // The initial 4-count command is a deliberate 7 degree turn.
            // Measure the successive 1-count changes separately once settled.
            if(i>=45){
                auto& peak=i<47?onset:(i<60?transition:steady);
                peak=std::max(peak,std::abs(difference(angle,previous)));
            }
            previous=angle;
        }
        std::printf("  rear %s initial %.3f, transient %.3f, steady %.3f deg\n",
                    cross?"+/-1":"-4/-5",onset,transition,steady);
        check(onset<(cross?2:3),"rear input caused an abrupt turn",47);
        check(transition<2,"rear stick transition jumped",60);
        check(steady<(cross?2:1),"unstable rear view under one-count noise",105);
    }

    // Sweep part of a circle at a radius below full activation, then
    // retrace it. Both passes cross the signed angle boundary.
    start(orbit);
    double previous=0,peak=0,extent=0;
    for(unsigned i=0;i<=480;++i){
        const double angle=rad*std::min(i,480-i);
        const int x=int(std::lround(32*std::sin(angle)));
        const int y=int(std::lround(32*std::cos(angle)));
        const double shown=sample(i,x,y).yaw;
        peak=std::max(peak,std::abs(difference(shown,previous)));
        extent=std::max(extent,std::abs(shown));
        previous=shown;
    }
    std::printf("  partial circle max %.3f deg, extent %.3f deg\n",peak,extent);
    check(peak<4&&extent>10,"partial stick sweep snapped or was suppressed",480);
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
}

int main(){
    for(bool orbit:{false,true}){
        rotation(orbit);
        deadzone(orbit);
        partialStick(orbit);
    }
    forcedView();
    motion_reset();
    std::puts("PASS stick camera, moving target, mirror, slope, wall, dead zone, release, angle wrap and forced look");
}
