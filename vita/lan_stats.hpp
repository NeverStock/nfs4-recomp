#pragma once
#include <algorithm>
#include <cstdint>

namespace nfs4lan::stats {
using Word=std::uint32_t;
constexpr unsigned Words=5, Stages=10;
constexpr Word Setup=0x801144a4, HudCount=0x8013ec74, HudRows=0x80121eb0;
constexpr Word Cop=1u<<31, PullOver=1u<<30;

// AIHigh_BTC_HumanCop::NewStage runs once per officer. The front end
// expects the number of stages entered, not the number of calls. Use
// the lead officer and transmit a bounded mission clock, never pointers.
constexpr Word Officers=0x8010d994, Humans=0x80110d0c;
constexpr Word HasClock=0x80000000;
inline bool validClock(Word x){
    return (x&0xfff00000)==HasClock&&((x>>16)&15)<=Stages&&(x&65535)<=33023;
}
template<class Memory>
Word missionClock(Memory& m,unsigned count,Word received){
    if(m.ReadU32(Setup)!=1||m.ReadU32(Setup+0x1ac)!=Stages)return 0;
    Word clock=0;
    for(unsigned i=0;i<count;++i){
        const Word cop=m.ReadU32(Officers+4*i);
        if((cop&3)||cop<0x80010000||cop>0x801fff70||
           m.ReadU32(cop)!=m.ReadU32(Humans+4*i)||m.ReadU32(cop+0x1c)!=i)continue;
        const Word index=m.ReadU32(cop+0x64);
        if(index>Stages)continue;
        if(!i){
            const auto timer=std::clamp(int(std::int32_t(m.ReadU32(cop+0x70))),-256,32767);
            clock=HasClock|(index<<16)|Word(timer+256);
            m.WriteU32(Setup+0x1b4,index+1);
        }
        // Advance/expire through the normal AI code. Never jump the
        // mission index past its car, pursuit target or cutscene setup.
        const Word source=received?received:clock;
        if(source&&validClock(source)&&((source>>16)&15)==index&&m.ReadU32(cop+0x58)){
            const int time=int(source&65535)-256;
            const auto local=int(std::int32_t(m.ReadU32(cop+0x70)));
            if(std::int64_t(local)-time>3||std::int64_t(time)-local>3)m.WriteU32(cop+0x70,Word(time));
        }
    }
    return clock;
}

// The BTC overlay has exactly two local screen slots, each with ten
// { name[8], elapsed, caught } rows. Never index it by the LAN slot.
template<class Memory>
unsigned count(Memory& m,unsigned player){
    if(player>=2)return 0;
    return std::min<unsigned>(m.ReadU8(HudCount+2*player),Stages);
}
inline Word stage(const Word* data,unsigned i){
    return (data[i/2]>>(15*(i%2)))&0x7fffu;
}

// HP racers send three counters. Be The Cop drivers send a contiguous
// mission history instead. Zero is unused, one is an escape and larger
// values are the arrest time in native ticks plus two.
inline bool valid(const Word* data){
    if(!(data[0]&Cop)){
        if(data[0]&~(PullOver|0xffffffu))return false;
        for(unsigned i=1;i<Words;++i)if(data[i])return false;
        return true;
    }
    for(unsigned i=1;i<Words;++i)if(data[i]&(Cop|PullOver))return false;
    bool end=false;
    for(unsigned i=0;i<Stages;++i){
        if(!stage(data,i))end=true;
        else if(end)return false;
    }
    return true;
}

template<class Memory>
void capture(Memory& m,Word car,Word* out){
    std::fill_n(out,Words,0u);
    if(m.ReadU32(Setup)!=1)return;
    if(m.ReadU32(car+0x278)==1)out[0]|=PullOver;
    if(!(m.ReadU32(car+0x260)&0x200)){
        for(unsigned i=0;i<3;++i)
            out[0]|=std::min<Word>(m.ReadU32(car+0x3a0+i*4),255)<<(8*i);
        return;
    }
    out[0]|=Cop;
    const Word player=m.ReadU32(car+0x258);
    const unsigned n=count(m,player);
    for(unsigned i=0;i<n;++i){
        const Word row=HudRows+player*0xa0+i*16;
        const Word value=m.ReadU32(row+12)?std::min<Word>(m.ReadU32(row+8),32765)+2:1;
        out[i/2]|=value<<(15*(i%2));
    }
}

template<class Memory>
void mission(Memory& m,Word player,const Word* data){
    if(player>=2)return;
    const unsigned old=count(m,player);
    unsigned n=0;
    for(;n<Stages;++n){
        const Word value=stage(data,n);
        if(!value)break;
        const Word row=HudRows+player*0xa0+n*16;
        // Keep the native target name when available. A remote arrest
        // can arrive before its local overlay has run.
        if(n>=old)m.WriteU8(row,0);
        m.WriteU32(row+8,value>1?value-2:0);
        m.WriteU32(row+12,value>1);
    }
    m.WriteU8(HudCount+2*player,std::uint8_t(n));
    m.WriteU8(HudCount+2*player+1,0);
}

// Hud_BTCStats expects either of two local views, even in its final
// summary. Borrow the first view for just the draw call, reusing the
// local mission's target names. Restore both the licence and row bytes.
struct MissionPage {
    static constexpr Word Name=Setup+0x3d4+0x5c;
    Word rows[Stages*4]{}, counters=0, first=0, second=0;
    bool active=false;
    template<class Memory>
    void begin(Memory& m,unsigned seat,const Word* data){
        if(active||seat>=4||!(data[0]&Cop)||!stage(data,0))return;
        active=true;
        counters=m.ReadU32(HudCount);
        first=m.ReadU32(Name);second=m.ReadU32(Name+4);
        for(unsigned i=0;i<Stages*4;++i)rows[i]=m.ReadU32(HudRows+4*i);
        mission(m,0,data);
        const char label[]={'L','A','N',' ',char('1'+seat),0};
        for(unsigned i=0;i<sizeof(label);++i)m.WriteU8(Name+i,std::uint8_t(label[i]));
    }
    template<class Memory>
    void end(Memory& m){
        if(!active)return;
        m.WriteU32(HudCount,counters);
        m.WriteU32(Name,first);m.WriteU32(Name+4,second);
        for(unsigned i=0;i<Stages*4;++i)m.WriteU32(HudRows+4*i,rows[i]);
        active=false;
    }
};

template<class Memory>
void apply(Memory& m,Word car,const Word* data){
    if(m.ReadU32(Setup)==1){
        const bool cop=(m.ReadU32(car+0x260)&0x200)!=0;
        if(cop!=bool(data[0]&Cop))return;
        m.WriteU32(car+0x278,(data[0]&PullOver)!=0);
        if(cop)mission(m,m.ReadU32(car+0x258),data);
        else for(unsigned i=0;i<3;++i){
            const Word value=(data[0]>>(8*i))&255;
            m.WriteU32(car+0x3a0+i*4,value);
            m.WriteU32(car+0x3c0+i*4,value);
        }
    }
    // Stats_TrackEndGame may already have frozen a locally estimated
    // result. Refresh its per-car copy after applying the owner's finish
    // and damage. The finishing order is calculated over the whole grid.
    const Word result=m.ReadU32(car+0x390);
    if(result!=2&&result!=3)return;
    m.WriteU32(car+0x3cc,result);
    Word damage=0;
    for(unsigned i=0;i<10;++i)damage+=m.ReadU32(car+0x218+4*i);
    m.WriteU32(car+0x3bc,damage);
    if(result!=2)return;
    m.WriteU32(car+0x3d4,m.ReadU32(car+0x364));
    const Word laps=std::min<Word>(m.ReadU32(Setup+4),4);
    Word best=0;
    for(unsigned i=0;i<laps;++i){
        const Word lap=m.ReadU32(car+0x368+i*4);
        m.WriteU32(car+0x3d8+i*4,lap);
        if(lap&&(!best||lap<best))best=lap;
    }
    m.WriteU32(car+0x3e8,best);
}
}
