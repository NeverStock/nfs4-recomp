// c++ -std=c++17 -O2 tools/check_lan_stats.cpp -o check_lan_stats
#include "../vita/lan_stats.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace nfs4lan::stats;
struct Memory {
    std::array<std::uint8_t,0x40000> bytes{};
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
    Memory m;
    constexpr Word local=0x80140000,remote=0x80141000;
    Word a[Words],b[Words];
    m.WriteU32(Setup,1);
    m.WriteU32(Setup+4,4);
    m.WriteU32(local+0x278,1);
    m.WriteU32(local+0x3a0,3);
    m.WriteU32(local+0x3a4,2);
    m.WriteU32(local+0x3a8,1);
    m.WriteU32(remote+0x390,2);
    m.WriteU32(remote+0x364,700);
    m.WriteU32(remote+0x368,230);
    m.WriteU32(remote+0x36c,220);
    m.WriteU32(remote+0x370,250);
    m.WriteU32(remote+0x218,9u<<16);
    m.WriteU32(remote+0x23c,6u<<16);
    capture(m,local,a);
    assert(valid(a));
    apply(m,remote,a);
    assert(m.ReadU32(remote+0x3c0)==3&&m.ReadU32(remote+0x3c4)==2&&m.ReadU32(remote+0x3c8)==1);
    assert(m.ReadU32(remote+0x278)==1&&m.ReadU32(remote+0x3d4)==700&&m.ReadU32(remote+0x3e8)==220);
    assert(m.ReadU32(remote+0x3bc)==15u<<16&&m.ReadU32(remote+0x3cc)==2);
    capture(m,remote,b);
    assert(std::equal(a,a+Words,b));
    a[1]=2;
    assert(!valid(a));
    a[1]=0;
    a[0]|=1u<<29;
    assert(!valid(a));

    // Simulate both local HUD slots seeing the same officer.
    m.WriteU32(local+0x260,0x305);
    m.WriteU32(remote+0x260,0x305);
    m.WriteU32(remote+0x258,1);
    for(unsigned n=0;n<=Stages;++n){
        m.WriteU8(HudCount,std::uint8_t(n));
        for(unsigned i=0;i<n;++i){
            m.WriteU32(HudRows+16*i+8,i*3456);
            m.WriteU32(HudRows+16*i+12,i%3!=1);
        }
        capture(m,local,a);
        assert(valid(a));
        apply(m,remote,a);
        assert(count(m,1)==n);
        capture(m,remote,b);
        assert(std::equal(a,a+Words,b));
        for(unsigned i=0;i<n;++i){
            assert(m.ReadU32(HudRows+0xa0+16*i+8)==(i%3!=1?3456*i:0));
            assert(m.ReadU32(HudRows+0xa0+16*i+12)==(i%3!=1));
        }
    }

    // Borrow the local page for each guest, then restore the HUD,
    // including the licence, all target names and both HUD counts.
    MissionPage page;
    m.WriteU32(MissionPage::Name,0x01234567);
    m.WriteU32(MissionPage::Name+4,0xabcdef01);
    const auto saved=m.bytes;
    Word single[Words]{Cop|777};
    for(unsigned seat=0;seat<4;++seat){
        page.begin(m,seat,single);
        assert(count(m,0)==1&&m.ReadU32(HudRows+8)==775);
        assert(m.ReadU8(MissionPage::Name+4)=='1'+seat);
        page.end(m);
        assert(m.bytes==saved);
    }
    single[0]=Cop;
    page.begin(m,2,single);
    assert(!page.active&&m.bytes==saved);

    // Third and fourth human cars and AI must leave both HUD arrays alone.
    for(unsigned index:{2u,3u,0xffffffffu}){
        m.WriteU32(remote+0x258,index);
        m.WriteU32(HudRows+0x140,0x12345678);
        m.WriteU32(HudCount+4,0xabcdef);
        apply(m,remote,a);
        assert(m.ReadU32(HudRows+0x140)==0x12345678&&m.ReadU32(HudCount+4)==0xabcdef);
    }
    a[1]=0;
    assert(!valid(a));
    a[1]=Cop;
    assert(!valid(a));
    m.WriteU32(Setup,0);
    capture(m,local,a);
    for(const auto x:a)assert(!x);
    std::puts("LAN pursuit and results checks passed");
}
