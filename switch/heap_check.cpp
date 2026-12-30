// Build on a desktop with c++ -std=c++17 switch/heap_check.cpp
#include "heap.hpp"
#include <cassert>
#include <initializer_list>

using namespace nfs4vita::heap;
struct Region { Address end; unsigned attr,perm; };

static Layout test(Span input,std::initializer_list<Region> regions){
    auto it=regions.begin();
    return select(input,[&](Address,Address& next,unsigned& attr,unsigned& perm,bool& usable){
        if(it==regions.end())return false;
        const auto r=*it++;
        next=r.end;attr=r.attr;perm=r.perm;
        usable=perm==3 && !attr;
        return true;
    });
}

int main(){
    constexpr Address base=0x560aa90000ULL-0x727d000, size=320ULL<<20;
    constexpr Address page=0x560aa8f000ULL;
    const Span original{base,size};
    const auto end=base+size;
    auto normal=test(original,{{page,0,3},{end+0x1000,0,3}});
    assert(!normal.incomplete&&!normal.holes&&normal.usable.begin==base&&normal.usable.bytes==size);
    // Reproduce the faulting store at page + 0x18 on a reused applet heap.
    auto borrowed=test(original,{{page,0,3},{page+0x1000,1,0},{end,0,3}});
    assert(!borrowed.incomplete&&borrowed.holes==1&&borrowed.first_offset==0x727c000);
    assert(borrowed.skipped==4096&&borrowed.first_attr==1&&borrowed.first_perm==0);
    assert(borrowed.usable.begin==page+0x1000&&borrowed.usable.bytes==end-page-0x1000);
    auto split=test({0x1000,0xb000},{{0x2000,1,0},{0x4000,0,3},{0x8000,0,3},
                                     {0x9000,4,3},{0xb000,0,3},{0xd000,0,1}});
    assert(split.holes==3&&split.skipped==0x3000&&split.usable.begin==0x2000&&split.usable.bytes==0x6000);
    auto partial=test(original,{{page,0,3}});
    assert(partial.incomplete&&partial.usable.bytes==page-base);
    auto invalid=test(original,{{base,0,3}});
    assert(invalid.incomplete&&!invalid.usable.bytes);
    assert(!test(original,{{end,1,0}}).usable.bytes);
    assert(!test({~Address{0}-7,16},{}).usable.bytes);
}
