// Host-only differential test. Include the generated unit to exercise its
// private arithmetic kernels without exporting test functions in the VPK.
#include "game.hpp"
#include "vehicle_kernel.cpp"
#include "vehicle_step.cpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

using namespace nfs4vita;
using namespace nfs4vita::vehicles;
namespace {
struct NoDevices final:Memory::Bus {
    u32 read(u32,unsigned)override{std::abort();}
    void write(u32,unsigned,u32)override{std::abort();}
} devices;
Memory mem(devices);
Lane lane{};
u32 seed=0x57823c49;
u32 sample(){
    seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
    return seed;
}
void reset(const Cpu& input={}){
    lane.begin(input,mem.mapped_span(0x80000000,0x200000,false),mem.mapped_span(0x1f800000,4096,false));
}
void isolation(){
    constexpr u32 a=0x80100124u,b=0x1f800164u;
    mem.WriteU32(a,0x12345678u);mem.WriteU32(b,77);
    reset();
    lane.WriteU8(a+1,0xaa);lane.WriteU16(a+2,0x8899);
    assert(lane.ReadU32(a&0x1fffff)==0x8899aa78u);
    assert(lane.ReadU32(a+0x200000u)==0x8899aa78u);
    lane.WriteU32(b,78);
    assert(lane.ReadU32(0x9f800164u)==78&&lane.valid);
    assert(mem.ReadU32(a)==0x12345678u&&mem.ReadU32(b)==77);
    reset();
    assert(lane.ReadU32(a)==0x12345678u&&lane.ReadU32(b)==77);
    projection_tags::word(b)=1;
    reset();lane.WriteU16(b,1);assert(!lane.valid);
    reset();lane.ReadU32(b);assert(!lane.valid);
    reset();lane.WriteU32(b,93);
    assert(lane.valid&&lane.ReadU32(b)==93&&projection_tags::word(b));
    projection_tags::word(b)=0;
    reset();lane.ReadU16(a+1);assert(!lane.valid);
    reset();lane.ReadU32(0x1f801810);assert(!lane.valid);
    reset();lane.WriteU32(0x80010000,0);assert(!lane.valid);
    reset();
    for(unsigned i=0;i<=Lane::capacity;++i)lane.WriteU32(0x80100000u+i*64u,i);
    assert(!lane.valid&&mem.ReadU32(a)==0x12345678u);
    reset();
    for(unsigned i=1;i<2048;++i)assert(lane.poll());
    assert(!lane.poll());
}
// Two groups can write different words on the same cache line. A read or
// partial write of a changed word must retry, including through an alias.
void dependency_checks(){
    constexpr u32 addr=0x80110020u,sp=0x1f800090u;
    mem.WriteU32(addr,10);mem.WriteU32(addr+4,11);mem.WriteU32(sp,20);
    reset();
    auto& a=batch.a;
    auto& b=batch.b;
    Cpu initial{},out{};
    initial.S0=0x80120000u;initial.S2=0x80130000u;
    batch_start=initial;
    batch.split=1;batch.length=2;
    auto clear=[&](){
        a.begin(initial,lane.base,lane.scratch);
        b.begin(initial,lane.base,lane.scratch);
    };
    clear();
    a.WriteU32(addr,12);
    assert(b.ReadU32(addr+4)==11&&combine(a,b,out,true));
    assert(b.ReadU16(addr+0x200000u)==10&&!combine(a,b,out,true));
    assert(mem.ReadU32(addr)==10);
    a.WriteU32(addr,10);
    assert(combine(a,b,out,true));
    clear();
    a.WriteU32(sp,22);
    b.WriteU8(sp+1,1);
    assert(!combine(a,b,out,true));
    clear();
    a.WriteU32(sp,23);
    b.WriteU32(sp,24);
    assert(b.ReadU32(sp)==24&&combine(a,b,out,true));
    assert(mem.ReadU32(sp)==20);
    auto store=[](u32 offset,u32 word){commit(mem,offset,word);};
    publish(a,store);publish(b,store);
    assert(mem.ReadU32(sp)==24);
    clear();
    a.cpu.LO=17;
    b.access(1ull<<32,0);
    assert(!combine(a,b,out,true));
    clear();
    a.cpu.LO=17;a.cpu.At=1;
    b.cpu.LO=18;
    b.access(0,1ull<<32);
    b.access(1ull<<32,0);
    assert(combine(a,b,out,true)&&out.LO==18&&out.At==1);
    b.access(1,0);
    assert(!combine(a,b,out,true));
    clear();
    assert(safe(a,initial));
    a.WriteU32(initial.S0+16+12,33);
    assert(!safe(a,initial));
    clear();
    a.WriteU32(initial.S2+4,1);
    assert(!safe(a,initial));
    clear();
}
void check(const char* name,GameFunction original,bool (*native)(Cpu&,Lane&)){
    unsigned accepted=0;
    for(unsigned i=0;i<32768;++i){
        Cpu cpu{};
        cpu.A0=sample();cpu.A1=sample();cpu.A2=sample();cpu.T1=sample();cpu.T2=sample();
        if(i<33)cpu.A0=i?1u<<(i-1):0;
        if(i%2==0)cpu.A1&=0x3fffffffu;
        if(i%4==0)cpu.A2=0x40000000u;
        if(i%17==0)cpu.A1=0;
        if(i%29==0)cpu.A2=0;
        if(i%31==0)cpu.A1=0xc0000000u;
        reset(cpu);
        if(!native(lane.cpu,lane))continue;
        assert(lane.valid);
        ++accepted;
        poll_countdown=2048;
        original(cpu,mem);
        if(std::memcmp(&lane.cpu,&cpu,sizeof(cpu))||poll_countdown+lane.polls!=2048||
           projection_tags::regs.general||projection_tags::regs.special){
            std::fprintf(stderr,"%s mismatch at sample %u\n",name,i);
            std::abort();
        }
    }
    assert(accepted>4096);
    std::printf("%s %u matched\n",name,accepted);
}
}
int main(){
    isolation();
    dependency_checks();
    for(unsigned i=0;i<66;++i)mem.WriteU32(0x801247dcu+4*i,sample());
    check("fixedmult",nfs4_fixedmult,step_fixedmult);
    check("rdiv",nfs4_rdiv,step_rdiv);
    check("divu64",nfs4_divu64,step_divu64);
    check("fixedsqrt",nfs4_fixedsqrt,step_fixedsqrt);
}
