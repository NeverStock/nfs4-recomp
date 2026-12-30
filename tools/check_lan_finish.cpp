#include "../vita/lan_finish.hpp"
#include <cassert>
#include <map>

using namespace nfs4lan;
using race::Word;

struct Memory {
    std::map<Word,Word> words;
    Word ReadU32(Word a) const {
        assert(!(a&3)&&a>=0x80000000&&a<0x80200000);
        auto it=words.find(a);
        return it==words.end()?0:it->second;
    }
    void WriteU32(Word a,Word v){
        assert(!(a&3)&&a>=0x80000000&&a<0x80200000);
        words[a]=v;
    }
};

constexpr Word car(unsigned i){return 0x80150000+0x1000*i;}
constexpr Word stat(unsigned i){return 0x80110e08+0xa0*i;}

Memory grid(unsigned players,unsigned n,bool mission=false){
    Memory m;
    m.WriteU32(race::Setup,mission?1:0);
    m.WriteU32(race::Setup+0x1ac,mission?10:0);
    m.WriteU32(race::Setup+0x24,2);
    m.WriteU32(race::Setup+0x3c4,9);
    m.WriteU32(0x8013daec,n);
    for(unsigned i=0;i<9;++i){
        m.WriteU32(0x80110cc4+i*4,car(i));
        m.WriteU32(race::First+i*race::Stride+4,(i?2:1)|(mission?0x40:0));
        for(unsigned j=0;j<0xa0;j+=4){
            m.WriteU32(car(i)+0x34c+j,0xabc00000+i*256+j);
            m.WriteU32(stat(i)+j,0xdef00000+i*256+j);
        }
        m.WriteU32(car(i)+0x3cc,2);
        m.WriteU32(car(i)+0x3d0,i+1);
        m.WriteU32(car(i)+0x3d4,500);
        m.WriteU32(car(i)+0x388,0);
        m.WriteU32(car(i)+0x3b0,i<players?(mission?0x41:1):2);
        m.WriteU32(car(i)+0x3b8,i<players?(mission?0x305:0x105):0xb);
    }
    return m;
}

void copyResults(Memory& m){
    for(unsigned i=0;i<9;++i)
        for(unsigned j=0;j<0xa0;j+=4)m.WriteU32(stat(i)+j,m.ReadU32(car(i)+0x34c+j));
}

void checkTies(unsigned players,unsigned n,unsigned self){
    Memory m=grid(players,n);
    Memory wanted=m;
    // Every finish time equal. Check the same ranking for every host or
    // join perspective, including any AI, but never rank traffic.
    unsigned engine[9]={};
    unsigned index=1;
    for(unsigned seat=0;seat<n;++seat){
        engine[seat]=seat==self?0:index++;
        wanted.WriteU32(car(engine[seat])+0x3d0,seat+1);
    }
    finish::prepare(m,players,self);
    assert(m.words==wanted.words);
    copyResults(m);
    copyResults(wanted);
    for(unsigned seat=0;seat<n;++seat){
        const Word p=stat(engine[seat]);
        wanted.WriteU32(p+0x3c,seat+1);
        if(seat<players&&seat!=self){
            wanted.WriteU32(p+0x64,2);
            wanted.WriteU32(p+0x6c,0xb);
        }
    }
    finish::post(m,players,self);
    finish::post(m,players,self);
    assert(m.words==wanted.words);
}

void checkTimes(){
    Memory m=grid(4,7);
    m.WriteU32(race::Setup,1);
    m.WriteU32(race::Setup+0x14,1);
    m.WriteU32(car(0)+0x3d4,451);
    m.WriteU32(car(1)+0x3d4,452);
    m.WriteU32(car(2)+0x3d4,1);
    m.WriteU32(car(2)+0x3cc,3);
    m.WriteU32(car(3)+0x3d4,451);
    m.WriteU32(car(4)+0x3d4,0);
    m.WriteU32(car(5)+0x3d4,~0u);
    m.WriteU32(car(6)+0x3d4,450);
    // cleanup can also run without showing the summary
    copyResults(m);
    Memory wanted=m;
    const unsigned ranks[]={3,4,5,2,6,7,1};
    for(unsigned i=0;i<7;++i){
        wanted.WriteU32(stat(i)+0x3c,ranks[i]);
        wanted.WriteU32(stat(i)+0x84,ranks[i]);
        if(i&&i<4){
            wanted.WriteU32(stat(i)+0x64,2);
            wanted.WriteU32(stat(i)+0x6c,0x10b);
        }
    }
    finish::post(m,4,3);
    assert(m.words==wanted.words);
}

void checkMission(){
    Memory m=grid(4,4,true);
    m.WriteU32(car(0)+0x3d0,3);
    m.WriteU32(car(1)+0x3d0,1);
    m.WriteU32(car(2)+0x3d0,0);
    m.WriteU32(car(3)+0x3d0,0);
    Memory wanted=m;
    finish::prepare(m,4,1);
    assert(m.words==wanted.words);
    copyResults(m);
    copyResults(wanted);
    const unsigned order[]={2,1,3,4};
    for(unsigned i=0;i<4;++i){
        wanted.WriteU32(stat(i)+0x3c,order[i]);
        if(i){
            wanted.WriteU32(stat(i)+0x64,0x42);
            wanted.WriteU32(stat(i)+0x6c,0x20b);
        }
    }
    finish::post(m,4,1);
    assert(m.words==wanted.words);
}

void checkBadInputs(){
    auto unchanged=[](Memory m,unsigned count,unsigned self,bool post){
        auto original=m.words;
        finish::prepare(m,count,self);
        if(post)finish::post(m,count,self);
        assert(m.words==original);
    };
    const Memory good=grid(4,9);
    unchanged({},2,0,true);
    unchanged(good,1,0,true);
    unchanged(good,5,4,true);
    unchanged(good,4,4,true);
    for(Word bad:{0u,3u,10u,~0u}){
        Memory m=good;
        m.WriteU32(0x8013daec,bad);
        unchanged(m,4,3,true);
        m=good;
        m.WriteU32(race::Setup+0x3c4,bad);
        unchanged(m,4,3,true);
    }
    for(Word bad:{0u,car(1),car(8)+1,0x801ffffcu,0xfffffffcu}){
        Memory m=good;
        m.WriteU32(0x80110cc4+8*4,bad);
        unchanged(m,4,3,false);
    }
    Memory m=good;
    m.WriteU32(race::Setup+0x24,0);
    unchanged(m,4,3,false);
}

int main(){
    {
        Memory m;
        finish::Lap lap;
        const auto a=car(3);
        auto observe=[&](Word slice){
            m.WriteU32(a+4,slice);
            lap.observe(m,a,1086);
            return m.ReadU32(a+0x268);
        };
        assert(observe(1055)==1);
        m.WriteU32(a+0x268,0);
        assert(observe(2)==0&&observe(1084)==1);
        m.WriteU32(a+0x268,0);
        assert(observe(12)==0&&observe(435)==0&&observe(630)==0&&observe(1085)==0);
        m.WriteU32(a+0x264,1);
        assert(observe(1)==0&&observe(1085)==1);
        m.WriteU32(a+0x268,2);
        assert(observe(1075)==2);
    }

    for(unsigned players=2;players<=4;++players)
        for(unsigned n=players;n<=9;++n)
            for(unsigned self=0;self<players;++self)checkTies(players,n,self);
    checkTimes();
    checkMission();
    checkBadInputs();
}
