// clang++ -std=c++17 -O2 -Ivita tools/check_vita_graphics.cpp vita/memory.cpp -o check-vita
#include "race_scene_render.hpp"
#include "race_camera.hpp"
#include "ground_effects.hpp"
#include "projection_divide.hpp"
#include "draw_sort.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

using namespace nfs4vita;
namespace nfs4vita { void select_overlay(Overlay){std::abort();} }
struct NoDevices final : Memory::Bus {
    u32 read(u32,unsigned) override { std::abort(); }
    void write(u32,unsigned,u32) override { std::abort(); }
};

static void check_start_camera(Memory& m){
    constexpr u32 camera=0x80110570,second=camera+0x110,presets=0x8011491c,split=0x801107c4;
    m.WriteU32(presets+4,3);
    m.WriteU32(presets+8,6);
    u32 mode=0;
    assert(!apply_start_camera(m,camera,presets,mode));
    assert(mode==0&&m.ReadU16(camera+0x72)==0);
    nfs4::graphics::driving.chase=true;
    assert(apply_start_camera(m,camera,presets,mode));
    assert(mode==3&&m.ReadU16(camera+0x72)==1);
    m.WriteU32(presets+4,6);
    m.WriteU32(presets+8,4);
    assert(apply_start_camera(m,camera,presets,mode));
    assert(mode==4&&m.ReadU16(camera+0x72)==2);
    m.WriteU8(second+0x74,0x80);
    m.WriteU32(split+4,2);
    assert(apply_start_camera(m,second,presets,mode));
    assert(mode==2&&m.ReadU16(second+0x72)==1&&m.ReadU16(camera+0x72)==2);
    m.WriteU32(presets+8,7);
    mode=0;
    assert(apply_start_camera(m,camera,presets,mode));
    assert(mode==2&&m.ReadU16(camera+0x72)==2&&m.ReadU32(presets+8)==7);
    nfs4::graphics::driving.chase=false;
    std::puts("PASS race start camera defaults, chase presets, split screen and custom lists");
}

static void check_lighting(Memory& m){
    using Scene=SceneLighting;
    auto& light=Scene::lighting;
    Scene::memory=&m;
    u32 seed=52431;
    auto next=[&](){return seed=seed*1664525u+1013904223u;};
    light.colors=0x80040000;
    light.pattern=0x80050000;light.headlights=0x80052000;
    light.flash[0]=0x80054000;light.flash[1]=0x80056000;
    for(unsigned i=0;i<256;++i)m.WriteU32(light.colors+4*i,next());
    for(unsigned i=0;i<4096;++i){
        m.WriteU8(light.pattern+i,u8(next()>>28));
        m.WriteU8(light.headlights+i,u8(next()>>24));
        for(auto flash:light.flash)m.WriteU8(flash+i,u8(next()>>24));
    }
    for(unsigned i=0;i<256;++i)m.WriteU8(0x80058000+i,255-i);
    light.lens=190;
    light.shift_x=light.shift_z=5;
    light.start=-200;
    light.fog[0]=1000;light.fog[1]=1500;light.fog[2]=2700;
    light.fog[3]=-614;light.fog[4]=23000000;
    const RaceSceneFrame::ObjectAxes axes={.5f,.125f,-.625f,0,1,0,.875f,0,.5f};
    scene_geometry::ClipBasis basis{};
    basis[3]=.125f;basis[7]=.375f;basis[11]=.75f;basis[15]=400;
    Scene::LightVertex points[64]{};
    Scene::LightPreview preview;
    RaceSceneFrame frame;
    frame.lens=light.lens;
    std::copy_n(light.fog,5,frame.fog.data());
    m.WriteU32(0x8013db0c,light.colors);
    u32 colors[64];
    for(int path=0;path<2048;++path){
        light.night=path&1;
        light.player.enabled=path&2;light.cop.enabled=path&4;
        light.weather=(path&8)?0x80058000:0;
        Scene::Instance instance{{123456789,-235678910,390125418},path&16?137:-1,path&32?&axes:nullptr};
        for(auto& p:points){
            auto coord=[&](){return float(int(next()%16385)-8192)/8;};
            p={coord(),coord(),coord(),next()>>24};
        }
        for(auto* lamp:{&light.player,&light.cop}){
            lamp->position=instance.origin;
            for(auto& x:lamp->position)x+=int(next()%1024000)-512000;
            lamp->right={59641,1121,-35765};lamp->forward={35765,41,59641};
            if(path&64)lamp->position[0]=-2047483647;
            const Scene::LocalLamp local(*lamp,instance.origin);
            if(!lamp->enabled)continue;
            for(const auto& p:points){
                const mesh::Vertex v{p.x,p.y,p.z,1,0,0,p.color};
                assert(local.project(local.right,instance.origin,v)==lamp->project(lamp->right,instance.origin,v));
                assert(local.project(local.forward,instance.origin,v)==lamp->project(lamp->forward,instance.origin,v));
            }
        }
        Scene::shade(points,64,basis,colors,instance);
        m.WriteU32(0x8013ed08,light.night);
        if(light.night){
            assert(preview.capture(m,light,256));
            preview.ranges.push_back({points,64,instance.light,{basis[3],basis[7],basis[11],basis[15]},
                                      instance.origin,axes,bool(instance.axes)});
            assert(preview.ranges[0].same_pose(instance));
            u32 copy[64];
            const auto old=m.ReadU8(light.pattern);
            m.WriteU8(light.pattern,old^1);
            preview.run(copy);
            assert(!std::memcmp(copy,colors,sizeof(colors)));
            if(light.player.enabled||light.cop.enabled)assert(!preview.matches(m,light));
            m.WriteU8(light.pattern,old);
            assert(preview.matches(m,light));
            auto changed=light;
            changed.player.enabled=!changed.player.enabled;
            assert(!preview.matches(m,changed));
            auto shifted=instance;
            ++shifted.origin[1];
            assert(!preview.ranges[0].same_pose(shifted));
        }else{
            assert(preview.begin(m,frame,256));
            preview.ranges.push_back({points,64,instance.light,{basis[3],basis[7],basis[11],basis[15]}});
            const auto& r=preview.ranges[0];
            const u32 old=m.ReadU32(light.colors);
            m.WriteU32(light.colors,old^1);
            u32 copy[64];
            preview.run(copy);
            assert(!std::memcmp(copy,colors,sizeof(colors)));
            assert(!preview.matches(m,light));
            m.WriteU32(light.colors,old);
            assert(preview.matches(m,light));
            auto shifted=basis;
            shifted[15]+=1;
            assert(r.matches(points,64,instance.light,basis));
            assert(!r.matches(points,64,instance.light,shifted));
            assert(!r.matches(points+1,64,instance.light,basis));
            assert(!r.matches(points,64,instance.light+1,basis));
            ++light.fog[0];assert(!preview.matches(m,light));--light.fog[0];
        }
        for(unsigned i=0;i<64;++i){
            const auto& p=points[i];
            const mesh::Vertex v{p.x,p.y,p.z,1,0,0,p.color};
            const float z=basis[3]*v.x+basis[7]*v.y+basis[11]*v.z+basis[15];
            const auto rgb=light.sample(m,instance.origin,v,instance.light,z,instance.axes);
            // 128 is neutral. Values up to 255 must survive the vertex stream
            // so the shader can brighten a dark texel without losing hue.
            const u32 expected=0xff000000u|(rgb&0xffffff);
            assert(colors[i]==expected);
        }
    }
    light.night=light.player.enabled=true;
    light.weather=0;
    assert(!preview.capture(m,light,65536));
    Scene::memory=nullptr;
    std::puts("PASS 65536 early night colours, lamp isolation and pose validation");
    std::puts("PASS 65536 early daylight colours, palette isolation and stale range rejection");
    std::puts("PASS 131072 terrain and object colours with fog, headlights, police lights and weather");
}

static void check_sort(){
    using direct::Key;
    std::vector<Key> keys,work;
    unsigned seed=1,checked=0;
    for(unsigned n:{0,1,2,31,95,96,97,128,257,520,2048,65536}){
        for(unsigned mask:{0u,1u,0xffu,0x100u,0xfffu,0xffffu,0xffff00u,0x8000ff00u,~0u}){
            keys.clear();
            for(unsigned i=0;i<n;++i){
                seed=1664525*seed+1013904223;
                keys.push_back({seed&mask,(i<<1)|(seed>>31)});
                if(i==n/2)direct::sort_draws(keys,work);
            }
            auto expected=keys;
            std::sort(expected.begin(),expected.end(),[](Key a,Key b){
                return a.depth<b.depth||(a.depth==b.depth&&a.order<b.order);
            });
            direct::sort_draws(keys,work);
            assert(keys.size()==n);
            for(unsigned i=0;i<n;++i){
                assert(keys[i].depth==expected[i].depth&&keys[i].order==expected[i].order);
                ++checked;
            }
        }
    }
    std::printf("PASS %u native command keys including equal depths and appended passes\n",checked);
}

static void check_division(){
    std::array<u8,257> table{};
    for(int i=0;i<257;++i)table[i]=u8(std::clamp((0x40000/(i+0x100)+1)/2-0x101,0,255));
    for(unsigned depth=1;depth<=65535;++depth){
        for(unsigned h:{0u,1u,depth/2,depth,depth+depth/2,2*depth-1}){
            unsigned shift=0;
            for(unsigned v=depth;v<32768;v*=2)++shift;
            auto d=uint64_t(depth)<<shift;
            const auto u=uint64_t(table[(d-0x7fc0)>>7])+0x101;
            d=(0x2000080ULL-d*u)>>8;
            d=(0x80ULL+d*u)>>8;
            const auto result=((uint64_t(h)<<shift)*d+0x8000)>>16;
            assert(geometry::projection_quotient(h,depth,table)==std::min<uint64_t>(0x1ffff,result));
        }
    }
    std::puts("PASS 393210 projection quotients over all nonsaturated depths");
}

static void check_tiles(){
    static u16 words[512][1024];
    u32 seed=15321;
    for(auto& row:words)for(auto& word:row){
        seed=seed*1664525u+1013904223u;
        word=seed&8?u16(seed>>16):0;
    }
    unsigned checked=0;
    for(unsigned bits:{4u,8u})for(int w:{1,3,31,256})for(int mode=-2;mode<4;++mode){
        const unsigned page=(bits==8?128:0)|31,clut=(87<<6)|63;
        const int pass=mode==-2?0:mode==-1?1:2,blend=std::max(mode,-1);
        const int left=w==256?0:5,top=249,h=256;
        bool cutout=false,visible=false,expected_cutout=false,expected_visible=false;
        std::vector<u32> pixels((w+2)*(h+2),0xdeadbeef);
        assert(decode_scene_tile(words,page,clut,left,top,w,h,pass,blend,pixels.data(),cutout,visible));
        for(int y=-1;y<=h;++y)for(int x=-1;x<=w;++x){
            const int u=left+std::clamp(x,0,w-1),v=top+std::clamp(y,0,h-1);
            const u16 packed=words[(256+v)&511][(960+u*bits/16)&1023];
            const unsigned index=(packed>>(u*bits%16))&((1u<<bits)-1);
            const auto rgba=texture_colour(words[87][(1008+index)&1023],pass,blend);
            assert(pixels[(y+1)*(w+2)+x+1]==rgba);
            expected_cutout|=(rgba>>24)!=255;
            expected_visible|=(rgba>>24)!=0;
            ++checked;
        }
        assert(expected_cutout==cutout&&expected_visible==visible);
    }
    bool cutout=false,visible=false;
    u32 tile[36]{};
    std::fill_n(words[0],16,0);
    assert(decode_scene_tile(words,0,0,0,0,4,4,0,-1,tile,cutout,visible)&&cutout&&!visible);
    std::fill_n(words[0],16,1);
    assert(decode_scene_tile(words,0,0,0,0,4,4,0,-1,tile,cutout,visible)&&cutout&&visible);
    assert(!decode_scene_tile(words,256,0,0,0,4,4,0,-1,tile,cutout,visible));
    for(unsigned v=0;v<=65535;++v)for(int blend=0;blend<=3;++blend){
        const auto a=texture_colour(u16(v),1,blend),b=texture_colour(u16(v),2,blend);
        assert((v&0x8000)?a==0:b==0);
        assert((a|b)==texture_colour(u16(v),0,blend));
    }
    u32 edge[]={0xff00aa22,0,0,0, 0,0,0,0x80775533};
    extend_cutout_rgb(edge,4,2,4);
    assert(edge[1]==0xaa22&&edge[4]==0xaa22&&edge[2]==0x775533&&edge[5]==0xaa22);
    assert(edge[3]==0x775533&&edge[6]==0x775533&&edge[7]==0x80775533);
    u32 corner[5*5]={};
    corner[12]=0xffb3a611;
    extend_cutout_rgb(corner,5,5,5);
    for(int i=0;i<25;++i){
        const bool ring=std::abs(i/5-2)<=1&&std::abs(i%5-2)<=1;
        assert(corner[i]==(i==12?0xffb3a611u:ring?0xb3a611u:0u));
    }
    u32 atlas[16]{};
    atlas[5]=0xff887766u;
    filter_scene_cutout(atlas,2,2);
    for(unsigned i=0;i<16;++i){
        assert((atlas[i]&0xffffffu)==0x887766u);
        assert(bool(atlas[i]>>24)==(i%4<2&&i/4<2));
    }
    std::puts("PASS STP class exclusion and straight-alpha borders");
    std::printf("PASS %u indexed scene texels including alpha, palette wrapping and borders\n",checked);
}

static void check_panorama(){
    using nfs4::graphics::EffectRules;
    for(unsigned i=0;i<16;++i){
        const auto next=EffectRules::HorizonNeighbour(i,true);
        assert(next==(i+1)%16 && EffectRules::HorizonNeighbour(next,false)==i);
        assert(EffectRules::HorizonSide(i,true)==(i>=8));
        assert(EffectRules::HorizonSide(i,false)==(i<8));
    }
    assert(EffectRules::HorizonEdge(0xe5,0x8d46)==0x858d46);
    assert(EffectRules::HorizonEdge(0x84,0x9b85)==0x849b85);
    for(unsigned i=0;i<16;++i){
        assert(EffectRules::DomeRowOffset(i,false)==0);
        assert(EffectRules::DomeRowOffset(i+51,true)==0);
        for(unsigned row=0;row<3;++row){
            assert(EffectRules::DomeRowOffset(row*17+i,true)==16);
            assert(EffectRules::DomeRowOffset((row+1)*17+i,false)==-16);
        }
    }
    assert(EffectRules::DomeRowEdge(0x2105,191,128,219)==0xa105dbbf);
    assert(EffectRules::DomeRowEdge(0x2185,0,63,162)==0x2185a200);
    assert(horizon_margin(0,155,195,143)==0.f);
    assert(horizon_margin(155,155,195,143)==0.f);
    const float east_margin=horizon_margin(141,155,195,143);
    const float west_margin=horizon_margin(155,141,195,258);
    assert(east_margin>0&&west_margin==-east_margin&&3*east_margin<.2f);
    // Route Adonf, the 155-row panel and its 141-row neighbour. Test
    // subpixel phases on both sides of a tilted, independently snapped edge.
    for(int phase=0;phase<256;++phase){
        auto snap=[&](float x){return std::round((2.25f*x+phase/256.f)*8.f)/8.f;};
        for(int row=42;row<=167;++row){
            auto line=[&](float top,float y,float margin){
                const auto bottom=snap(195.346f+margin);
                return bottom+(snap(top+margin)-bottom)*(167.644f-row)/(167.644f-y);
            };
            assert(line(202.143f,26.548f,east_margin)>=line(201.423f,41.483f,west_margin));
        }
    }
    std::puts("PASS coverage across 32256 snapped horizon edge samples");
    // Measured on Route Adonf. A row shared by two different crops must
    // project to the same pixel on both sides of the edge, also when tilted.
    const float f=horizon_fraction(229.9170f,84.7543f,95.9933f,143.f);
    assert(f==143.f/155.f);
    assert(horizon_fraction(12.f,12.f,12.f,143.f)==0.f);
    assert(horizon_fraction(12.f,0.f,14.f,143.f)==0.f);
    assert(horizon_fraction(12.f,0.f,6.f,157.f)==0.f);
    for(float bottom:{.000031f,.000042f,.000053f})
        for(float top:{.000030f,.000035f,.000060f})
            for(int rows:{141,143,155}){
                const float t=horizon_project(float(rows)/155.f,bottom,top);
                const float cut=bottom+t*(top-bottom);
                for(int y=0;y<=rows;++y){
                    const float local=t*horizon_project(float(y)/rows,bottom,cut);
                    const float full=horizon_project(float(y)/155.f,bottom,top);
                    assert(std::abs(full-local)*544.f<.001f);
                }
            }
    std::puts("PASS matching projected texture rows across 27 cropped panorama edges");
    // Deliberately unequal heights. The common row is measured from the bottom.
    constexpr u32 a=0xff1043e3u,b=0xffe83745u,common=0xff7c3d94u;
    u32 pixels[]{a,0,a,1,a,2,0,3,a,4};
    const unsigned edge=(132u<<16)|(2u<<8)|6u;
    horizon_column(pixels,2,5,edge,[&](unsigned page,unsigned u,int y){
        assert(page==132&&u==6&&y>=0&&y<=2);
        return y==2?b:0u;
    });
    assert(pixels[0]==a&&pixels[2]==a&&pixels[4]==a&&pixels[6]==0&&pixels[8]==common);
    assert(pixels[1]==0&&pixels[3]==1&&pixels[5]==2&&pixels[7]==3&&pixels[9]==4);
    u32 swapped=b;
    horizon_column(&swapped,1,1,edge,[&](unsigned,unsigned,int){return a;});
    assert(swapped==common);
    horizon_column(&swapped,1,1,0,[](unsigned,unsigned,int){std::abort();return 0u;});
    for(unsigned row=0;row<4;++row)for(unsigned i=0;i<16;++i){
        unsigned next=dome_neighbour(row*17+i,true);
        assert(next==(i+1)%16&&dome_neighbour(row*17+next,false)==i);
    }
    u32 east[]{a,0,a},west[]{b,b,b};
    const auto left=EffectRules::DomeEdge(4,0x2145,4,0x2185,63,225);
    const auto right=EffectRules::DomeEdge(4,0x2185,4,0x2145,64,219);
    horizon_column(east,1,3,right,[&](unsigned src,int u,int v){
        assert(src==(dome_edge_tag|0x2145)&&u==64&&v>=217&&v<=219);
        return b;
    });
    horizon_column(west,1,3,left,[&](unsigned src,int u,int v){
        assert(src==(dome_edge_tag|0x2185)&&u==63);
        return v==224?0u:a;
    });
    assert(east[0]==west[0]&&east[2]==west[2]&&east[0]==common&&east[1]==0&&west[1]==b);
    // Celtic Ruins joins the mirrored tile on page 6 (V=0..63)
    // to a tile on page 5 (V=64..127) with the same palette.
    u32 page5[64],page6[64];
    for(unsigned y=0;y<64;++y){
        page5[y]=0xff000000u|(y<<16);
        page6[y]=0xff000000u|(y<<8);
    }
    auto sky_texel=[](unsigned page,int u,int v){
        if(page==6){
            assert(u==75&&v>=0&&v<64);
            return 0xff000000u|(unsigned(v)<<8);
        }
        assert(page==5&&u==203&&v>=64&&v<128);
        return 0xff000000u|(unsigned(v-64)<<16);
    };
    horizon_column(page5,1,64,EffectRules::DomeEdge(5,8709,6,8709,75,63),sky_texel);
    horizon_column(page6,1,64,EffectRules::DomeEdge(6,8709,5,8709,203,127),sky_texel);
    for(unsigned y=0;y<64;++y){
        assert(page5[y]==page6[y]);
        assert(page5[y]==(0xff000000u|(y/2)*0x010100u));
    }
    std::puts("PASS Celtic Ruins: both sides of all 64 rows across sky pages");
    std::puts("PASS: panorama edge symmetry, coverage, unequal heights, stride, open edges");
}

static void check_depth_palette(){
    using namespace depth_palette;
    // Include every 8-bit channel, both clamps, every palette boundary
    // and the shorter final span from 12 to 15.
    for(int i=-256;i<=16*256;++i){
        Split s(i/256.f);
        assert(s.first<4&&s.weight<=256);
        const float reconstructed=levels[s.first]+s.weight*(levels[s.first+1]-levels[s.first])/256.f;
        assert(std::abs(reconstructed-std::clamp(i/256.f,0.f,15.f))<=.008f);
        for(unsigned k=0;k<256;++k){
            const u32 c=0xff000000u|k|((255-k)<<8)|(((3*k)&255)<<16);
            const u32 high=s.upper(c);
            for(int b=0;b<24;b+=8){
                const unsigned value=(c>>b)&255;
                const unsigned share=(value*s.weight+128)>>8;
                assert(((high>>b)&255)==share);
                assert((((c-high)>>b)&255)==value-share);
            }
        }
    }
    // Two neighbouring chunks express the same moving point relative
    // to different origins. They must agree at all depths, including
    // while the rest of the mesh spans several levels.
    struct Vertex {float x,y,z;};
    Layers layers;
    const u32 light[]={0xff808080,0xfffe8011,0xff909090};
    for(int z=-300;z<=8200;z+=2){
        std::array<u32,5> previous{};
        for(int origin:{0,2073}){
            const Vertex points[]={{0,0,-10000},{0,0,float(z-origin)},{0,0,10000}};
            std::array<float,16> basis{};
            basis[11]=1;basis[15]=float(origin);
            std::array<u32,5> weights{};
            unsigned passes=0;
            layers.draw(points,3,basis,21.f,1.f/512,light,[&](unsigned index,const u32* rgb,bool first){
                assert(first==(passes==0)&&index<5);
                ++passes;
                assert((rgb[1]>>24)==255);
                weights[index]=rgb[1]&0xffffffu;
            });
            assert(passes>=2&&passes<=4);
            u32 sum=0;
            for(auto w:weights)sum+=w;
            assert(sum==(light[1]&0xffffffu));
            if(origin)assert(previous==weights);
            previous=weights;
        }
    }
    // Rotate the view. A fixed chunk origin must not force all three
    // vertices to the same level. Repeat after a multi-layer draw to
    // catch stale scratch colours in the clamped cases.
    const Vertex triangle[]={{0,0,0},{8,4,0},{16,0,4}};
    std::array<float,16> basis{};
    basis[3]=.5f;basis[7]=1;basis[11]=.25f;basis[15]=7;
    unsigned active=0;
    layers.draw(triangle,3,basis,7.f,1.f,light,[&](unsigned i,const u32* rgb,bool first){
        assert(first==(i==0));
        assert((rgb[0]&0xffffffu)==(i==0?0x808080u:0u));
        assert((rgb[1]&0xffffffu)==(i==2?0xfe8011u:0u));
        assert((rgb[2]&0xffffffu)==(i==2?0x6c6c6cu:i==3?0x242424u:0u));
        active|=1u<<i;
    });
    assert(active==13);
    for(float distance:{-50.f,50.f}){
        basis[15]=distance;
        unsigned draws=0;
        layers.draw(triangle,3,basis,7.f,1.f,light,[&](unsigned i,const u32* rgb,bool first){
            assert(first&&i==(distance<0?0u:4u));
            assert(std::equal(rgb,rgb+3,light));
            ++draws;
        });
        assert(draws==1);
    }
    std::puts("PASS continuous depth palettes, RGB conservation and common chunk boundaries");
}

static void check_panels(){
    // All panel sizes in the Kindiak Park train, and the one-pixel limit.
    for(int w:{1,16,32,64})for(int h:{1,8,16,32,64}){
        std::vector<u32> original((w+2)*(h+2));
        const int out_w=2*w+1,out_h=2*h+1;
        std::vector<u32> expanded(out_w*out_h+2,0xaabbccddu);
        auto* out=expanded.data()+1;
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            u32 value=(x+13*y)*2654435761u;
            original[(y+1)*(w+2)+x+1]=(value&3)?value|0xff000000u:0;
        }
        filter_scene_cutout(original.data(),w,h);
        expand_panel(original.data(),w,h,out);
        assert(expanded.front()==0xaabbccddu&&expanded.back()==0xaabbccddu);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            const int i=(y+1)*(w+2)+x+1, j=(2*y+1)*out_w+(2*x+1);
            assert(out[j]==original[i]);
            if(x==w-1)continue;
            assert(out[j+1]>>24==((original[i]>>24)+(original[i+1]>>24)+1)/2);
            if((original[i]>>24)&&(original[i+1]>>24))
                for(unsigned c:{0,8,16}){
                    const u8 l=u8(original[i]>>c),r=u8(original[i+1]>>c),v=u8(out[j+1]>>c);
                    assert(v>=std::min(l,r)&&v<=std::max(l,r));
                }
        }
        for(int y=0;y<out_h;++y){
            assert(out[y*out_w]==out[y*out_w+1]);
            assert(out[(y+1)*out_w-1]==out[(y+1)*out_w-2]);
        }
        for(int x=0;x<out_w;++x){
            assert(out[x]==out[x+out_w]);
            assert(out[(out_h-1)*out_w+x]==out[(out_h-2)*out_w+x]);
        }
    }
    assert(panel_midpoint(0,0xffeeddccu,0,0)==0x80eeddccu);
    assert(panel_midpoint(0xffffffff,0xff000000,0xff000000,0xffffffff)==0xff000000);
    std::puts("PASS 20 panel layouts, source texels, half-coverage, gutters, bounds and halos");
}

static void check_solid_duplicates(){
    using namespace scene_geometry;
    IndexedMesh mesh;
    // The Kindiak arch has two copies of the same end cap with distinct IDs.
    mesh.vertices={{227,412,-993,1,0,0,4},{228,537,-991,1,0,63,4},
                   {341,412,-1055,1,63,0,4},{342,537,-1053,1,63,63,12}};
    auto clone=mesh.vertices;
    mesh.vertices.insert(mesh.vertices.end(),clone.begin(),clone.end());
    mesh.indices={0,1,2,2,1,3,4,5,6,6,5,7};
    MeshBatch batch{121,50,0,8,0,12};
    auto retained=[&]{
        std::vector<u16> indices;
        nfs4::graphics::append_solid_indices(mesh,batch,12,indices);
        assert(indices[0]==12&&indices[5]==15);
        return indices.size();
    };
    assert(retained()==6);
    ++mesh.vertices[4].color;
    assert(retained()==9);
    ++mesh.vertices[7].u;
    assert(retained()==12);
    mesh.vertices[4]=mesh.vertices[0];
    std::swap(mesh.indices[6],mesh.indices[7]);
    assert(retained()==12);
    std::puts("PASS duplicate opaque corners, different lighting, UVs and winding");
}
int main(){
    check_solid_duplicates();
    check_panels();
    check_depth_palette();
    check_panorama();
    check_tiles();
    check_division();
    check_sort();
    static NoDevices bus;
    static Memory ram(bus);
    check_start_camera(ram);
    check_lighting(ram);
    constexpr u32 record=0x80124000,pmx=0x80123000;
    ram.WriteU8(record+2,32);
    for(int first:{0,31})for(int tick=0;tick<32;++tick){
        std::array<u16,4> uv{};
        for(int j=0;j<4;++j){
            const int base=j%2?31-first:first;
            ram.WriteU8(record+4+j,u8(base));
            uv[j]=u16((base+tick)*256+12+j);
        }
        int top=tick,bottom=tick+31;
        SceneScroll window;
        assert(window.bind(ram,record,pmx,uv,top,bottom));
        assert(top==0&&bottom==31&&window.period==32);
        for(int frame=0;frame<=32;++frame){
            ram.WriteU8(pmx+1,u8(first+frame%32));
            window.update(ram);
            assert(window.row==frame%32);
            for(int j=0;j<4;++j){
                assert((uv[j]>>8)+window.row==ram.ReadU8(record+4+j)+frame%32);
                assert((uv[j]&255)==12+j);
            }
        }
        ram.WriteU8(pmx+1,255);
        window.update(ram);
        assert(window.row==0);
        uv[2]+=256;
        const auto saved=uv;
        assert(!window.bind(ram,record,pmx,uv,top,bottom)&&uv==saved);
    }
    Vertex tri[3]{};
    tri[1].x=10;tri[2].y=10;
    for(auto& p:tri){p.decal=true;p.q=p.inv_depth=.01f;}
    tri[2].q=.011f;
    adjust_ground_depth(tri,3);
    assert(std::abs(tri[0].inv_depth-.01005f)<1.e-7f);
    tri[2].q=.3f;
    adjust_ground_depth(tri,3);
    assert(std::abs(tri[0].inv_depth-.01005f*1.02f)<1.e-7f);

    constexpr u32 stream=0x8013fdbc,channel=0x80013004,header=0x80019000;
    ram.WriteU32(stream,0x80019080);
    ram.WriteU32(channel-4,header);
    assert(can_release_stream(ram,channel));
    for(u32 invalid:{0u,0xf110f140u,0x801ffffdu,0xfffffffeu}){
        assert(!can_release_stream(ram,invalid));
        ram.WriteU32(channel-4,invalid);
        assert(!can_release_stream(ram,channel));
        ram.WriteU32(channel-4,header);
        ram.WriteU32(stream,invalid);
        assert(!can_release_stream(ram,channel));
        ram.WriteU32(stream,0x80019080);
    }
    ram.WriteU32(header,0xfffffffe);
    assert(!can_release_stream(ram,channel));
    std::puts("PASS: 64 scrolling starts, 33 rows each, invalid UVs, depth slope and stream release");
}
