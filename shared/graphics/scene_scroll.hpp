#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace nfs4::graphics {

// Only the load step needs the record index. Neither a live memory pointer
// nor the temporary lookup table is retained by the resident track.
struct AnimationTable {
    std::uint32_t address=0,count=0;

    template<class Ram>
    auto index(Ram& memory) const {
        std::map<std::uint32_t,std::uint32_t> records;
        if(address&&count<=65535&&memory.mapped_span(address,count*16,false)){
            for(std::uint32_t i=0;i<count;++i){
                const auto record=address+16*i;
                if(memory.ReadU16(record)==0x80)
                    records.emplace(memory.ReadU32(record+12),record);
            }
        }
        return records;
    }
};

struct SceneScroll {
    using u8=std::uint8_t;
    using u16=std::uint16_t;
    using u32=std::uint32_t;
    u32 address=0;
    u8 initial=0,period=1,row=0;

    // The animation may already be in progress when the track becomes
    // resident. Only accept a translation shared by all four corners.
    template<class Ram>
    bool bind(Ram& m,u32 record,u32 pixmap,std::array<u16,4>& uv,int& top,int& bottom){
        const u8 length=m.ReadU8(record+2),base=m.ReadU8(record+4);
        const int offset=int(uv[0]>>8)-base;
        if(length<2||offset<0||offset>=length||top<offset||bottom-offset+length>256)return false;
        for(unsigned i=0;i<4;++i)
            if(int(uv[i]>>8)-m.ReadU8(record+4+i)!=offset)return false;
        for(auto& corner:uv)corner=u16(corner-(offset<<8));
        top-=offset;
        bottom-=offset;
        address=pixmap+1;
        initial=base;
        period=length;
        return true;
    }

    template<class Ram> u8 sample(Ram& m) const {
        const unsigned delta=unsigned(m.ReadU8(address))-initial;
        return delta<period?u8(delta):0;
    }
    template<class Ram> void update(Ram& m){row=sample(m);}
};

// Id zero is reserved for static UVs. Reject a malformed record before
// adjusting any corners, so that the unanimated material remains usable.
template<class Ram, class Index>
std::uint16_t bind_scroll(Ram& memory,const Index& records,std::uint32_t link,std::uint32_t pixmap,
                          std::array<std::uint16_t,4>& uv,int& top,int& bottom,
                          std::vector<SceneScroll>& windows){
    const auto it=records.find(link);
    if(it==records.end()||windows.size()>=65535)return 0;
    SceneScroll window;
    if(!window.bind(memory,it->second,pixmap,uv,top,bottom))return 0;
    windows.push_back(window);
    return std::uint16_t(windows.size());
}
}
