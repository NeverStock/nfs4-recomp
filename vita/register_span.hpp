#pragma once
#include "projected_state.hpp"

namespace nfs4vita::projected_cpu {
// One validated RAM/scratch access for a run of independent word transfers.
// The list is in address order. Use pointers to fields, not arithmetic across
// unrelated members of Cpu. Non-scalar runs keep the original instructions.
namespace span_detail {
constexpr u32 Cpu::* field[] = {
    nullptr, &Cpu::At, &Cpu::V0, &Cpu::V1, &Cpu::A0, &Cpu::A1, &Cpu::A2, &Cpu::A3,
    &Cpu::T0, &Cpu::T1, &Cpu::T2, &Cpu::T3, &Cpu::T4, &Cpu::T5, &Cpu::T6, &Cpu::T7,
    &Cpu::S0, &Cpu::S1, &Cpu::S2, &Cpu::S3, &Cpu::S4, &Cpu::S5, &Cpu::S6, &Cpu::S7,
    &Cpu::T8, &Cpu::T9, &Cpu::K0, &Cpu::K1, &Cpu::GP, &Cpu::SP, &Cpu::FP, &Cpu::RA
};
}
template<bool Store, unsigned... R>
__attribute__((noinline)) inline bool register_span(Cpu& c,Memory& m,u32 start){
    static_assert(((R>0 && R<32) && ...));
    constexpr unsigned n=sizeof...(R);
    constexpr u32 mask=((1u<<R)|...);
    static_assert(Store || __builtin_popcount(mask)==n);
    if(start&3)return false;
    auto& regs=projection_tags::regs.general;
    if constexpr(Store){
        if(regs&mask)return false;
    }
    auto* bytes=m.mapped_span(start,4*n,Store);
    if(!bytes)return false;
    if constexpr(!Store){
        if(!projection_tags::scalar_words<n>(start))return false;
    }
    unsigned offset=0;
    if constexpr(Store){
        ((std::memcpy(bytes+offset,&(c.*span_detail::field[R]),4),offset+=4),...);
        std::memset(&projection_tags::word(start),0,n);
    }else{
        ((std::memcpy(&(c.*span_detail::field[R]),bytes+offset,4),offset+=4),...);
        regs&=~mask;
    }
    return true;
}
}
