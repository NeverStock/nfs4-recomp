#pragma once
#include "lan_motion.hpp"

namespace nfs4lan::traffic {
using namespace motion;

// Only a civilian's host-to-guest snapshot uses the spare input and
// contact fields below. Keep the LAN 5 packet size and the normal car
// validator, including its bounds on the matrix and damage values.
constexpr Word Tag=0x74000000, Section=0xffff, Active=1u<<16, Hidden=1u<<17;
constexpr Word Reverse=1u<<18, DesiredReverse=1u<<19, Colour=7u<<20, Lights=1u<<23;
constexpr Word Identity=Active|Hidden|Reverse|Colour;
constexpr Word Sections=0x8013dabc, Road=0x8013dab4;
inline bool tagged(Word input){return (input&0xff000000u)==Tag;}
inline Word colour(Word input){return (input&Colour)>>20;}

// The host is present in every datagram whereas the traffic slots rotate.
// Advance their shared playback time once per input tick, never per packet.
struct Clock {
    double time=-1,buffer=2;
    bool advance(Word frame){
        if(!frame)return false;
        const double lag=frame-time;
        if(time<0||lag>8){
            // A backlog this large can evict the entire interpolation window.
            // Resume one tick behind the host instead of replaying old data.
            time=double(frame)-1;
            buffer=2;
            return true;
        }
        // Smooth persistent differences in simulation rate without speeding
        // up or braking every time a packet arrives in a burst.
        buffer+=(lag-buffer)*0.08;
        const double error=buffer-std::clamp(buffer,1.,2.5);
        const double rate=std::clamp(1.+0.15*error,0.45,1.45);
        // Four missed deliveries fit at normal speed. Beyond that, coast
        // toward a bounded lead rather than hitting an abrupt hard stop.
        const double remaining=std::max(0.,lag+5.);
        time+=std::min(rate,remaining/3.);
        return false;
    }
};

template<class Memory>
void capture(Memory& m,Word car,State& s){
    const Word flags=m.ReadU32(car+0x570);
    const Word palette=m.ReadU8(car+0x840)&7u;
    const Word info=Tag|(m.ReadU32(car+8)&Section)|
        (m.ReadU8(car+0x91)?Active:0)|(flags&4?Hidden:0)|(flags&16?Lights:0)|
        (m.ReadU32(car+0x550)==~0u?Reverse:0)|(m.ReadU32(car+0x554)==~0u?DesiredReverse:0)|
        (std::min(palette,2u)<<20);
    // No human can own a traffic slot, so its impact serial can mark
    // changes of identity. A dropped hide packet must not connect lives.
    if((info^s[Input])&Identity)s[Impact]=(s[Impact]+1)%10000000u;
    s[Input]=info;
    s[Strength]=m.ReadU32(car+0x564);
    s[OtherStrength]=m.ReadU32(car+0x55c);
    s[Point]=m.ReadU32(car+0x558);
    s[Point+1]=m.ReadU32(car+0x718);
    s[Point+2]=m.ReadU32(car+0x574);
    if(!(info&Active)){
        // During removal the engine can clear the transform. Deliver
        // the hide transition even before the next valid transform.
        const Word frame=s[Frame],serial=s[Impact];
        s={};s[Frame]=frame;s[Impact]=serial;s[Input]=info;
        for(unsigned k=0;k<3;k++)s[Axes+4*k]=65536;
    }
}
// Older LAN 5 hosts also advanced the serial for a lamp switch or a
// requested direction change. Preserve continuity only for one such event.
inline bool cosmeticChange(const State& last,const State& next){
    const Word diff=last[Input]^next[Input];
    return (diff&(Lights|DesiredReverse))&&!(diff&Identity)&&
        next[Impact]==(last[Impact]+1)%10000000u;
}
inline bool valid(const State& s,Word sections){
    if(!tagged(s[Input])||colour(s[Input])>2||s[Result]||s[Partner])return false;
    if(!(s[Input]&Active))return true;
    if(sections==0||sections>32767||(s[Input]&Section)>=sections)return false;
    for(unsigned k=Strength;k<=Point+2;k++)
        if(std::abs(int64_t(int32_t(s[k])))>256*65536)return false;
    return true;
}

template<class Memory>
void half(Memory& m,Word address,Word value){
    m.WriteU8(address,std::uint8_t(value));
    m.WriteU8(address+1,std::uint8_t(value>>8));
}

template<class Memory>
void place(Memory& m,Word car,Word section,bool spawn){
    const Word old=m.ReadU32(car+8)&Section;
    if(old==section&&!spawn)return;
    half(m,car+8,section);
    // Match BWorldSm_SetSlice. Rebuild track-relative caches from
    // local data only. No road, AI or palette pointers cross the wire.
    const Word road=m.ReadU32(Road);
    if(road>=0x80010000&&road<=0x801fffe0-32*section){
        m.WriteU32(car+0x60,0xff000000u);
        m.WriteU32(car+0x80,0);m.WriteU32(car+0x88,0);
        half(m,car+0xc,0);
        m.WriteU32(car+0x7c,0x01fe00ffu|(Word(m.ReadU8(road+32*section+0x1c))<<8));
    }
    if(spawn||old>section+4||section>old+4){
        half(m,car+6,section);
        for(unsigned k=0;k<9;k++)m.WriteU32(car+0x1c4+4*k,m.ReadU32(car+0xf0+4*k));
    }
}

template<class Memory>
void apply(Memory& m,Word car,const State* pose){
    const Word info=pose?(*pose)[Input]:Hidden;
    const bool active=(info&Active)!=0,spawn=!m.ReadU8(car+0x91);
    m.WriteU8(car+0x91,active);
    m.WriteU32(car+0x570,(m.ReadU32(car+0x570)&~20u)|(info&Hidden?4u:0u)|(info&Lights?16u:0u));
    if(!active){
        effects::controls(m,car,nullptr);
        return;
    }
    const State& s=*pose;
    s.write(m,car);
    place(m,car,info&Section,spawn);
    m.WriteU32(car+0x550,info&Reverse?~0u:1u);
    m.WriteU32(car+0x554,info&DesiredReverse?~0u:1u);
    m.WriteU32(car+0x564,s[Strength]);
    m.WriteU32(car+0x568,Word(std::abs(int32_t(s[Strength]))));
    m.WriteU32(car+0x55c,s[OtherStrength]);
    m.WriteU32(car+0x558,s[Point]);
    m.WriteU32(car+0x718,s[Point+1]);
    m.WriteU32(car+0x574,s[Point+2]);
    effects::apply(m,car,&s[Effects]);
}

// A network tick contains two physics steps. Cache both poses so local
// gravity, barriers and level-of-detail changes cannot move a remote car.
template<class Memory>
void advance(Memory& m,Word car,const History& history,double time,State& displayed,State& halfPose){
    State end{};
    const bool damped=(m.ReadU32(0x801144a4+0x38)&4)!=0;
    // Allow one extra missing tick for the rotating traffic slots. Holding
    // the last predicted endpoint avoids rewinding to an older packet.
    constexpr double limit=6;
    if(history.size&&time>=history.at(0)[Frame]){
        time=std::min(time,history.newest()[Frame]+limit);
        history.sampleAt(end,time,limit);
        // A late spawn may have only one snapshot. Until the next one
        // arrives the transmitted velocity is the only available tangent.
        if(history.size==1&&time>end[Frame]&&(end[Input]&Active)){
            for(unsigned k=0;k<3;++k){
                const double delta=int32_t(end[Velocity+k])/(damped&&k!=1?40.:32.);
                const double pos=int32_t(end[Position+k])+delta*(time-end[Frame]);
                end[Position+k]=Word(int32_t(std::clamp(pos,-2147483648.,2147483647.)));
            }
        }
    }
    if(!(end[Input]&Active)||!(displayed[Input]&Active)){
        // A new life becomes visible on its host frame. Do not animate
        // across a despawn, a teleport or a break in the receive history.
        halfPose=end;
        apply(m,car,end[Frame]?&end:nullptr);
    }else{
        apply(m,car,&displayed);
        History::interpolate(halfPose,displayed,end,0.5);
        // Keep the current section and flags until the endpoint is reached.
        halfPose[Input]=displayed[Input];
    }
    displayed=end;
}
}

