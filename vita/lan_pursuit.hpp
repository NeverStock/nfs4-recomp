#pragma once
#include "lan_patrol.hpp"
#include "lan_spikes.hpp"
#include "lan_blockade.hpp"

namespace nfs4lan::pursuit {
using motion::Word;

// Ordinary Hot Pursuit. The driver owns the controls, the host owns
// penalties (even for the recipient, whose car pose normally isn't sent).
// Never put a controller, car or road pointer on the wire.
constexpr Word Tag=0x48503500u, End=1, Clock=0x8011f368, Arrests=0x8013d868;
constexpr Word Pull=1u<<26, Busted=1u<<27, Finished=1u<<28, Retired=1u<<29;
constexpr Word Terminal=Busted|Finished|Retired;
enum Field : unsigned { Flags, Timers, Since, Time, Fields };
enum Layout : unsigned { Header, Frame, RoadblockPhase, Belt, Cordon=Belt+spikes::Words,
                         Drivers=Cordon+blockade::Words, Words=Drivers+4*Fields };
struct Board : std::array<Word,Words> {
    Word* row(unsigned i){return data()+Drivers+i*Fields;}
    const Word* row(unsigned i)const{return data()+Drivers+i*Fields;}
    bool ended()const{return ((*this)[Header]&End)!=0;}
    bool valid(unsigned count,Word sections)const{
        if(((*this)[Header]&~End)!=Tag||!(*this)[Frame]||(*this)[Frame]>10000000||
           count<2||count>4||(*this)[RoadblockPhase]>2||!spikes::valid(data()+Belt,sections)||
           !blockade::valid(data()+Cordon,sections))return false;
        for(unsigned i=0;i<count;++i){
            const Word* p=row(i);
            const Word terminal=p[Flags]&Terminal;
            if((p[Flags]>>30)||(terminal&(terminal-1))||(p[Timers]&65535)>4096||
               ((p[Timers]>>16)&511)>320||(p[Timers]>>25)>15||p[Time]>0x7fffffffu||
               (terminal==Finished&&!p[Time]))return false;
        }
        return true;
    }
};

template<class Memory>
void capture(Memory& m,Word car,Word* p,bool retired){
    const Word ai=patrol::racer(m,car);
    auto read=[&](Word offset){return ai?m.ReadU32(ai+offset):0u;};
    const Word previous=p[Flags]&Terminal, result=m.ReadU32(car+0x390);
    Word flags=(read(0x18)&3)<<24;
    if(m.ReadU32(car+0x278))flags|=Pull;
    for(unsigned k=0;k<3;++k)flags|=std::min(255u,m.ReadU32(car+0x3a0+4*k))<<(8*k);
    if(previous==Busted||previous==Retired){
        flags|=previous;
    }else if(retired||result==3){
        flags|=retired?Retired:Busted;
        p[Time]=m.ReadU32(Clock)&0x7fffffffu;
    }else if(result==2&&m.ReadU32(car+0x364)&&m.ReadU32(car+0x364)<=0x7fffffffu){
        flags|=Finished;
        p[Time]=m.ReadU32(car+0x364);
    }
    p[Flags]=flags;
    p[Timers]=(flags&0x3000000?std::min(4096u,read(0x64)):0u)|
        (std::min(320u,m.ReadU32(car+0x274))<<16)|((read(0x78)&15)<<25);
    p[Since]=read(0x68);
}

template<class Memory>
void scores(Memory& m,Word stats,const Word* p){
    for(unsigned k=0;k<3;k++)m.WriteU32(stats+0x74+4*k,(p[Flags]>>(8*k))&255);
    if(p[Flags]&Terminal){
        m.WriteU32(stats+0x80,(p[Flags]&Finished)?2u:3u);
        m.WriteU32(stats+0x88,p[Time]);
    }
}
template<class Memory>
void apply(Memory& m,Word car,const Word* p,bool local){
    const Word ai=patrol::racer(m,car);
    const Word flags=p[Flags],kind=(flags>>24)&3;
    if(ai){
        m.WriteU32(ai+0x18,kind);
        m.WriteU32(ai+0x64,p[Timers]&65535);
        m.WriteU32(ai+0x68,p[Since]);
        m.WriteU32(ai+0x78,p[Timers]>>25);
        m.WriteU32(ai+0x7c,flags&255);
        m.WriteU32(ai+0x80,(flags>>8)&255);
    }
    if(local){
        // Same two fields as Hud_Perp_OverlayOn/Off, always the local view.
        m.WriteU32(0x8013f140,kind!=0);
        if(kind)m.WriteU32(0x8013f148,kind-1);
    }
    m.WriteU32(car+0x278,bool(flags&Pull));
    m.WriteU32(car+0x274,(p[Timers]>>16)&511);
    for(unsigned k=0;k<3;k++)m.WriteU32(car+0x3a0+4*k,(flags>>(8*k))&255);
    if(flags&(Busted|Retired)){
        if(m.ReadU32(car+0x390)!=3)m.WriteU32(car+0x354,m.ReadU32(Clock));
        m.WriteU32(car+0x390,3);
    }else if(flags&Finished){
        if(m.ReadU32(car+0x390)!=2)m.WriteU32(car+0x354,m.ReadU32(Clock));
        m.WriteU32(car+0x390,2);
        m.WriteU32(car+0x364,p[Time]);
    }else if(m.ReadU32(car+0x390)==3){
        m.WriteU32(car+0x390,0);
        m.WriteU32(car+0x3cc,0);
    }
    scores(m,car+0x34c,p);
}
}
