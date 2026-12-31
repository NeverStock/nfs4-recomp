#include "portable_atlas.hpp"
#ifdef NFS4_DIRECT_DRAWS
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>

namespace nfs4vita::direct::ui {
namespace {
constexpr char packed[]=
#include "portable_pixels.hpp"
;
bool unpack(unsigned char* dst){
    auto src=reinterpret_cast<const unsigned char*>(packed);
    auto end=src+sizeof(packed)-1;
    auto limit=dst+sheet_size*sheet_size*4;
    while(src<end){
        const unsigned code=*src++,count=(code&127)+1;
        const unsigned bytes=(code&128)?4:count*4;
        if(end-src<bytes||limit-dst<count*4)return false;
        if(code&128){
            for(unsigned i=0;i<count;++i)std::memcpy(dst+i*4,src,4);
        }else std::memcpy(dst,src,bytes);
        dst+=count*4;
        src+=bytes;
    }
    return dst==limit;
}

// Vita can be building a simulation frame while GXM consumes the previous
// one. Copy only on a change of track and never hold the lock across a GPU call.
constexpr unsigned map_bytes=map_size*map_size*4;
unsigned char track[map_bytes];
std::atomic<unsigned> generation{};
std::atomic_flag copying=ATOMIC_FLAG_INIT;
struct Guard {
    Guard(){while(copying.test_and_set(std::memory_order_acquire)){}}
    ~Guard(){copying.clear(std::memory_order_release);}
};
}

bool map_pixels(const unsigned char* pixels,int width){
    if(!pixels||width!=map_size)return false;
    Guard hold;
    std::memcpy(track,pixels,map_bytes);
    if(++generation==0)++generation;
    return true;
}

bool atlas_pixels(unsigned id,unsigned& revision,Upload upload){
    if(!upload||!atlas_size(id))return false;
    const unsigned current=id==1?1:generation.load(std::memory_order_acquire);
    if(!current)return false;
    if(revision==current)return true;
    const int side=atlas_size(id);
    std::unique_ptr<unsigned char[]> rgba(new(std::nothrow) unsigned char[side*side*4]);
    if(!rgba)return false;
    if(id==1){
        if(!unpack(rgba.get()))return false;
        revision=1;
    }else{
        Guard hold;
        std::memcpy(rgba.get(),track,map_bytes);
        revision=generation.load(std::memory_order_relaxed);
    }
    upload(rgba.get(),side);
    return true;
}
}
#endif
