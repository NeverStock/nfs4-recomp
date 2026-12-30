#pragma once
#include <algorithm>
#include <cstdint>

namespace nfs4vita::geometry {
// Call only after the saturation test h >= 2 * depth. This makes the
// denominator nonzero, with normalized depth in [32768,65535] and n < 131070.
// Both reciprocal refinements fit in a word. Only n * d needs a wide product.
template<class Table>
inline std::uint32_t projection_quotient(std::uint32_t h,std::uint16_t depth,const Table& unr){
    const unsigned shift=__builtin_clz(unsigned(depth))-16;
    const auto n=h<<shift;
    auto d=unsigned(depth)<<shift;
    const unsigned u=unsigned(unr[(d-0x7fc0u)>>7])+0x101u;
    d=(0x2000080u-d*u)>>8;
    d=(0x80u+d*u)>>8;
    const auto result=(std::uint64_t(n)*d+0x8000u)>>16;
    return std::min(0x1ffffu,std::uint32_t(result));
}
}
