#pragma once
#include "../shared/graphics/track_lighting.hpp"
#include "runtime.hpp"
#include <array>
#include <cstring>

namespace nfs4vita {
using nfs4::graphics::TrackLighting;
// Snapshot only the tables that the current lamps can address. Keep the
// original addresses for validation and use byte offsets in the worker copy.
// A large or non-contiguous table falls back to lighting at submission.
class LampTables {
    struct Slice {u32 base,offset,bytes;};
    std::array<Slice,5> slices;
    std::array<u8,32768> data;
    unsigned used=0,size=0;
    TrackLighting original{};
    bool store(Memory& m,u32& address,u32 n){
        if(!address||n>data.size()-used||size>=slices.size())return false;
        const auto* src=m.mapped_span(address,n,false);
        if(!src)return false;
        slices[size++]={address,used,n};
        std::memcpy(data.data()+used,src,n);
        address=used;
        used+=n;
        return true;
    }
    static bool same(const TrackLighting::Lamp& a,const TrackLighting::Lamp& b){
        return a.enabled==b.enabled&&(!a.enabled||
            (a.position==b.position&&a.right==b.right&&a.forward==b.forward));
    }
public:
    bool capture(Memory& m,TrackLighting& light,unsigned entries){
        // Zero means no weather remap. The 64 x 64 pattern contains bytes,
        // so include even the largest possible offset into the last row.
        used=1;size=0;
        original=light;
        if(!light.player.enabled&&!light.cop.enabled)return true;
        if(!entries||entries>65536||!store(m,light.pattern,64*64))return false;
        if(light.player.enabled){
            if(light.weather){
                if(!store(m,light.weather,entries))return false;
                entries=256;
            }
            if(!store(m,light.headlights,(entries-1)*16+256))return false;
            if(entries<256)entries=256;
        }
        if(light.cop.enabled){
            for(auto& page:light.flash)
                if(!store(m,page,(entries-1)*8+128))return false;
        }
        return true;
    }
    bool matches(Memory& m,const TrackLighting& live)const{
        if(!live.night||!same(original.player,live.player)||!same(original.cop,live.cop))return false;
        if((live.player.enabled||live.cop.enabled)&&original.pattern!=live.pattern)return false;
        if(live.player.enabled&&
           (original.weather!=live.weather||original.headlights!=live.headlights||
            original.shift_x!=live.shift_x||original.shift_z!=live.shift_z||original.start!=live.start))return false;
        if(live.cop.enabled&&(original.flash[0]!=live.flash[0]||original.flash[1]!=live.flash[1]))return false;
        for(unsigned i=0;i<size;++i){
            const auto& t=slices[i];
            const auto* src=m.mapped_span(t.base,t.bytes,false);
            if(!src||std::memcmp(src,data.data()+t.offset,t.bytes))return false;
        }
        return true;
    }
    u8 ReadU8(u32 offset)const{return data[offset];}
};
}
