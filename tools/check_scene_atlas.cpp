#include "../shared/graphics/scene_atlas.hpp"
#include <cassert>
#include <set>

using namespace nfs4::graphics;
using Pixel=std::uint32_t;

struct Tile {unsigned page;int x,y,u,v;bool cutout,visible,graded,panel;int width=0,height=0;};
struct Driver {
    using Texture=unsigned;
    static inline unsigned id=0,failed=0;
    static inline bool refuse=false;
    static inline std::set<unsigned> live;
    struct Upload {unsigned id;int x,y,w,h;std::vector<Pixel> data;};
    static inline std::vector<Upload> uploads;
    static unsigned create_texture(bool required){
        if(!required&&refuse){++failed;return 0;}
        live.insert(++id);
        return id;
    }
    static void destroy_texture(unsigned handle){assert(live.erase(handle)==1);}
    static void upload_texture(unsigned handle,int x,int y,int w,int h,const Pixel* data){
        assert(live.count(handle));
        uploads.push_back({handle,x,y,w,h,{data,data+w*h}});
    }
};
struct Sample {
    int* calls;
    Pixel operator()(int x,int y,unsigned grade)const{
        ++*calls;
        return ((x&1)?0xff000000u:0u)|(grade/2<<20)|(y<<8)|x;
    }
};
struct Codec {
    static bool same_palette(const Sample&,unsigned a,unsigned b){return a/2==b/2;}
    template<class... Args> static bool decode(Args...){return false;}
    static void invalid_region(){assert(false);}
    static void extent(Tile& tile,int w,int h){tile.width=w;tile.height=h;}
    static void finish(Pixel*,int w,int h,bool,bool,Pixel* expanded){
        if(expanded)std::fill_n(expanded,(2*w+1)*(2*h+1),0xff112233u);
    }
};
template<unsigned Columns> void run(){
    Driver::uploads.clear();
    int calls=0;
    {
        SceneAtlas<Driver,Codec,Tile,4,Columns> atlas;
        auto tile=atlas.add(2,4,3,2,Sample{&calls},true);
        assert(tile.cutout&&tile.visible&&tile.graded&&tile.x==1&&tile.y==1);
        assert(calls==12&&Driver::uploads.size()==4);
        for(unsigned grade=0;grade<4;++grade){
            auto& up=Driver::uploads[grade];
            assert(up.w==5&&up.h==4);
            assert(up.id==atlas.texture(0,grade));
            assert(up.x==int(Columns?(grade%2)*1024:0));
            assert(up.y==int(Columns?(grade/2)*1024:0));
            int ignored=0;
            for(int j=0;j<4;++j)for(int i=0;i<5;++i)
                assert(up.data[j*5+i]==Sample{&ignored}(2+std::clamp(i-1,0,2),4+std::clamp(j-1,0,1),grade));
        }
        atlas.add(1,3,1,1,Sample{&calls});
        auto& last=Driver::uploads.back();
        assert(last.data==std::vector<Pixel>(9,0xff000301u));
        auto panel=atlas.add(0,0,64,32,Sample{&calls},true,true);
        assert(panel.panel&&panel.width==127&&panel.height==63);
        const auto& upload=Driver::uploads.back();
        assert(upload.w==panel.width+2&&upload.h==panel.height+2);
        assert(upload.data.back()==0xff112233u);
        // Dolphin Cove uses a 64x32 waterfall and a 32x32 river. Each
        // 32-row window must wrap inside its source, including phase 31.
        for(int width:{32,64}){
            const int before=calls;
            auto water=atlas.add(8,32,width,32,Sample{&calls},true,false,31);
            assert(water.width==width&&water.height==32);
            assert(calls-before==2*width*32);
            for(unsigned grade=0;grade<4;++grade){
                const auto& image=Driver::uploads[Driver::uploads.size()-4+grade];
                assert(image.w==width+2&&image.h==65);
                int ignored=0;
                for(int phase=0;phase<32;++phase)for(int y=0;y<32;++y)
                    for(int x=0;x<image.w;++x)
                        assert(image.data[(1+phase+y)*image.w+x]==Sample{&ignored}(
                            8+std::clamp(x-1,0,width-1),32+(phase+y)%32,grade));
                for(int x=0;x<image.w;++x){
                    assert(image.data[x]==image.data[image.w+x]);
                    assert(image.data[64*image.w+x]==image.data[63*image.w+x]);
                }
            }
        }
        assert(atlas.page_count()==1&&Driver::live.size()==(Columns?1:4));
    }
    assert(Driver::live.empty());
}
int main(){
    run<0>();run<2>();
    // Rebuild a Switch-sized atlas repeatedly, including a spill to a
    // second page. Each distance palette owns its own texture per page.
    for(int race=0;race<8;++race){
        assert(Driver::live.empty());
        Driver::uploads.clear();
        int samples=0;
        using Layout=SquareAtlasLayout<608>;
        SceneAtlas<Driver,Codec,Tile,5,0,Layout> atlas;
        for(unsigned i=0;i<5;++i){
            const auto tile=atlas.add(0,0,256,256,Sample{&samples},true);
            assert(tile.page==i/4);
            assert(tile.x+256<Layout::size&&tile.y+256<Layout::size);
            for(unsigned level=0;level<5;++level)
                assert(Driver::uploads[5*i+level].id==atlas.texture(tile.page,level));
        }
        assert(atlas.page_count()==2&&Driver::live.size()==10);
    }
    assert(Driver::live.empty());
    Driver::uploads.clear();
    Driver::refuse=true;
    int calls=0;
    {
        SceneAtlas<Driver,Codec,Tile,4,0> atlas;
        for(int i=0;i<2;++i)atlas.add(i,0,1,1,Sample{&calls},true);
        assert(atlas.texture(0,0)==atlas.texture(0,3));
        assert(Driver::failed==3 && calls==2);
    }
    assert(Driver::live.empty());
    TileCache<int> cache;
    int created=0;
    auto get=[&](int pass,int window,bool panel,int repeat_rows=0){
        return cache.get(1,2,3,4,5,6,pass,-1,true,window,panel,repeat_rows,[&]{return ++created;});
    };
    assert(get(0,-1,false)==1);
    assert(get(1,-1,false)==2);
    assert(get(0,0,false)==3);
    assert(get(0,0,true)==4);
    assert(get(0,-1,false)==1&&created==4);
    assert(get(0,-1,false,31)==5&&get(0,-1,false)==1);
}
