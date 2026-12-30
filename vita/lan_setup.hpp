#pragma once
#include <algorithm>
#include <cstdint>

namespace nfs4lan::race {
using Word=std::uint32_t;
constexpr Word Setup=0x801144a4, First=Setup+0x3d4, Stride=0xb4;
// Both the car pointer tables and the setup stream end after nine cars.
// The next word is the first entry of the input mapping table.
constexpr unsigned Capacity=9, AiWords=6;
static_assert(First+Capacity*Stride==0x80114ecc);

// Front_BuildStream produces a list of id/value pairs. Exchange its
// decoded scalars, never a copy of the FE object, user profile, or pad
// bindings. Each offer contains the selected driver and a bounded CPU
// grid. Only the host's rules, mission and CPU grid are installed.
enum Field : unsigned {
    Model, Paint, Track, Conditions, Seed, Mode, Laps, Difficulty,
    Traffic, Police, DrivingSide, Damage, Stages, Mission, Rules,
    Driver, Equipment, Trim, Alternate, Count, Grid,
    Words=Grid+AiWords*(Capacity-1)
};
enum Ai : unsigned { Vehicle, Kind, Colour, Reflection, Details, Identity };
inline bool policeModel(Word id){return id==22||(id>=24&&id<=27);}
inline bool playable(Word id){
    // US FECARS.CAR skips the Australian-only cars and the X375.
    return id<=1||(id>=4&&id<=16)||(id>=18&&id<=20)||policeModel(id)||id==28;
}
inline bool valid(const Word* s){
    if(!playable(s[Model])||s[Paint]>0x0fffffffu||s[Count]>=Capacity||
       (s[Track]!=0&&(s[Track]<2||s[Track]>10))||s[Conditions]>15||
       s[Seed]>65535||!s[Laps]||s[Laps]>4||s[Difficulty]>2||
       s[Traffic]>2||s[Police]>1||s[DrivingSide]>1||s[Damage]>2||
       s[Rules]>255||s[Driver]>0x7ff||s[Equipment]>31||s[Trim]>0xffffff||
       s[Alternate]>0xffffff)return false;
    if(s[Mode]!=0&&s[Mode]!=1&&s[Mode]!=2&&s[Mode]!=6)return false;
    // Both editions of HPURS.MIS have six ten-stage missions. The engine
    // subsequently indexes that file using these two integers.
    if(s[Stages]){
        if(s[Mode]!=1||s[Stages]!=10||s[Mission]%10||s[Mission]>50)return false;
    }else if(s[Mission])return false;
    for(unsigned i=0;i<s[Count];++i){
        const Word* a=s+Grid+AiWords*i;
        const Word type=a[Kind],model=a[Vehicle];
        if(type==2){if(!playable(model))return false;}
        else if(type==4){if(model<29||model>49)return false;}
        else if(type==8||type==16){if(!policeModel(model))return false;}
        else return false;
        if(a[Colour]>0xfffffffu||a[Reflection]>0xffffff||a[Details]>0x7fffff||
           (a[Identity]&255)>14||((a[Identity]>>8)&255)>14||
           a[Identity]>>16>Capacity)return false;
    }
    return true;
}

template<class Memory>
bool capture(Memory& m,Word* s){
    std::fill_n(s,Words,0u);
    const Word players=m.ReadU32(Setup+0x3c8),total=m.ReadU32(Setup+0x3c4);
    if(players!=1||total>Capacity)return false;
    s[Mode]=m.ReadU32(Setup);
    s[Laps]=m.ReadU32(Setup+4);
    if(!s[Laps])s[Laps]=2;
    s[Track]=m.ReadU32(Setup+0x3c)&15u;
    s[Conditions]=(m.ReadU32(Setup+0x30)&1)|((m.ReadU32(Setup+0x2c)&1)<<1)|
        ((m.ReadU32(Setup+0x48)&1)<<2)|((m.ReadU32(Setup+0x54)&1)<<3);
    s[Seed]=m.ReadU32(Setup+0x58)&65535u;
    s[Difficulty]=m.ReadU32(Setup+8);
    s[Traffic]=m.ReadU32(Setup+0x18);
    s[Police]=m.ReadU32(Setup+0x14);
    s[DrivingSide]=m.ReadU32(Setup+0x34);
    s[Damage]=m.ReadU32(Setup+0x50);
    s[Stages]=m.ReadU32(Setup+0x1ac);
    s[Mission]=m.ReadU32(Setup+0x1b0);
    s[Rules]=m.ReadU32(Setup+0x20);
    auto colour=[&](Word p){
        return (m.ReadU32(p+0x94)&0xffffff)|((m.ReadU32(p+0xc)&15)<<24);
    };
    auto upgrades=[&](Word p){
        return (m.ReadU32(p+0x44)&1)|((m.ReadU32(p+0x40)&1)<<1)|
            ((m.ReadU32(p+0x3c)&1)<<2);
    };
    s[Model]=m.ReadU32(First);
    s[Paint]=colour(First);
    s[Driver]=m.ReadU8(First+8)|((m.ReadU32(First+0x18)&1)<<8)|
        ((m.ReadU32(First+0x1c)&1)<<9)|((m.ReadU32(First+0x20)&1)<<10);
    s[Equipment]=upgrades(First)|((m.ReadU32(First+0x30)&1)<<3)|
        ((m.ReadU32(First+0x48)&1)<<4);
    s[Trim]=m.ReadU8(First+0x9c)|(Word(m.ReadU8(First+0xa0))<<8)|
        (Word(m.ReadU8(First+0x38))<<16);
    s[Alternate]=m.ReadU32(First+0x98)&0xffffff;
    for(unsigned i=1;i<total;++i){
        const Word p=First+Stride*i;
        Word* a=s+Grid+AiWords*s[Count]++;
        a[Vehicle]=m.ReadU32(p);
        a[Kind]=m.ReadU32(p+4);
        a[Colour]=colour(p);
        a[Reflection]=m.ReadU32(p+0x98)&0xffffff;
        a[Details]=m.ReadU8(p+0x9c)|(Word(m.ReadU8(p+0xa0))<<8)|
            (upgrades(p)<<16)|((m.ReadU32(p+0x14)&1)<<19)|((m.ReadU32(p+8)&1)<<20);
        a[Identity]=m.ReadU8(p+0x50)|(Word(m.ReadU8(p+0x58))<<8)|
            (Word(m.ReadU8(p+0x54))<<16);
    }
    return valid(s);
}

template<class Memory>
bool install(Memory& m,const Word* const* settings,unsigned count,unsigned self){
    if(count<2||count>4||self>=count)return false;
    for(unsigned i=0;i<count;++i)if(!valid(settings[i]))return false;
    const Word* host=settings[0];
    const Word flags=host[Conditions];
    m.WriteU32(Setup,host[Mode]);
    m.WriteU32(Setup+4,host[Laps]);
    m.WriteU32(Setup+8,host[Difficulty]);
    m.WriteU32(Setup+0xc,0); // one local view, even in a four-driver session
    m.WriteU32(Setup+0x20,host[Rules]);
    m.WriteU32(Setup+0x2c,(flags>>1)&1);
    m.WriteU32(Setup+0x30,flags&1);
    m.WriteU32(Setup+0x34,host[DrivingSide]);
    m.WriteU32(Setup+0x3c,(m.ReadU32(Setup+0x3c)&~15u)|host[Track]);
    m.WriteU32(Setup+0x48,(flags>>2)&1);
    m.WriteU32(Setup+0x50,host[Damage]);
    m.WriteU32(Setup+0x54,(flags>>3)&1);
    m.WriteU32(Setup+0x58,host[Seed]);
    m.WriteU32(Setup+0x1ac,host[Stages]);
    m.WriteU32(Setup+0x1b0,host[Mission]);

    // In a race replace CPU competitors with drivers before reducing
    // traffic. Mission targets are a different use of type 2 and must
    // survive. The FE stream orders them before patrol cars and traffic.
    const Word* opponent[Capacity]{};
    unsigned kept=0,replaced=0,competitors=0,traffic=0,patrol=0;
    Word identity[4]{};
    for(unsigned i=0;i<host[Count]&&count+kept<Capacity;++i){
        const Word* a=host+Grid+i*AiWords;
        if(a[Kind]==2&&!host[Stages]){
            if(host[Mode]==6)continue;
            if(replaced+1<count){
                identity[++replaced]=a[Identity];
                continue;
            }
            ++competitors;
        }
        if(a[Kind]==4)++traffic;
        if(a[Kind]==8||a[Kind]==16)++patrol;
        opponent[kept++]=a;
    }
    const Word racers=count+competitors;
    m.WriteU32(Setup+0x14,patrol?host[Police]:0);
    m.WriteU32(Setup+0x18,traffic?std::min(host[Traffic],std::max(1u,traffic/3)):0);
    m.WriteU32(Setup+0xbc,1);
    m.WriteU32(Setup+0x3c4,count+kept);
    m.WriteU32(Setup+0x3c8,1);
    m.WriteU32(Setup+0x3cc,racers-1);

    auto car=[&](Word p,Word model,Word paint,Word reflection,Word trim,Word upgrades){
        m.WriteU32(p,model);
        m.WriteU32(p+0xc,paint>>24);
        m.WriteU32(p+0x94,paint&0xffffff);
        m.WriteU32(p+0x98,reflection);
        m.WriteU32(p+0x9c,trim&255);
        m.WriteU32(p+0xa0,(trim>>8)&255);
        m.WriteU32(p+0x44,upgrades&1);
        m.WriteU32(p+0x40,(upgrades>>1)&1);
        m.WriteU32(p+0x3c,(upgrades>>2)&1);
    };
    for(unsigned i=0;i<count;++i){
        const unsigned slot=i==0?self:(i<=self?i-1:i);
        const Word* s=settings[slot];
        const Word p=First+Stride*i;
        if(i)for(unsigned j=0;j<Stride;j+=4)m.WriteU32(p+j,m.ReadU32(First+j));
        car(p,s[Model],s[Paint],s[Alternate],s[Trim],s[Equipment]);
        // Keep remote cars as opponents while loading resources. The
        // Car hook promotes them to humans before native table creation.
        m.WriteU32(p+4,(i?2u:1u)|(host[Stages]?0x40u:0u));
        m.WriteU32(p+8,s[Driver]&255);
        m.WriteU32(p+0x18,(s[Driver]>>8)&1);
        m.WriteU32(p+0x1c,(s[Driver]>>9)&1);
        m.WriteU32(p+0x20,(s[Driver]>>10)&1);
        m.WriteU32(p+0x30,(s[Equipment]>>3)&1);
        m.WriteU32(p+0x38,s[Trim]>>16);
        m.WriteU32(p+0x48,(s[Equipment]>>4)&1);
        m.WriteU32(p+0x50,identity[slot]&255);
        m.WriteU32(p+0x58,(identity[slot]>>8)&255);
        m.WriteU32(p+0x54,slot?slot:racers);
    }
    unsigned position=count;
    for(unsigned i=0;i<kept;++i){
        const Word* a=opponent[i];
        const Word p=First+Stride*(count+i);
        for(unsigned j=0;j<Stride;j+=4)m.WriteU32(p+j,0);
        car(p,a[Vehicle],a[Colour],a[Reflection],a[Details],a[Details]>>16);
        m.WriteU32(p+4,a[Kind]);
        m.WriteU32(p+8,(a[Details]>>20)&1);
        m.WriteU32(p+0x14,(a[Details]>>19)&1);
        m.WriteU32(p+0x50,a[Identity]&255);
        m.WriteU32(p+0x58,(a[Identity]>>8)&255);
        if(a[Kind]==2&&!host[Stages])m.WriteU32(p+0x54,position++);
    }
    return true;
}


// An empty career garage otherwise leads to a modal "no cars" message
// in MenuExtended_GoToRace. Use its ordinary stock selector for this
// profile. Leave the garage and all existing career selections untouched.
struct Stock {
    static constexpr Word FE=0x801158b8;
    bool active=false;
    template<class Memory>
    void menu(Memory& m,unsigned title){
        if(title==181||title==182||title==183||m.ReadU8(FE+4)!=0)active=false;
        if(title!=201||m.ReadU8(FE+4)!=0||m.ReadU8(FE+3)!=0||!m.ReadU8(FE+0x12a))return;
        // func_8001747C counts occupied rows until the first negative
        // signed byte. The first garage starts eight bytes into tCarManager.
        if(m.ReadU8(0x8011552c+8)<128)return;
        active=true;
        m.WriteU8(FE+0x12a,0);
    }
    template<class Memory>
    void stream(Memory& m){
        // Front_InitPlayerCars has copied the chosen stock model. The
        // remainder of Front_BuildStream must use Single Race rules, or
        // Test Drive overrides the weather, traffic and number of laps.
        if(active&&m.ReadU8(FE+4)==0)m.WriteU8(FE+0x12a,1);
    }
    template<class Memory>
    void finish(Memory& m){
        // A stock car has no garage record for post-race billing.
        if(active&&m.ReadU8(FE+4)==0)m.WriteU8(FE+0x12a,0);
        active=false;
    }
};

// PlayerNameExist and the license-plate copy both index two-entry FE
// buffers. For P3/P4 temporarily supply empty, terminated strings so the
// native routine cannot read into unrelated settings or write the profile.
// Write labels only to transient car records, never to the memory card.
struct Names {
    unsigned index=0,number=0;
    std::uint8_t savedName=0,savedPlate=0;
    template<class Memory>
    void before(Memory& m,unsigned carIndex,unsigned slot){
        index=carIndex<4?carIndex:0;
        number=slot+1;
        if(index<2)return;
        const Word name=0x80115c1c+8*index,plate=0x80115c3c+8*index;
        savedName=m.ReadU8(name);
        savedPlate=m.ReadU8(plate);
        m.WriteU8(name,0);
        m.WriteU8(plate,0);
    }
    template<class Memory>
    void after(Memory& m){
        if(!index)return;
        if(index>=2){
            m.WriteU8(0x80115c1c+8*index,savedName);
            m.WriteU8(0x80115c3c+8*index,savedPlate);
        }
        const Word p=First+Stride*index;
        const char label[]={'L','A','N',' ',char('0'+number),0};
        for(unsigned i=0;i<sizeof(label);++i){
            m.WriteU8(p+0x5c+i,label[i]);
            m.WriteU8(p+0x68+i,label[i]);
        }
        index=0;
    }
};
}
