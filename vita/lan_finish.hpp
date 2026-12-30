#pragma once
#include "lan_setup.hpp"

namespace nfs4lan::finish {
using race::Word;
constexpr Word Racers=0x80110cc4, RacerCount=0x8013daec;
constexpr Word Stats=0x80110e08, Stride=0xa0;

// Cars_FindCurrentLap subtracts a crossing at the grid. Its reverse
// check only catches a car leaving slice zero. A collision correction can
// skip zero and send a car back across the line, scoring an entire lap.
// Slice +4 is the game's last sample in the direction of the race.
struct Lap {
    Word number=0,sector=0;
    template<class Memory>
    void observe(Memory& m,Word car,Word sections){
        if(!car||sections<64||sections>65535||m.ReadU32(car+0x390)>=2)return;
        const Word slice=m.ReadU32(car+4)&65535u;
        if(slice>=sections)return;
        const Word laps=m.ReadU32(car+0x264);
        if(laps!=number){number=laps;sector=0;}
        if(slice>=sections/4&&slice<sections/2)sector=1;
        if(sector==1&&slice>=sections/2&&slice<sections*3/4)sector=2;
        // Preserve any additional reverse crossings counted by the game.
        if(sector!=2&&slice>=sections*7/8&&!m.ReadU32(car+0x268))
            m.WriteU32(car+0x268,1);
    }
};

// Car_tStats is embedded at car+34c until Nfs2_CleanUpGameModule
// copies it to Stats. The live position at +3c belongs to the replay.
// The saved result, position and time at +80..88 belong to the race.
struct Row {
    Word address,score;
    unsigned seat;
};

template<class Memory>
void update(Memory& m,unsigned count,unsigned self,bool copied){
    if(count<2||count>4||self>=count)return;
    const Word total=m.ReadU32(race::Setup+0x3c4),n=m.ReadU32(RacerCount);
    if(total>race::Capacity||n>total||n<count)return;
    const bool mission=m.ReadU32(race::Setup)==1&&m.ReadU32(race::Setup+0x1ac)!=0;
    if(!copied&&(mission||m.ReadU32(race::Setup+0x24)!=2))return;

    Row rows[race::Capacity];
    for(unsigned i=0;i<n;++i){
        Word address=Stats+i*Stride;
        if(!copied){
            const Word car=m.ReadU32(Racers+i*4);
            if((car&3)||car<0x80010000||car>0x801ff600)return;
            address=car+0x34c;
            for(unsigned j=0;j<i;++j)
                if(rows[j].address==address)return;
        }
        // Preserve the mission's own scores and order. For races place
        // non-finishers behind all valid finish times. The engine puts
        // the local driver first in memory on every machine, so ties
        // must use the common lobby seat instead of this array index.
        Word score=m.ReadU32(address+(mission?0x84:0x88));
        if(mission){
            if(!score||score>n)score=~0u;
        }else if(m.ReadU32(address+0x80)!=2||!score||score>0x7fffffffu){
            score=~0u;
        }
        rows[i]={address,score,i==0?self:(i<=self?i-1:i)};
    }

    for(unsigned i=0;i<n;++i){
        const Row& a=rows[i];
        Word rank=1;
        for(unsigned j=0;j<n;++j){
            const Row& b=rows[j];
            if(b.score<a.score||(b.score==a.score&&b.seat<a.seat))++rank;
        }
        if(!mission)m.WriteU32(a.address+0x84,rank);
        if(!copied)continue;
        // The FE indexes an n-element array by position-1, then uses
        // the human flag to index two local profile/record slots.
        m.WriteU32(a.address+0x3c,rank);
        if(i==0||i>=count)continue;
        const Word type=m.ReadU32(race::First+i*race::Stride+4);
        const Word flags=m.ReadU32(a.address+0x6c);
        const Word pursuit=!mission&&m.ReadU32(race::Setup+0x14)?0x100u:0u;
        m.WriteU32(a.address+0x64,(type&0x40)|2u);
        m.WriteU32(a.address+0x6c,(flags&~0x104u)|0xbu|pursuit);
    }
}

template<class Memory>
void prepare(Memory& m,unsigned count,unsigned self){
    update(m,count,self,false);
}
template<class Memory>
void post(Memory& m,unsigned count,unsigned self){
    update(m,count,self,true);
}
}
