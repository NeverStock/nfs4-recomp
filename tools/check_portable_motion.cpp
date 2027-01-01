// Host test. Repeat with -D__vita__ for the 59.94 Hz cadence.
// c++ -std=c++17 -O2 -Ivita tools/check_portable_motion.cpp vita/memory.cpp -o check-portable-motion
#include "presentation_motion.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace nfs4vita {
void select_overlay(Overlay){std::abort();}
bool race_test_enabled(){return false;}
void log_line(const char*,...){}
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
constexpr u32 tick=0x8011f394, camera=0x80110570, view=0x8011823c;
constexpr u32 player=0x80110d0c, list=0x80110ca0, count=0x8013dae8;
constexpr u32 car(unsigned slot){return 0x80190000+slot*0x1000;}
constexpr int unit=65536, follow=8*unit;
constexpr unsigned ramBytes=0x200000;

void check(bool ok,const char* what,unsigned index=0){
    if(!ok){
        std::fprintf(stderr,"Portable motion failed at tick %u, index %u: %s\n",
                     m.ReadU32(tick),index,what);
        std::exit(1);
    }
}

void basis(u32 address,int sign=1,int turn=0){
    // A small rotation in the XY plane and an optional mirrored X axis.
    const int c=turn?65287:unit, s=turn*5712;
    const int axis[]={sign*c,sign*s,0,-s,c,0,0,0,unit};
    for(unsigned i=0;i<9;++i)m.WriteU32(address+4*i,u32(axis[i]));
}

void start(unsigned n){
    motion_reset();
    projection_tags::words.fill(0);
    m.WriteU32(count,n);
    m.WriteU32(player,car(0));
    m.WriteU32(camera,car(0));
    m.WriteU16(camera+0x70,3);
    for(unsigned i=0;i<n;++i){
        m.WriteU32(list+4*i,car(i));
        basis(car(i)+0xf0);
        basis(car(i)+0x1c4);
    }
}

void eye(u32 id,int x,int turn=0){
    m.WriteU32(view-8,id);
    m.WriteU32(view,u32(x));
    m.WriteU32(view+4,2*unit);
    m.WriteU32(view+8,0);
    basis(view+12,id?-1:1,turn);
    motion_camera(m,0,view);
}

// Keep a separate list of inputs so removing a field from the implementation
// (especially one of the four contact records) cannot make the test pass.
template<class Visit> void suspension(Visit visit){
    for(unsigned offset:{0xa0,0xa4,0xa8,0x150,0x154,0x158,0x168,0x16c,0x170,
                         0x188,0x450,0x848,0x84c,0x858})visit(offset);
    for(unsigned wheel=0;wheel<4;++wheel){
        unsigned base=0x28c+0x30*wheel;
        for(unsigned j=0;j<6;++j)visit(base+4*j);
        visit(base+0x28);
    }
}

void fleet(){
    start(16);
    auto* ram=m.mapped_span(0,ramBytes,false);
    std::vector<u8> before(ramBytes);
    for(unsigned step=0;step<3;++step){
        const int x=0x30000000+int(step)*2*unit;
        m.WriteU32(tick,100+step*2);
        for(unsigned i=0;i<16;++i){
            suspension([&](unsigned offset){
                m.WriteU32(car(i)+offset,x+i*16*unit+offset-0xa0);
            });
            basis(car(i)+0xf0,1,step?1:0);
            basis(car(i)+0x1c4,1,step?-1:0);
        }
        motion_frame(m);
        // Each mirror gets fresh CalcView scratch and the same simulation
        // sample. A second application of interpolation will change the gap.
        int correction=0;
        for(unsigned id=0;id<4;++id){
            const int distance=follow+int(id)*unit;
            eye(id,x-distance,step?1:0);
            const auto delta=x-distance-int(m.ReadU32(view));
            if(!id)correction=delta;
            check(delta==correction,"different phase in mirror",id);
            check(step?(delta>0&&delta<4*unit):delta==0,"unexpected camera motion",id);
            check((int(m.ReadU32(view+12))<0)==(id!=0),"lost camera handedness",id);
            std::memcpy(before.data(),ram,ramBytes);
            motion_vehicles(m);
            for(unsigned i=0;i<16;++i){
                suspension([&](unsigned offset){
                    check(m.ReadU32(car(i)+offset)==x+i*16*unit+offset-0xa0-correction,
                          "vehicle or suspension out of phase",i);
                });
                if(step==1){
                    const int s=int(m.ReadU32(car(i)+0xf4));
                    check(s>0&&s<5712&&int(m.ReadU32(car(i)+0x1c8))==-s,
                          "body and inverse basis out of phase",i);
                }
                // R3DCar advances both spin accumulators and refreshes the
                // light cache during drawing. Restoration must preserve them.
                for(unsigned offset:{0xd0,0xd4,0x880}){
                    const u32 address=car(i)+offset;
                    auto* saved=before.data()+(address&0x1fffff);
                    u32 prior;
                    std::memcpy(&prior,saved,4);
                    check(m.ReadU32(address)==prior,"spin or light cache treated as pose input",i);
                    const u32 value=prior+0x1800+i;
                    m.WriteU32(address,value);
                    std::memcpy(saved,&value,4);
                }
            }
            if(step==2&&id==3)motion_reset();
            else motion_restore();
            check(!std::memcmp(before.data(),ram,ramBytes),"RAM changed after restore",id);
            motion_restore();
            check(!std::memcmp(before.data(),ram,ramBytes),"restore is not idempotent",id);
        }
    }
    motion_vehicles(m);
    check(!std::memcmp(before.data(),ram,ramBytes),"old pose applied after reset");
}

void secondary(){
    start(2);
    // Introducing a mirror and losing the opponent's rear wheel projection
    // must not reset the primary view or reuse a stale pose for the opponent.
    for(unsigned i=0;i<5;++i){
        const u32 x=(20+2*i)*unit;
        m.WriteU32(tick,200+2*i);
        m.WriteU32(car(0)+0xa0,x);
        m.WriteU32(car(1)+0xa0,x+unit);
        projection_tags::word(car(1)+0x344)=i==1;
        motion_frame(m);
        eye(0,x-follow);
        motion_vehicles(m);
        const u32 body=m.ReadU32(car(0)+0xa0);
        if(i)check(body<x,"secondary reset leaked into primary",i);
        check(m.ReadU32(view)+follow==body,"primary out of phase",i);
        const u32 opponent=m.ReadU32(car(1)+0xa0);
        if(i<=2)check(opponent==x+unit,"tagged or absent history used",i);
        if(i==4)check(opponent<x+unit,"opponent interpolation did not resume",i);
        motion_restore();
        if(!i)continue;
        eye(1,x+follow);
        motion_vehicles(m);
        const u32 mirror=m.ReadU32(car(0)+0xa0);
        check(mirror==(i==1?x:body),"new mirror used stale history",i);
        check(m.ReadU32(view)==mirror+follow,"mirror out of phase",i);
        motion_restore();
    }
}

void vehicle_axes(){
    start(1);
    // Switch p-drive2.log, Float 2849 and 2854. The simulation held each
    // slightly non-unit orientation for several ticks. Use its transpose
    // for the inverse, which the trace does not record separately.
    constexpr int sample[][9]={
        {39159,-96,-52701,-5841,65088,-4533,51983,7048,38730},
        {38736,-96,-53033,-5905,65088,-4500,52251,7048,38299}
    };
    constexpr u32 offsets[]={0xf0,0x1c4};
    double peak=0;
    int held[2]{},turn[2]{};
    for(unsigned step=0;step<13;++step){
        const unsigned which=step>=4&&step<9;
        const auto& raw=sample[which];
        const unsigned elapsed=step+(step!=0); // start with a double tick
        const int x=23952500+26900*int(elapsed);
        m.WriteU32(tick,3039+elapsed);
        m.WriteU32(car(0)+0xa0,x);
        int original[2][9];
        for(unsigned b=0;b<2;++b)for(unsigned j=0;j<9;++j){
            original[b][j]=raw[b?3*(j%3)+j/3:j];
            m.WriteU32(car(0)+offsets[b]+4*j,u32(original[b][j]));
        }
        motion_frame(m);
        eye(0,x-follow);
        motion_vehicles(m);
        if(step){
            int shown[2][9];
            for(unsigned b=0;b<2;++b){
                for(unsigned j=0;j<9;++j)shown[b][j]=int(m.ReadU32(car(0)+offsets[b]+4*j));
                for(unsigned r=0;r<3;++r)for(unsigned s=0;s<=r;++s){
                    double dot=0;
                    for(unsigned j=0;j<3;++j)dot+=double(shown[b][3*r+j])*shown[b][3*s+j];
                    const double error=std::abs(dot/unit/unit-(r==s?1.:0.));
                    peak=std::max(peak,error);
                    check(error<.00025,b?"inverse basis changed scale":"vehicle basis changed scale",step);
                }
            }
            for(unsigned j=0;j<9;++j)
                check(std::abs(shown[0][j]-shown[1][3*(j%3)+j/3])<=2,"inverse lost orientation",step);
            if(step==4||step==9)turn[which]=shown[0][0];
            else{
                if(!held[which])held[which]=shown[0][0];
                check(held[which]==shown[0][0],"unchanged vehicle basis drifted",step);
            }
        }
        motion_restore();
        for(unsigned b=0;b<2;++b)for(unsigned j=0;j<9;++j)
            check(int(m.ReadU32(car(0)+offsets[b]+4*j))==original[b][j],"physics basis changed",step);
    }
    for(int x:turn)check(held[1]<x&&x<held[0],"vehicle turn was not interpolated");
    std::printf("Vehicle and inverse peak orthogonality error %.6f\n",peak);
    motion_reset();
}

void shadow_heights(){
    {
        nfs4vita::presentation::ContactHeight height;
        int peak=0;
        for(int i=0;i<80;++i){
            const int y=(i&1)?-35400:-38600;
            const int offset=height.sample(y,i==0);
            if(i>=3)peak=std::max(peak,std::abs(y+offset+37000));
        }
        check(peak==0,"alternating clearance survived");
        check(!height.sample(0,false),"landing used stale contacts");
        int last=0,step=0;
        for(int i=0;i<6;++i){
            const int y=9000+height.sample(9000,false);
            check(y>=last&&y<=9000&&std::abs(y-last-step)<=1500,"clearance step jerk");
            step=y-last;last=y;
        }
        check(last==9000,"clearance stalled");
        check(!height.sample(-20000,true),"camera cut used stale contacts");
        check(!height.sample(-20000,false),"constant contact changed");
    }
    start(2);
    constexpr u32 physicsClock=0x8011f368;
#ifdef __vita__
    constexpr unsigned period=1001;
#else
    constexpr unsigned period=1000;
#endif
    constexpr int rise[]={4831,-3917};
    constexpr int wheelOffset[]={-37003,-36011,-39401,-38919};
    constexpr unsigned bytes=0x85c;
    u8 saved[2][bytes];
    int peakBefore=0,peakAfter=0;
    unsigned corrected[2]{},raw=0,doubles=0;
    unsigned last=0;
    for(unsigned frame=0;frame<720;++frame){
        // Include a duplicate tick, a clock wrap and a newly opened mirror.
        const unsigned t=frame==510?last:frame*64*period/60000;
        if(t-last==2)++doubles;
        last=t;
        const unsigned now=0xffffff80u+t;
        const int x=int(t)*unit/4;
        m.WriteU32(tick,t);
        m.WriteU32(physicsClock,now);
        for(unsigned i=0;i<2;++i){
            const u32 p=car(i);
            const int age=int((t+i)&1);
            const int y=int(t)*rise[i];
            m.WriteU32(p+0xa0,x+i*unit);
            m.WriteU32(p+0xa4,u32(y));
            m.WriteU32(p+0x9c,now-age);
            // Non-integral velocity tests truncation towards zero downhill.
            m.WriteU32(p+0xb0,u32(rise[i]*64+(i?-31:31)));
            for(unsigned w=0;w<4;++w)
                m.WriteU32(p+0x290+0x30*w,u32(y-age*rise[i]+wheelOffset[w]));
        }
        if(frame==300)m.WriteU16(camera+0x70,4);
        motion_frame(m);
        for(unsigned id=0;id<=(frame>=420?1u:0u);++id){
            eye(id,x-follow);
            const bool exact=!frame||frame==300||frame==510||(id&&frame==420);
            for(unsigned i=0;i<2;++i)
                std::memcpy(saved[i],m.mapped_span(car(i),bytes,false),bytes);
            motion_vehicles(m);
            for(unsigned i=0;i<2;++i){
                const u32 p=car(i);
                const int body=int(m.ReadU32(p+0xa4));
                if(exact)check(body==int(t)*rise[i],"raw shadow frame used old body",i);
                // Reproduce the final loop of Newton_CalcRealShadowCoordinates:
                // it adds the current tick's vertical travel to every contact.
                const int speed=int(m.ReadU32(p+0xb0));
                const int age=int(m.ReadU32(physicsClock)-m.ReadU32(p+0x9c));
                const int travel=(speed<0?(speed+63):speed)>>6;
                int before[4];
                for(unsigned w=0;w<4;++w){
                    before[w]=int(m.ReadU32(p+0x290+0x30*w))+age*travel;
                    m.WriteU32(p+0x1ec+12*w,u32(before[w]));
                }
                motion_shadow(m,p);
                for(unsigned w=0;w<4;++w){
                    const unsigned offset=0x1ec+12*w;
                    const int after=int(m.ReadU32(p+offset));
                    const int expected=body+wheelOffset[w];
                    if(exact)check(after==before[w],"raw view changed shadow",w);
                    if(after!=before[w])++corrected[i];
                    peakBefore=std::max(peakBefore,std::abs(before[w]-expected));
                    peakAfter=std::max(peakAfter,std::abs(after-expected));
                    // Contacts and prediction are rounded separately.
                    check(std::abs(after-expected)<=2,"shadow detached from displayed car",4*i+w);
                    // Only the four scratch Y coordinates survive restoration.
                    std::memcpy(saved[i]+offset,&after,4);
                }
            }
            if(exact)++raw;
            motion_restore();
            for(unsigned i=0;i<2;++i){
                motion_shadow(m,car(i));
                check(!std::memcmp(saved[i],m.mapped_span(car(i),bytes,false),bytes),
                      "shadow changed restored physics or reused a retired pose",i);
            }
        }
    }
    check(raw>=4&&doubles>30&&corrected[0]>1500&&corrected[1]>1500&&peakBefore>3000,
          "shadow test missed stale suspension contacts");
    std::printf("%.2f Hz shadow peak error in 16.16 units: %d before, %d after\n",
                60000./period,peakBefore,peakAfter);
    motion_reset();

    // A crest reaches the front axle first. A common correction used to
    // lift the rear of the shadow even with both rear contacts unchanged.
    start(1);
    const u32 p=car(0);
    m.WriteU32(p+0xb0,0);
    m.WriteU32(p+0xa4,0);
    int prior=0;
    for(int i=0;i<20;++i){
        m.WriteU32(tick,i);
        const int drop=i>=7?6000:0;
        for(unsigned w=0;w<4;++w)
            m.WriteU32(p+0x290+0x30*w,u32(wheelOffset[w]-(w<2?drop:0)));
        motion_frame(m);
        eye(0,-follow);
        motion_vehicles(m);
        for(unsigned w=0;w<4;++w)
            m.WriteU32(p+0x1ec+12*w,m.ReadU32(p+0x290+0x30*w));
        motion_shadow(m,p);
        const int shown=wheelOffset[0]-int(m.ReadU32(p+0x1ec));
        check(shown>=prior&&shown-prior<=2300,"front shadow jumped at crest",i);
        if(i>=14)check(shown==drop,"shadow did not settle on new grade",i);
        prior=shown;
        for(unsigned w=2;w<4;++w)
            check(int(m.ReadU32(p+0x1ec+12*w))==wheelOffset[w],"rear shadow moved early",i);
        motion_restore();
        for(unsigned w=0;w<4;++w)
            check(int(m.ReadU32(p+0x290+0x30*w))==wheelOffset[w]-(w<2?drop:0),
                  "crest altered wheel contact",i);
    }
    motion_reset();
}

void cuts(){
    start(1);
    unsigned interpolated=0;
    for(unsigned i=0;i<1100;++i){
        const u32 time=i*64/60;
        const int x=int(time)*71680+(i>=1065?32*unit:0);
        m.WriteU32(tick,time);
        m.WriteU32(car(0)+0xa0,x);
        if(i==990)m.WriteU16(camera+0x70,4);
        if(i==1050)m.WriteU32(camera,car(1));
        const bool cameraTag=i==1018,carTag=i==1034;
        projection_tags::word(view+8)=cameraTag;
        projection_tags::word(car(0)+0x848)=carTag;
        motion_frame(m);
        eye(0,x-follow);
        motion_vehicles(m);
        const int shown=int(m.ReadU32(car(0)+0xa0));
        check(std::abs(shown-int(m.ReadU32(view))-follow)<=1,"camera separated from vehicle",i);
        if(i==990||cameraTag||carTag||i==1050||i==1065)
            check(shown==x,"cut or tagged pose interpolated",i);
        if(shown!=x)++interpolated;
        motion_restore();
        check(int(m.ReadU32(car(0)+0xa0))==x,"physics position changed",i);
        check(projection_tags::word(view+8)==cameraTag&&projection_tags::word(car(0)+0x848)==carTag,
              "projection tag changed",i);
    }
    check(interpolated>900,"camera test ran without interpolation");
    motion_reset();
}
}

int main(){
    fleet();
    secondary();
    vehicle_axes();
    shadow_heights();
    cuts();
    std::puts("PASS portable motion, 16 cars, 4 views, RAM and wheel spin, 1100 frames with cuts and tags");
}
