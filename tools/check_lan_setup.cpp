// c++ -std=c++17 -O2 tools/check_lan_setup.cpp -o check_lan_setup
#include "../vita/lan_setup.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace nfs4lan::race;
struct Memory {
    std::array<std::uint8_t,0x2000> bytes{};
    std::uint8_t& at(Word p){
        assert(p>=Setup&&p<Setup+bytes.size());
        return bytes[p-Setup];
    }
    Word ReadU32(Word p){Word v;std::memcpy(&v,&at(p),4);return v;}
    void WriteU32(Word p,Word v){std::memcpy(&at(p),&v,4);}
    std::uint8_t ReadU8(Word p){return at(p);}
    void WriteU8(Word p,std::uint8_t b){at(p)=b;}
};

int main(){
    using Settings=std::array<Word,Words>;
    Settings offers[4]{};
    const Word* roster[4]{};
    for(unsigned i=0;i<4;++i){
        Memory m;
        m.WriteU32(Setup+0x3c8,1);
        m.WriteU32(Setup+0x3c4,1);
        m.WriteU32(Setup+0x3c,6+i);
        m.WriteU32(Setup+0x58,147+i);
        m.WriteU32(Setup+0x50,i&1);
        m.WriteU32(First,4+i);
        m.WriteU32(First+4,1);
        m.WriteU32(First+0xc,i+1);
        m.WriteU32(First+0x94,i*124);
        m.WriteU32(First+0x44,i&1);
        m.WriteU32(First+0x40,i>>1);
        assert(capture(m,offers[i].data()));
        roster[i]=offers[i].data();
    }
    auto& host=offers[0];
    host[Conditions]=15;
    host[Traffic]=2;
    host[Police]=1;
    host[Damage]=1;
    host[Count]=8;
    for(unsigned i=0;i<8;++i){
        Word* a=host.data()+Grid+i*AiWords;
        a[Vehicle]=i<4?i+10:(i==4?26:29+i);
        a[Kind]=i<4?2:(i==4?8:4);
        a[Identity]=i+(i<<8);
        a[Colour]=(i<<24)|123;
        a[Details]=i<<16;
    }
    for(unsigned mode:{0,1,2,6})for(unsigned n:{2,3,4}){
        host[Mode]=mode;
        host[Laps]=mode==0?1:4;
        std::array<Memory,4> peers{};
        for(unsigned self=0;self<n;++self){
            auto& m=peers[self];
            m.WriteU32(First+Stride*Capacity,0x12345678);
            assert(install(m,roster,n,self));
            assert(m.ReadU32(First+Stride*Capacity)==0x12345678);
            assert(m.ReadU32(Setup)==mode&&m.ReadU32(Setup+4)==host[Laps]);
            assert(m.ReadU32(Setup+0x3c)==6&&m.ReadU32(Setup+0x58)==147);
            for(unsigned p:{0x2c,0x30,0x48,0x50,0x54})assert(m.ReadU32(Setup+p)==1);
            assert(m.ReadU32(Setup+0x3c8)==1);
            const unsigned total=m.ReadU32(Setup+0x3c4),racers=mode==6?n:5;
            assert(total==racers+4&&m.ReadU32(Setup+0x3cc)==racers-1);
            unsigned used=0;
            for(unsigned i=0;i<racers;++i){
                Word p=First+Stride*i;
                const unsigned pos=m.ReadU32(p+0x54);
                assert(pos>0&&pos<=racers&&!(used&(1u<<pos)));
                used|=1u<<pos;
                if(i>=n)continue;
                const unsigned slot=i==0?self:(i<=self?i-1:i);
                assert(m.ReadU32(p)==4+slot);
                assert(m.ReadU32(p+4)==(i?2:1));
                assert(m.ReadU32(p+0xc)==slot+1);
                assert(m.ReadU32(p+0x94)==slot*124);
                assert(m.ReadU32(p+0x44)==(slot&1)&&m.ReadU32(p+0x40)==(slot>>1));
                assert(pos==(slot?slot:racers));
            }
            assert(std::memcmp(&peers[0].at(First+n*Stride),&m.at(First+n*Stride),
                               Stride*(total-n))==0);
        }
    }
    Memory m;
    host[Mode]=1;
    host[Model]=24;
    host[Stages]=10;
    host[Mission]=40;
    assert(install(m,roster,4,0));
    assert(m.ReadU32(Setup+0x1ac)==10&&m.ReadU32(Setup+0x1b0)==40);
    assert(m.ReadU32(Setup+0x3c4)==9&&m.ReadU32(First+4)==0x41);
    for(unsigned i=0;i<4;++i)assert(m.ReadU32(First+(4+i)*Stride)==10+i);
    const auto original=m.bytes;
    for(unsigned field:{Mode,Track,Stages,Mission,Count,Model,Paint,Laps,Grid}){
        const auto saved=host[field];
        host[field]=0xffffffff;
        assert(!install(m,roster,4,0)&&original==m.bytes);
        host[field]=saved;
    }
    assert(!install(m,roster,5,0)&&!install(m,roster,3,3));
    Stock stock;
    m.WriteU8(Stock::FE+0x12a,1);
    stock.menu(m,201);
    assert(!stock.active&&m.ReadU8(Stock::FE+0x12a)==1);
    m.WriteU8(0x80115534,255);
    stock.menu(m,201);
    assert(stock.active&&!m.ReadU8(Stock::FE+0x12a));
    stock.stream(m);
    assert(m.ReadU8(Stock::FE+0x12a)==1);
    stock.finish(m);
    assert(!stock.active&&!m.ReadU8(Stock::FE+0x12a));
    Names names;
    for(unsigned i=2;i<=3;++i){
        const Word name=0x80115c1c+8*i,plate=0x80115c3c+8*i;
        m.WriteU8(name,'A');m.WriteU8(plate,'B');
        names.before(m,i,0);
        assert(!m.ReadU8(name)&&!m.ReadU8(plate));
        names.after(m);
        assert(m.ReadU8(name)=='A'&&m.ReadU8(plate)=='B');
        assert(m.ReadU8(First+i*Stride+0x60)=='1');
    }
    std::puts("PASS LAN host rules, 2-4 drivers, AI, missions, grid, name and setup boundaries");
}
