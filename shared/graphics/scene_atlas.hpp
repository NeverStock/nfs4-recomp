#pragma once
#include "atlas_layout.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace nfs4::graphics {

// A track owns its cache. CLUT identifies either a palette or the immutable
// row of distance palettes for this track. The window is applied per texel.
// Both passes of translucent materials must have distinct cache entries.
template<class Tile>
class TileCache {
    using Key=std::array<int,12>;
    std::map<Key,Tile> entries;
public:
    template<class Create>
    const Tile& get(unsigned page,unsigned clut,int l,int t,int r,int b,int pass,
                    int blend,bool graded,int window,bool panel,int repeat_rows,Create create){
        Key key{int(page),int(clut),l,t,r,b,pass,blend,graded,window,panel,repeat_rows};
        auto slot=entries.lower_bound(key);
        if(slot==entries.end() || slot->first!=key)
            slot=entries.emplace_hint(slot,key,create());
        return slot->second;
    }
};

// Columns==0 selects independent grade textures. Otherwise a square grid
// of grades occupies one texture. Drivers consume the upload before return.
// All mutable scratch space belongs to the track's preparation thread.
template<class Driver,class Codec,class Tile,unsigned Grades,unsigned Columns,class Layout=AtlasLayout>
class SceneAtlas {
    static_assert(Grades>0 && (!Columns || Columns*Columns>=Grades));
    using Texture=typename Driver::Texture;
    using Pixel=std::uint32_t;
    struct GradePage {Texture texture{};bool unavailable=false;};
    struct Page : Layout {
        Texture texture{};
        std::array<GradePage,Columns?0:Grades-1> grades{};
    };
    struct Region {int x,y,w,h;};
    std::vector<Page> pages;
    std::vector<Pixel> pixels,expanded;

    static Texture target(Page& page,unsigned grade){
        if constexpr(!Columns){
            if(grade){
                auto& extra=page.grades[grade-1];
                if(!extra.texture&&!extra.unavailable){
                    extra.texture=Driver::create_texture(false);
                    extra.unavailable=!extra.texture;
                }
                return extra.texture;
            }
        }
        return page.texture;
    }

    // Decode the interior once and replicate its edges in the gutter. This
    // also covers a single pixel and avoids repeated palette lookups there.
    template<class Sample>
    void decode(const Sample& sample,int x0,int y0,int w,int h,unsigned grade,bool& cutout,bool& visible){
        if(Codec::decode(sample,x0,y0,w,h,grade,pixels.data(),cutout,visible))return;
        const int stride=w+2;
        for(int y=0;y<h;++y){
            auto* row=pixels.data()+(y+1)*stride;
            for(int x=0;x<w;++x){
                const Pixel color=sample(x0+x,y0+y,grade);
                row[x+1]=color;
                cutout|=(color>>24)!=255;
                visible|=(color>>24)!=0;
            }
            row[0]=row[1];
            row[w+1]=row[w];
        }
        std::copy_n(pixels.data()+stride,stride,pixels.data());
        std::copy_n(pixels.data()+h*stride,stride,pixels.data()+(h+1)*stride);
    }
public:
    SceneAtlas()=default;
    SceneAtlas(const SceneAtlas&)=delete;
    SceneAtlas& operator=(const SceneAtlas&)=delete;
    ~SceneAtlas(){
        for(const auto& page:pages){
            if(page.texture)Driver::destroy_texture(page.texture);
            for(const auto& extra:page.grades)
                if(extra.texture)Driver::destroy_texture(extra.texture);
        }
    }
    unsigned page_count() const{return unsigned(pages.size());}
    Texture texture(unsigned page,unsigned grade) const{
        if constexpr(!Columns){
            if(grade){
                auto handle=pages[page].grades[grade-1].texture;
                if(handle)return handle;
            }
        }
        return pages[page].texture;
    }

    template<class Sample>
    Tile add(int x0,int y0,int w,int source_height,const Sample& sample,bool graded=false,bool panel=false,
             int repeat_rows=0){
        const int h=source_height+repeat_rows;
        const int width=panel?2*w-1:w,height=panel?2*h-1:h;
        Region rect{};
        unsigned index=0;
        while(index<pages.size()&&!pages[index].reserve(width+2,height+2,rect))++index;
        if(index==pages.size()){
            pages.emplace_back();
            if(!pages.back().reserve(width+2,height+2,rect))Codec::invalid_region();
            pages.back().texture=Driver::create_texture(true);
        }
        bool cutout=false,visible=false;
        const auto capacity=unsigned((w+2)*(h+2));
        if(pixels.size()<capacity)pixels.resize(capacity);
        if(panel&&expanded.size()<unsigned(rect.w*rect.h))expanded.resize(rect.w*rect.h);
        unsigned previous=Grades;
        for(unsigned grade=0;grade<(graded?Grades:1u);++grade){
            Texture dest=target(pages[index],grade);
            if(!dest)continue;
            if(previous==Grades||!Codec::same_palette(sample,previous,grade)){
                decode(sample,x0,y0,w,source_height,grade,cutout,visible);
                // Scrolling moves a full tile through a cyclic window. The
                // rows below the PSH image belong to unrelated VRAM data.
                // Extend the decoded rows, including their side gutters,
                // before alpha filtering and replicate the final bottom edge.
                if(repeat_rows){
                    const int stride=w+2;
                    for(int row=0;row<repeat_rows;++row)
                        std::copy_n(pixels.data()+(1+row%source_height)*stride,stride,
                                    pixels.data()+(1+source_height+row)*stride);
                    std::copy_n(pixels.data()+h*stride,stride,pixels.data()+(h+1)*stride);
                }
                Codec::finish(pixels.data(),w,h,cutout,visible,panel?expanded.data():nullptr);
                previous=grade;
            }
            int x=rect.x,y=rect.y;
            if constexpr(Columns){
                x+=int(grade%Columns)*Layout::size;
                y+=int(grade/Columns)*Layout::size;
            }
            Driver::upload_texture(dest,x,y,rect.w,rect.h,panel?expanded.data():pixels.data());
        }
        Tile tile{index,rect.x+1,rect.y+1,x0,y0,cutout,visible,graded,panel};
        // The shader shifts the clamp rectangle along with the texels.
        Codec::extent(tile,width,panel?height:source_height);
        return tile;
    }
};

} // namespace nfs4::graphics
