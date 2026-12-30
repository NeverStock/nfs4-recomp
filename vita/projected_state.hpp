#pragma once
#include "runtime.hpp"
#include <array>

namespace nfs4vita::projection_tags {
constexpr u32 ram_bytes=0x200000, scratch_bytes=0x1000;
inline std::array<u8,(ram_bytes+scratch_bytes)/4> words{};
// Keep the common scalar path to a single mask test on ARM. HI and LO use
// two separate bits because they are not part of the MIPS GPR bank.
struct RegisterTags {
    u32 general=0,special=0;
    static constexpr u32 bit(unsigned i){return 1u<<(i&31);}
    bool has(unsigned i) const{return ((i<32?general:special)&bit(i))!=0;}
    bool set(unsigned i,bool projected){
        auto& mask=i<32?general:special;
        if(projected)mask|=bit(i);else mask&=~bit(i);
        return projected;
    }
    bool copy(unsigned dest,unsigned src){
        if(dest<32&&src<32&&!(general&(bit(dest)|bit(src))))return false;
        return set(dest,has(src));
    }
};
inline RegisterTags regs{};
inline u8& word(u32 address) {
    const u32 scratch=(address & 0x1fffffffu)-0x1f800000u;
    return words[scratch<scratch_bytes ? (ram_bytes+scratch)/4 : (address & (ram_bytes-1))/4];
}
template<unsigned N> bool scalar_words(u32 address){
    static constexpr u8 zero[N]={};
    return std::memcmp(&word(address),zero,N)==0;
}
void scalar(int reg,u32 bits);
bool coprocessor_precise(int reg);
void set_vertex_words(const u32 (&words)[6]);
void clear_coprocessor(int reg,u32 bits);
}
