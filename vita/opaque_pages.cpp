#include "opaque_pages.hpp"
#include "phase.hpp"
#include "raster.hpp"
#include <algorithm>
#include <array>
#include <cstdint>

namespace nfs4vita {
namespace {
struct Page {
    unsigned page=0,clut=0,last=0,generation=0;
    std::array<uint32_t,32> known{},cutouts{};
};
std::array<Page,64> pages;
unsigned serial=0;
struct Region {unsigned key=0,tiles=0,version=0;Page *page=nullptr;bool opaque=false;};
std::array<Region,512> recent{};
bool overlap(int a,int b,int c,int d){return a<d && c<b;}
uint32_t tile_mask(int first,int last){
    return (~uint32_t(0)<<first)&(~uint32_t(0)>>(31-last));
}
// An 8-texel tile always starts on a packed word boundary. Read each guest
// word once, including tiles whose PS1 page or palette wraps across VRAM.
template<unsigned bits> bool opaque_tile(const Page& page,unsigned tx,unsigned ty){
    constexpr unsigned pack=16/bits,mask=(1u<<bits)-1;
    const unsigned px=(page.page&15)*64+tx*(8/pack),py=(page.page&16)*16+ty*8;
    const unsigned cx=(page.clut&63)*16;
    const auto* palette=vram[(page.clut>>6)&511];
    for(unsigned row=0;row<8;++row){
        const auto* src=vram[py+row];
        for(unsigned i=0;i<8/pack;++i){
            unsigned word=src[(px+i)&1023];
            if constexpr(bits==16){if(!word)return false;}
            else for(unsigned lane=0;lane<pack;++lane,word>>=bits){
                if(!palette[(cx+(word&mask))&1023])return false;
            }
        }
    }
    return true;
}
}
bool opaque_page_region(unsigned page,unsigned clut,int l,int t,int r,int b){
    ScopedPhase timing(Phase::Opacity);
    if(l<0||r>255||t<0||b>255||l>r||t>b)return false;
    page&=0x19f;
    if((page>>7)>=2)clut=0;
    const unsigned key=page|(clut<<9);
    const unsigned tiles=(unsigned(l)>>3)|((unsigned(t)>>3)<<5)|((unsigned(r)>>3)<<10)|((unsigned(b)>>3)<<15);
    const unsigned hash=key*2654435761u+tiles*2246822519u;
    auto& cached=recent[hash>>(32-9)];
    if(cached.key==key&&cached.tiles==tiles&&cached.page&&cached.page->last&&cached.page->generation==cached.version){
        cached.page->last=++serial;
        return cached.opaque;
    }
    Page *entry=nullptr;
    for(auto& item:pages)if(item.last&&item.page==page&&item.clut==clut){entry=&item;break;}
    if(!entry){
        entry=&*std::min_element(pages.begin(),pages.end(),[](const Page& a,const Page& b){return a.last<b.last;});
        ++entry->generation;entry->page=page;entry->clut=clut;entry->known.fill(0);entry->cutouts.fill(0);
    }
    entry->last=++serial;
    auto finish=[&](bool opaque){
        cached={key,tiles,entry->generation,entry,opaque};
        return opaque;
    };
    const uint32_t mask=tile_mask(l/8,r/8);
    for(int y=t/8;y<=b/8;++y){
        if(entry->cutouts[y]&mask)return finish(false);
        uint32_t unknown=mask&~entry->known[y];
        while(unknown){
            int x=__builtin_ctz(unknown);
            uint32_t bit=uint32_t(1)<<x;
            entry->known[y]|=bit;
            const unsigned depth=page>>7;
            const bool solid=depth==0?opaque_tile<4>(*entry,x,y):depth==1?opaque_tile<8>(*entry,x,y):opaque_tile<16>(*entry,x,y);
            if(!solid){entry->cutouts[y]|=bit;return finish(false);}
            unknown&=~bit;
        }
    }
    return finish(true);
}
void invalidate_page_regions(int x,int y,int w,int h){
    for(auto& item:pages){
        if(!item.last)continue;
        int depth=(item.page>>7)&3,px=int(item.page&15)*64,py=int(item.page&16)*16;
        int cy=(item.clut>>6)&511,cx=(item.clut&63)*16,ce=cx+(depth?256:16);
        bool palette=depth<2 && cy>=y && cy<y+h &&
            (overlap(x,x+w,cx,ce)||(ce>1024&&x<ce-1024));
        if(palette){item.last=0;continue;}
        if(!overlap(y,y+h,py,py+256))continue;
        const int pack=depth==0?4:depth==1?2:1;
        uint32_t changed=0;
        for(int origin:{px,px-1024}){
            const int left=std::max(x-origin,0),right=std::min(x+w-origin,256/pack);
            if(left<right)changed|=tile_mask(left*pack/8,(right*pack-1)/8);
        }
        if(!changed)continue;
        const int top=std::max(0,y-py)/8,bottom=(std::min(256,y+h-py)-1)/8;
        uint32_t touched=0;
        for(int row=top;row<=bottom;++row){
            touched|=item.known[row]&changed;
            item.known[row]&=~changed;item.cutouts[row]&=~changed;
        }
        if(touched)++item.generation;
    }
}
}
