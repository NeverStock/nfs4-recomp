#pragma once
#include <cstdint>

// libnx uses one linear newlib heap. A loader can reuse the applet process
// across NRO launches. Never let sbrk cross a borrowed or protected page.
namespace nfs4vita::heap {
using Address=std::uint64_t;
struct Span { Address begin=0,bytes=0; };
struct Layout {
    Span usable{};
    Address skipped=0,first_offset=0,first_size=0;
    unsigned holes=0,first_attr=0,first_perm=0;
    bool incomplete=false;
};

// Called before libnx has set up malloc, stdio or C++ global objects.
// Query returns the mapping containing pos, which may extend outside the
// loader's range. Only combine adjacent ranges of usable pages.
template<class Query>
Layout select(Span input,Query query){
    Layout result{};
    const auto end=input.begin+input.bytes;
    auto run=input.begin;
    if(end<input.begin){result.incomplete=true;return result;}
    for(auto pos=input.begin;pos<end;){
        Address next=0;
        unsigned attr=0,perm=0;
        bool usable=false;
        if(!query(pos,next,attr,perm,usable)||next<=pos){
            result.incomplete=true;
            break;
        }
        if(next>end)next=end;
        if(usable){
            if(next-run>result.usable.bytes)result.usable={run,next-run};
        }else{
            if(!result.holes++){
                result.first_offset=pos-input.begin;
                result.first_size=next-pos;
                result.first_attr=attr;
                result.first_perm=perm;
            }
            result.skipped+=next-pos;
            run=next;
        }
        pos=next;
    }
    return result;
}
}
