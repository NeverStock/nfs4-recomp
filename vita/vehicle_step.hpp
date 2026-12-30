#pragma once
#include "projected_state.hpp"

namespace nfs4vita::vehicles {

// The game thread lends read-only RAM until both halves finish. Each half
// has its own register file, scratchpad writes and dirty words. Even the
// track normal cache and the random generator are private until commit.
struct Lane {
    struct Line {
        u32 address;
        u16 inputs, dirty;
        alignas(4) u8 bytes[64];
    };
    static constexpr unsigned capacity=512;
    static constexpr unsigned ram=projection_tags::ram_bytes;
    u16 pages[(ram+projection_tags::scratch_bytes)/64]{};
    Line lines[capacity+1];
    const u8 *base,*scratch;
    Cpu cpu;
    unsigned count=0,polls,traffic,opponents;
    bool valid;
    uint64_t incoming,written;

    void begin(const Cpu& c,const u8* data,const u8* local){
        while(count)pages[lines[count--].address/64]=0;
        cpu=c;base=data;scratch=local;valid=true;
        incoming=written=polls=traffic=opponents=0;
    }
    void access(uint64_t read,uint64_t write){
        incoming|=read&~written;
        written|=write;
    }
    bool poll(){return valid&&++polls<2048;}

    const u8* source(u32 offset)const{
        return offset<ram?base+offset:scratch+(offset-ram);
    }
    Line& open(u32 page){
        if(count==capacity){valid=false;return lines[0];}
        pages[page]=u16(++count);
        Line& line=lines[count];
        line.address=page*64;
        line.dirty=line.inputs=0;
        std::memcpy(line.bytes,source(line.address),64);
        return line;
    }
    template<class T,bool store> u8* address(u32 a){
        u32 off=a-0x80000000u;
        if(off>=ram){
            const u32 physical=a&0x1fffffffu;
            if(physical<0x800000u)off=physical&(ram-1);
            else{
                off=physical-0x1f800000u;
                if(off>=projection_tags::scratch_bytes){valid=false;return lines[0].bytes;}
                off+=ram;
            }
        }
        if((a&(sizeof(T)-1))||
           (store&&off-0x10000u<0x800u)){
            valid=false;return lines[0].bytes;
        }
        const u32 page=off/64;
        const unsigned i=pages[page];
        auto& line=i?lines[i]:open(page);
        const unsigned mask=1u<<((off/4)&15);
        // Full scalar stores replace a previous projection tag. Reads and
        // partial stores cannot discard precision from an earlier writer.
        if constexpr(!store||sizeof(T)<4){
            if(!(line.dirty&mask)){
                if(projection_tags::words[off/4])valid=false;
                line.inputs|=u16(mask);
            }
        }
        if(store)line.dirty|=u16(mask);
        return line.bytes+(off&63);
    }
    template<class T> T read(u32 a){
        T v;std::memcpy(&v,address<T,false>(a),sizeof(T));return v;
    }
    template<class T> void write(u32 a,T v){
        std::memcpy(address<T,true>(a),&v,sizeof(T));
    }
    u32 ReadU32(u32 a){return read<u32>(a);}
    u16 ReadU16(u32 a){return read<u16>(a);}
    u8 ReadU8(u32 a){return read<u8>(a);}
    void WriteU32(u32 a,u32 v){write(a,v);}
    void WriteU16(u32 a,u16 v){write(a,v);}
    void WriteU8(u32 a,u8 v){write(a,v);}
};
bool simulate(Cpu& c,Lane& m,u32 callback);
}
