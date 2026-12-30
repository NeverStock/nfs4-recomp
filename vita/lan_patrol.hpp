#pragma once
#include "lan_traffic.hpp"

namespace nfs4lan::patrol {
using namespace motion;

// AIHigh_StartUp indexes the controller table by the local Car_tObj
// number. Neither this number nor a controller address identifies a
// player on another machine. BTC uses different controller layouts.
constexpr Word Controllers=0x8010d994, Cop=0x80055924, Human=0x80055898, Opponent=0x800558c8;
constexpr unsigned Cars=9, Chasers=6;
inline bool address(Word p,Word bytes){
    return !(p&3u)&&p>=0x80010000u&&p<=0x80200000u-bytes;
}
template<class Memory>
Word controller(Memory& m,Word car){
    if(!address(car,0x8c8))return 0;
    const Word index=m.ReadU32(car+0x254);
    if(index>=Cars)return 0;
    const Word ai=m.ReadU32(Controllers+4*index);
    return address(ai,0xc0)&&m.ReadU32(ai)==car?ai:0;
}
template<class Memory>
Word officer(Memory& m,Word car){
    const Word ai=controller(m,car);
    return ai&&m.ReadU32(ai+0x14)==Cop&&(m.ReadU32(car+0x260)&0x20)&&
        m.ReadU32(ai+0x18)<2&&m.ReadU32(ai+0x1c)<Chasers?ai:0;
}
template<class Memory>
Word racer(Memory& m,Word car){
    const Word ai=controller(m,car);
    if(!ai||!(m.ReadU32(car+0x260)&0xc))return 0;
    const Word type=m.ReadU32(ai+0x14);
    return type==Human||type==Opponent?ai:0;
}
template<class Memory>
Word chasedCar(Memory& m,Word car){
    const Word ai=officer(m,car);
    if(!ai)return 0;
    const Word player=m.ReadU32(ai+0x58);
    if(!address(player,0xb0))return 0;
    const Word victim=m.ReadU32(player);
    return racer(m,victim)==player?victim:0;
}

// AddChaser and RemoveChaser update two inverse lists and two counts.
// Rebuild from checked local links after a reassignment. This also
// handles two patrols swapping targets on different network ticks.
template<class Memory>
void rebuild(Memory& m,Word player){
    struct Entry { Word number, index, rank; };
    Entry list[Chasers];
    unsigned count=0, used=0, types[2]{};
    for(Word i=0;i<Cars;++i){
        const Word ai=m.ReadU32(Controllers+4*i);
        if(!address(ai,0x6c)||m.ReadU32(ai+0x14)!=Cop||m.ReadU32(ai+0x58)!=player)continue;
        const Word car=m.ReadU32(ai);
        if(officer(m,car)!=ai||m.ReadU32(car+0x254)!=i)continue;
        const Word number=m.ReadU32(ai+0x1c);
        if(used&(1u<<number))continue;
        used|=1u<<number;
        const Word rank=m.ReadU32(ai+0x60);
        unsigned row=count++;
        while(row&&list[row-1].rank>rank){list[row]=list[row-1];--row;}
        list[row]={number,i,rank};
        ++types[m.ReadU32(ai+0x18)];
    }
    for(unsigned j=0;j<Chasers;++j){
        m.WriteU32(player+0x1c+8*j,j<count?list[j].number:~0u);
        m.WriteU32(player+0x20+8*j,j<count?list[j].index:~0u);
        if(!(used&(1u<<j)))m.WriteU32(player+0x4c+4*j,~0u);
    }
    for(unsigned j=0;j<count;++j)m.WriteU32(player+0x4c+4*list[j].number,j);
    m.WriteU32(player+0x70,types[0]);
    m.WriteU32(player+0x74,types[1]);
}
template<class Memory>
void assign(Memory& m,Word ai,Word player,Word rank){
    const Word previous=m.ReadU32(ai+0x58);
    if(previous==player&&m.ReadU32(ai+0x60)==rank){
        if(!player)return;
        const Word number=m.ReadU32(ai+0x1c),row=m.ReadU32(player+0x4c+4*number);
        if(row<Chasers&&m.ReadU32(player+0x1c+8*row)==number&&
           m.ReadU32(player+0x20+8*row)==m.ReadU32(m.ReadU32(ai)+0x254))return;
    }
    m.WriteU32(ai+0x58,player);
    m.WriteU32(ai+0x60,rank);
    if(previous!=player&&address(previous,0xb0)&&racer(m,m.ReadU32(previous))==previous)
        rebuild(m,previous);
    if(player)rebuild(m,player);
}

// Reuse the traffic motion fields and replace its paint index with
// patrol flags. Progress is unused for a car outside the race standings.
constexpr Word Tag=0xa0000000u, Available=1u<<20, Idle=1u<<21, Offroad=1u<<22;
inline unsigned target(const State& s){return (s[Input]>>24)&15u;}

template<class Memory>
void capture(Memory& m,Word car,State& s,unsigned destination){
    const Word old=s[Input],serial=s[Impact];
    traffic::capture(m,car,s);
    // Hiding a patrol briefly clears the transform but does not always
    // switch off its siren. Keep the host's actual switch state.
    if(m.ReadU32(car+0x570)&2)s[Effects+effects::Lamps]|=effects::Siren;
    const Word ai=officer(m,car),flags=m.ReadU32(car+0x260);
    if(!ai||!(s[Input]&traffic::Active)||destination>Cars)destination=0;
    const Word info=Tag|(destination<<24)|(s[Input]&0x00ffffffu&~traffic::Colour)|
        (m.ReadU32(car+0x570)&8?Available:0)|(flags&0x400?Idle:0)|(flags&0x800?Offroad:0);
    const Word a=old&traffic::Section,b=info&traffic::Section;
    const Word gap=a>b?a-b:b-a,sections=m.ReadU32(traffic::Sections);
    const bool moved=gap>4&&(sections<=gap||sections-gap>4);
    const bool changed=((old^info)&(0xff000000u|traffic::Active|traffic::Hidden|
        traffic::Reverse|Idle|Offroad))!=0;
    s[Input]=info;
    s[Impact]=moved||changed?(serial+1)%10000000u:serial;
    // The native chase state caches the last position in its formation.
    const Word rank=destination?m.ReadU32(ai+0x60):0;
    s[Progress]=ai?m.ReadU32(ai+8)|(m.ReadU32(ai+0x20)<<4)|
        ((rank<Chasers?rank:0)<<8):0;
    std::fill_n(&s[Finish],Result-Finish+1,0u);
    s[Partner]=0;
}
inline bool valid(const State& s,Word sections,unsigned total){
    const Word mode=s[Progress];
    if((s[Input]&0xf0000000u)!=Tag||total>Cars||target(s)>total||
       (target(s)&&!(s[Input]&traffic::Active))||
       (mode&15)>10||((mode>>4)&15)>4||(mode>>8)>=Chasers)return false;
    State motion=s;
    motion[Input]=traffic::Tag|(s[Input]&0x00ffffffu&~traffic::Colour);
    return traffic::valid(motion,sections);
}
template<class Memory>
void apply(Memory& m,Word car,const State* pose,Word targetCar){
    const Word ai=officer(m,car);
    if(!ai)return;
    const Word info=pose?(*pose)[Input]:0,mode=pose?(*pose)[Progress]:0;
    const Word player=pose&&target(*pose)&&(info&traffic::Active)?racer(m,targetCar):0;
    assign(m,ai,player,player?mode>>8:0);
    m.WriteU32(ai+8,mode&15);
    m.WriteU32(ai+0x20,(mode>>4)&15);
    m.WriteU32(car+0x260,(m.ReadU32(car+0x260)&~0xc00u)|
        (info&Idle?0x400u:0u)|(info&Offroad?0x800u:0u));
    m.WriteU32(car+0x570,(m.ReadU32(car+0x570)&~8u)|(info&Available?8u:0u));
    traffic::apply(m,car,pose);
    if(pose&&!(info&traffic::Active)&&((*pose)[Effects+effects::Lamps]&effects::Siren))
        m.WriteU32(car+0x570,m.ReadU32(car+0x570)|2u);
}
}
