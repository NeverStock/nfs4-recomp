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
    cuts();
    std::puts("PASS portable motion, 16 cars, 4 views, RAM and wheel spin, 1100 frames with cuts and tags");
}
