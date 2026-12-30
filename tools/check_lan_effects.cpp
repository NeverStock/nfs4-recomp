// clang++ -std=c++17 -Ivita tools/check_lan_effects.cpp vita/memory.cpp -o check-lan-effects
#include "lan_effects.hpp"
#include "runtime.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace nfs4vita {
void select_overlay(Overlay){std::abort();}
}
using namespace nfs4vita;
namespace fx=nfs4lan::effects;
struct Devices final:Memory::Bus {
    u32 read(u32,unsigned) override {std::abort();}
    void write(u32,unsigned,u32) override {std::abort();}
};

int main(){
    static Devices devices;
    static Memory m(devices);
    constexpr u32 own=0x80180000,remote=0x80183000,mixer=0x8010f60c;
    constexpr u32 source=mixer+3*0x38;
    m.WriteU32(own+0x260,4);
    m.WriteU32(remote+0x260,4);
    m.WriteU32(remote+0x570,0x11220000);
    m.WriteU32(remote+0x440,0x12345678);
    m.WriteU32(remote+0x240,0x99887766);
    m.WriteU32(remote+0x87c,0xaa801234);
    m.WriteU32(remote+0x8bc,0x456789ab);
    m.WriteU32(mixer,own);
    m.WriteU32(mixer+0x20,162);
    m.WriteU32(source,remote);
    for(unsigned i=0;i<10;++i)m.WriteU32(own+0x218+i*4,(i+1)*10u<<16);
    m.WriteU8(own+0x87e,0x4d);
    u32 data[fx::Words]{};
    for(unsigned state=0;state<32;++state){
        const u32 lamps=(state&2)?0x0003003f:0x0000000c;
        const u32 signals=((state&8)?0x8d:0)|((state&16)?0x00840000u:0);
        m.WriteU8(own+0x445,state&1);
        m.WriteU8(own+0x446,(state>>1)&1);
        m.WriteU8(own+0x447,state);
        m.WriteU32(own+0x570,0xf0000000u|((state>>1)&2));
        m.WriteU32(own+0x8b4,lamps);
        m.WriteU32(own+0x8b8,signals);
        fx::capture(m,own,data);
        assert(fx::valid(data));
        fx::apply(m,remote,data);
        // Simulate another local input pass and a duplicated datagram.
        m.WriteU8(remote+0x446,0);
        m.WriteU32(remote+0x8b8,0);
        fx::controls(m,remote,data);
        assert(m.ReadU32(remote+0x444)==m.ReadU32(own+0x444));
        assert(m.ReadU32(remote+0x570)==(0x11220000u|((state>>1)&2)));
        assert(m.ReadU32(remote+0x8b4)==lamps);
        assert(m.ReadU32(remote+0x8b8)==signals);
        assert(m.ReadU32(remote+0x87c)==0xaacd1234);
        assert(m.ReadU32(remote+0x8bc)==0x456789ab);
        assert(m.ReadU32(remote+0x440)==0x12345678);
        assert(m.ReadU32(remote+0x240)==0x99887766);
        for(unsigned i=0;i<10;++i)
            assert(m.ReadU32(remote+0x218+i*4)==((i+1)*10u<<16));
    }
    assert(m.ReadU32(source+0x20)==0);
    // A contact changes physical damage and broken lights only.
    m.WriteU32(remote+0x444,0);
    m.WriteU32(remote+0x8b4,0);
    m.WriteU32(remote+0x8b8,0);
    fx::damage(m,remote,data);
    assert(!m.ReadU32(remote+0x444)&&!m.ReadU32(remote+0x8b8));
    assert(m.ReadU32(remote+0x8b4)==0x0c);
    // Ordinary rival slot. Only this car's spatial audio source can change.
    m.WriteU32(remote+0x260,1);
    fx::controls(m,remote,data);
    assert(m.ReadU32(source+0x20)==1&&!m.ReadU32(source+0x24));
    fx::controls(m,remote,nullptr);
    assert(!m.ReadU8(remote+0x446)&&!m.ReadU8(remote+0x445));
    assert(m.ReadU32(remote+0x570)==0x11220000);
    assert(m.ReadU32(source+0x24)==1&&m.ReadU32(source+0x2c)==1);
    assert(m.ReadU32(mixer+0x20)==162);
    for(auto& word:data){
        word|=0x80000000u;
        assert(!fx::valid(data));
        word&=0x7fffffffu;
    }
    ++data[9];
    assert(!fx::valid(data));
    std::puts("PASS LAN lights, signals, horn sources, stale controls and all ten damage zones");
}
