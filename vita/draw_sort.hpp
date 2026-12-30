#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace nfs4vita::direct {
struct Key {
    std::uint32_t depth,order;
    std::uint32_t index()const{return order>>1;}
    bool after()const{return (order&1)!=0;}
};

// A pass appends commands in increasing order. A stable sort preserves
// that order at equal depth, even when a sorted pass is extended. Only
// keys move. Storage for command vertices stays in submission order.
inline void sort_draws(std::vector<Key>& keys,std::vector<Key>& work){
    if(keys.size()<2)return;
    const auto earlier=[](Key a,Key b){
        return a.depth<b.depth||(a.depth==b.depth&&a.order<b.order);
    };
    if(std::is_sorted(keys.begin(),keys.end(),earlier))return;
    if(keys.size()<96){
        std::sort(keys.begin(),keys.end(),earlier);
        return;
    }
    if(work.size()<keys.size())work.resize(keys.size());
    Key* src=keys.data();
    Key* dst=work.data();
    std::uint32_t range=0;
    for(const auto& key:keys)range|=key.depth;
    for(unsigned shift=0;range;shift+=8,range>>=8){
        if(!(range&255u))continue;
        std::uint32_t offsets[256]{};
        for(std::size_t i=0;i<keys.size();++i)++offsets[(src[i].depth>>shift)&255u];
        std::uint32_t next=0;
        for(auto& off:offsets){
            const auto n=off;
            off=next;next+=n;
        }
        for(std::size_t i=0;i<keys.size();++i){
            const auto key=src[i];
            dst[offsets[(key.depth>>shift)&255u]++]=key;
        }
        std::swap(src,dst);
    }
    if(src!=keys.data())std::copy_n(src,keys.size(),keys.data());
}
}
