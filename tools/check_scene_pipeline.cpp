// c++ -std=c++17 -O2 tools/check_scene_pipeline.cpp -o check-scene
#include "../shared/graphics/track_geometry.hpp"
#include "../shared/graphics/scene_view.hpp"
#include "../shared/graphics/scene_passes.hpp"
#include "../shared/graphics/track_lighting.hpp"
#include "../shared/graphics/mesh_batches.hpp"
#include "../shared/graphics/surface_rules.hpp"
#include <cassert>
#include <cstdio>

using namespace nfs4::graphics;
using Rules=SurfaceRules;

static void visibility(){
    TrackGeometry level;
    level.slices.resize(1);
    level.chunks.resize(6);
    auto& base=level.chunks[0];
    base.visibility={1,2,3,4,5,0x2001,0x4001,0x6001,0x801};
    for(int i=1;i<=4;++i)level.chunks[i].origin[2]=i*32768;
    level.chunks[5].origin[2]=-32768;
    TrackView view{};
    for(int i=0;i<3;++i)view.axes[i][i]=65536;
    view.near_distance_squared=4;
    view.far_distance_squared=9;
    view.line_distance_squared=4;
    std::vector<VisibleChunk> visible;
    select_chunks(level,view,visible);
    assert(visible.size()==5);
    assert(visible[0].index==1 && visible[0].lines && !visible[0].low_detail);
    assert(visible[1].index==2 && !visible[1].lines && !visible[1].low_detail);
    assert(visible[2].index==3 && visible[2].low_detail && !visible[2].lines);
    assert(!visible[3].terrain && visible[3].objects && visible[4].terrain && !visible[4].objects);
    SceneView frame{};
    frame.camera=view;
    for(unsigned percent:{75u,100u,150u,200u,100u}){
        race_options.draw=percent;
        assert(frame.begin(level,0,0,190,160,120));
        assert(frame.chunks.size()==(percent==75?4:percent==100?5:6));
        assert(frame.camera.far_distance_squared==9);
        if(percent>=100)assert(race_options.distance_squared(~0u)==~0u);
    }
    auto authored=level;
    authored.chunks[0].visibility={1,2,3};
    authored.chunks[1].visibility={1,2,3,4,4,0x805};
    frame.camera.far_distance_squared=~0u;
    for(unsigned percent:{75u,100u,200u}){
        race_options.draw=percent;
        assert(frame.begin(authored,0,0,190,160,120));
        assert(frame.chunks.size()==(percent==75?2:percent==100?3:4));
    }
    struct Ram {
        unsigned ReadU32(unsigned){return 0;}
        unsigned ReadU16(unsigned){return 0;}
        unsigned ReadU8(unsigned){return 0;}
    } ram;
    const int registers[]={4080,4080,4080,-128,16777216,2048};
    TrackLighting light;
    light.setup(ram,0,100,registers);
    auto original=light.daylight(0,200);
    assert(original!=0);
    race_options.fog=200;
    light.setup(ram,0,100,registers);
    assert(light.daylight(0,400)==original&&light.daylight(0,200)<original);
    race_options.fog=0;
    light.setup(ram,0,100,registers);
    assert(light.daylight(0,5000)==0);
    race_options={};
    // A sign moving off its post must not inherit the next scratch matrix.
    auto transform=track_transform(view,{1024,2048,3072});
    std::array<float,9> axes{};
    std::array<int,9> live{0,65536,0,-65536,0,0,0,0,65536};
    orient_object(transform,axes,[&](unsigned i){return live[i];});
    live.fill(0);
    assert(axes[1]==1 && axes[3]==-1 && transform[0][1]==1 && transform[1][0]==-1);
    assert(transform[3][0]==1 && transform[3][1]==2 && transform[3][2]==3);
    ObjectInstance prop{};
    prop.frame_interval=4;
    prop.frames={{{0,1024,0},{0,0,0,1}},{{2048,1024,0},{0,0,0,-1}}};
    auto midway=object_transform(view,prop,2);
    assert(midway[3][0]==1 && midway[3][1]==1 && midway[0][0]==1);
    view.chunk=6;
    select_chunks(level,view,visible);
    assert(visible.empty());
}

static void extended_distance(){
    // The game's row is full before extending visibility. Only the native
    // pass can grow, and a section seen from both directions must draw once.
    struct Storage {
        TrackGeometry track;
        std::vector<ChunkBatches> chunks;
        std::vector<BatchList> objects;
    } data;
    auto& level=data.track;
    level.slices.resize(1);
    level.chunks.resize(100);
    data.chunks.resize(100);
    for(unsigned i=0;i<100;++i){
        auto& c=level.chunks[i];
        c.origin[2]=int(i+1)*32768;
        for(unsigned j=0;j<36;++j)c.visibility.push_back((i+j)%100);
        data.chunks[i].far.push_back({});
    }
    level.chunks.back().origin[2]=-32768;
    SceneView view{};
    for(int i=0;i<3;++i)view.camera.axes[i][i]=65536;
    view.camera.near_distance_squared=225;
    view.camera.line_distance_squared=16;
    view.camera.far_distance_squared=225;
    std::vector<unsigned> gameplay;
    for(unsigned percent:{75u,100u,125u,150u,200u,300u,400u,0u,200u}){
        race_options.draw=percent;
        assert(view.begin(level,0,0,190,160,120));
        std::vector<unsigned> state;
        for(const auto& c:view.chunks)state.push_back(visibility_word(c));
        if(!percent||percent>=200){
            if(gameplay.empty())gameplay=state;
            assert(state==gameplay&&state.size()==30);
        }
        const unsigned expected=percent?15*percent/100:99;
        assert(view.distant_chunks.size()+state.size()==expected);
        std::bitset<1024> seen;
        for(auto c:view.chunks)seen.set(c.index);
        for(auto c:view.distant_chunks){
            assert(c.terrain&&!c.objects&&!c.low_detail&&c.lines);
            assert(c.index<expected&&!seen[c.index]);
            seen.set(c.index);
        }
        unsigned visits=0;
        visit_world(view,data,[&](const auto&,const auto&,const BatchList& ground,const BatchList*,const BatchList*){
            if(visits>=state.size())assert(!ground.empty());
            ++visits;
        });
        assert(visits==expected);
    }
    race_options.draw=0;
    // No numeric distance threshold, even past a saturated 32-bit square.
    level.chunks[70].origin[2]=2147483647;
    view.camera.camera[2]=-32768;
    assert(view.begin(level,0,0,190,160,120));
    assert(std::any_of(view.distant_chunks.begin(),view.distant_chunks.end(),[](auto c){return c.index==70;}));
    view.camera.chunk=100;
    assert(!view.begin(level,0,0,190,160,120)&&view.chunks.empty()&&view.distant_chunks.empty());
    race_options={};
}

static void scaled_scenery(){
    struct Storage {
        TrackGeometry track;
        std::vector<ChunkBatches> chunks;
        std::vector<BatchList> objects;
    } data;
    auto& track=data.track;
    track.slices.resize(1);
    track.chunks.resize(3);
    data.chunks.resize(3);
    track.objects.resize(1);
    data.objects.resize(1);
    // Local LOD, objects-only row, then a section missing from the row.
    track.chunks[0].visibility={0,0x2001};
    for(unsigned i=0;i<3;++i){
        track.chunks[i].origin[2]=int(i+1)*32768;
        auto& mesh=data.chunks[i];
        mesh.near.push_back({i});mesh.far.push_back({99});mesh.lines.push_back({});
    }
    ObjectInstance tree{};
    tree.chunk=2;tree.type=9;tree.flags=1;tree.rotation={0,512,256,7};
    // Full detail at 100% is 64 mesh units. Each tree extends 10 units
    // from its pivot, including the one whose pivot is beyond the limit.
    for(int distance:{74,90,106,138,202,266,2800}){
        tree.position={0,0,distance*1024};
        track.instances.push_back(tree);
    }
    tree.position={4000,0,0}; // mesh reaches past the original side plane
    track.objects[0].radius=5;
    track.instances.push_back(tree);
    tree.position={0,0,-90000000};
    track.instances.push_back(tree);
    tree.position={0,0,10240};tree.type=5; // displaced sign
    track.instances.push_back(tree);
    SceneView view{};
    for(unsigned i=0;i<3;++i)view.camera.axes[i][i]=65536;
    view.camera.near_distance_squared=4;
    view.camera.far_distance_squared=144;
    track.chunks.emplace_back();
    track.chunks.back().origin[2]=9*32768;
    data.chunks.emplace_back();
    data.chunks.back().near.push_back({3});
    data.chunks.back().lines.push_back({});
    track.chunks[0].visibility.push_back(3);
    for(unsigned draw:{75u,100u,125u,150u,200u,300u,400u,0u,100u}){
        race_options.draw=draw;
        assert(view.begin(track,1,1,190,160,120));
        assert(view.chunks.size()==(draw==75?2:3));
        if(draw!=75)assert(!view.chunks[1].terrain);
        view.add_scenery(track,[](const ObjectInstance& o){return o.type==5;});
        unsigned expected=1;
        for(unsigned threshold:{100u,125u,150u,200u,300u,400u,4375u})
            if(!draw||draw>=threshold)++expected;
        assert(view.objects.size()==expected&&view.palette_count(0)==8);
        assert(view.objects[0].transform[1][1]==2);
        if(draw!=75){
            view.add_object(0,{0,0,74*1024},15,true,[](unsigned i){return i%4?0:-65536;});
            assert(view.objects[0].light==15&&view.objects[0].axes[0]==-1);
        }
        if(draw)view.add_object(0,{0,0,2800*1024},0,false,[](unsigned){return 0;});
        assert(view.objects.size()==expected);
        unsigned road_mask=0,props=0;
        visit_world(view,data,[&](const auto&,const auto&,const BatchList& ground,
                                  const BatchList* scenery,const BatchList* lines){
            if(!scenery){++props;return;}
            assert(ground.size()==1&&ground[0].page<4&&lines);
            unsigned bit=1u<<ground[0].page;
            assert(!(road_mask&bit));
            road_mask|=bit;
        });
        // The objects-only section never contributes asphalt or markings.
        // Section 3 remains in the game list, but only Unlimited can see it.
        unsigned roads=draw?std::min(3u,2*draw/100):4u;
        assert(road_mask==(((1u<<roads)-1)&~2u)&&props==expected);
    }
    race_options={};
}

static void road_sightlines(){
    struct Storage {
        TrackGeometry track;
        std::vector<ChunkBatches> chunks;
        std::vector<BatchList> objects;
    } data;
    auto& track=data.track;
    track.chunks.resize(8);
    data.chunks.resize(8);
    const int z[]={-10,10,20,30,40,50,60,-20};
    for(unsigned i=0;i<8;++i){
        auto& c=track.chunks[i];
        c.origin={(i==4?32:0)*1024,0,z[i]*1024};
        c.first_slice=i;
        track.slices.push_back({c.origin,std::uint8_t(i),{120,0,0}});
        c.bounds={{{-4,0},{4,0},{4,10},{-4,10}}};
        data.chunks[i].near.push_back({i});
    }
    // The straight crosses the lap boundary. After a bend, section 5 is
    // aligned with the eye again but disconnected. Section 6 is an authored
    // crossing. A neighbouring gameplay row must not reveal section 5.
    track.chunks[0].visibility={0,1,0x802,6};
    track.chunks[1].visibility={4,5};
    track.slices[7].right={-120,0,0};
    track.objects.resize(1);
    data.objects.resize(1);
    for(unsigned i:{3u,5u,~0u}){
        ObjectInstance prop{};
        prop.chunk=i;
        prop.position={0,0,i==3?30000:i==5?45000:50000};
        track.instances.push_back(prop);
    }
    SceneView frame;
    for(unsigned i=0;i<3;++i)frame.camera.axes[i][i]=65536;
    frame.camera.near_distance_squared=frame.camera.far_distance_squared=100;
    const auto connected=connected_sections(track,frame.camera);
    assert(connected[7]&&connected[0]&&connected[1]&&connected[2]&&connected[3]);
    assert(!connected[4]&&!connected[5]&&!connected[6]);
    for(unsigned distance:{200u,400u,0u}){
        race_options.draw=distance;
        assert(frame.begin(track,0,0,190,160,120));
        assert(std::any_of(frame.chunks.begin(),frame.chunks.end(),[](auto c){return c.index==5;}));
        unsigned mask=0;
        visit_world(frame,data,[&](const auto&,const auto&,const BatchList& road,const BatchList*,const BatchList*){
            mask|=1u<<road[0].page;
        });
        assert(mask==((1u<<0)|(1u<<1)|(1u<<2)|(1u<<3)|(1u<<6)));
        frame.add_scenery(track,[](const auto&){return false;});
        assert(frame.objects.size()==2);
        assert(frame.objects[0].origin[2]==30000&&frame.objects[1].origin[2]==50000);
    }
    // A returning road inside the horizontal cone still faces away.
    track.slices[3].right={-120,0,0};
    assert(!connected_sections(track,frame.camera)[3]);
    // Look back along the same straight, crossing the start line. The
    // other side of the fold stays hidden even when driving in reverse.
    track.slices[3].right={120,0,0};
    frame.camera.chunk=2;
    frame.camera.camera[2]=25*1024;
    const auto reverse=connected_sections(track,frame.camera);
    assert(reverse[1]&&reverse[0]&&reverse[7]&&!reverse[6]);
    // A different camera must not inherit the first camera's crossing.
    assert(frame.begin(track,1,0,190,160,120));
    assert(frame.hidden_terrain[6]);
    race_options={};
}

static void roadside_visibility(){
    TrackGeometry track;
    // A narrow straight, a bend to the right and the returning leg.
    const int x[]={0,0,0,12,18,25,25,0};
    const int z[]={0,10,20,30,40,50,30,-10};
    track.chunks.resize(8);
    for(unsigned i=0;i<8;++i){
        auto& c=track.chunks[i];
        c.origin={x[i]*1024,0,z[i]*1024};
        c.bounds={{{-2,0},{2,0},{-2,10},{2,10}}};
        c.first_slice=i;
        track.slices.push_back({c.origin,std::uint8_t(i),{120,0,0}});
    }
    track.slices[5].right={-120,0,0};
    track.slices[7].right={-120,0,0};
    track.chunks[0].visibility={0,0x4001,2,0x803,0x2006};
    track.objects.resize(1);
    const auto tree=[&](unsigned i,int y){
        auto& o=track.instances.emplace_back();
        o.chunk=i;o.type=9;o.rotation={0,256,256,0};
        o.position={x[i]*1024,y*1024,z[i]*1024};
    };
    tree(1,4); // Visible ground with the stock object LOD disabled.
    tree(3,0); // Around the bend, with the base below the camera.
    tree(3,8); // Would float above a hidden hillside.
    tree(5,0); // On a different leg.
    tree(6,8); // Authored objects-only crossing.
    SceneView frame{};
    frame.camera.camera[1]=2*1024;
    for(unsigned i=0;i<3;++i)frame.camera.axes[i][i]=65536;
    frame.camera.near_distance_squared=1;
    frame.camera.far_distance_squared=100;
    for(unsigned draw:{75u,100u,125u,150u,200u,300u,400u,0u,75u}){
        race_options.draw=draw;
        assert(frame.begin(track,0,0,190,160,120));
        assert(frame.hidden_terrain[3]&&frame.hidden_terrain[5]&&frame.hidden_terrain[6]);
        assert(std::any_of(frame.chunks.begin(),frame.chunks.end(),[](auto c){return c.index==1&&!c.objects;}));
        frame.add_scenery(track,[](const auto&){return false;});
        assert(frame.objects.size()==(draw&&draw<=100?1u:3u));
        assert(frame.objects[0].origin==track.instances[0].position);
        if(frame.objects.size()==3){
            assert(frame.objects[1].origin==track.instances[1].position);
            assert(frame.objects[2].origin==track.instances[4].position);
        }
    }
    race_options={};
}

static void surfaces(){
    for(unsigned sel=0;sel<65536;++sel){
        for(unsigned flags:{0u,0x10u,0x810u,0x3f0u,0x80u,0xc0u,0x8880u,0xffffu}){
            unsigned expected=(flags&0x8000)?sel>>8:sel&255;
            if(flags&0x3f0){
                expected&=flags>>4;
                for(int i=0;i<3 && !(expected&3);++i)expected>>=2;
            }
            assert(Rules::Variant(sel,flags,flags)==(expected&3));
        }
        assert(Rules::ShadowLayer(sel,false)==int((sel>>1)+40));
        assert(Rules::ShadowLayer(sel,true)==int((sel>>3)+40));
        for(bool divided:{false,true}){
            const float depth=sel*Rules::ShadowScale(divided);
            assert(depth==sel*(divided?.25f:1.f));
            assert(Rules::GroundBias(depth)==std::min(16.f,depth*.04f));
            assert(Rules::ContactBias(depth)==std::min(20.f,depth*.077f));
        }
    }
    for(int col=0;col<256;++col)for(int normal=-160;normal<=160;++normal){
        const int start=col+64,window=start&128;
        assert(Rules::PrimaryU(start,window,normal)==std::clamp(start+normal,window,window+127));
        assert(Rules::PrimaryU(start,col&128,normal)==(col&128)+std::clamp(64+(col&127)+normal,0,127));
        assert(Rules::PrimaryV(col,normal)==std::clamp(col+normal,0,255));
        assert(Rules::SecondaryU(col,normal)==std::clamp(64+(col&127)+normal,0,255));
    }
    assert(Rules::UseSkin(Rules::HasSkinShift(0x22),0));
    assert(!Rules::UseSkin(true,1) && !Rules::HasOverlays(0x22));
    assert(!Rules::UsePlate(0,true,2) && !Rules::UsePlate(3,false,2));
    assert(Rules::UsePlate(0,false,2) && Rules::PlateOffset(2)==0x3fe);
    assert(Rules::ArchShade(5,32,1) && !Rules::ArchShade(4,32,1));
}

int main(){
    visibility();
    extended_distance();
    scaled_scenery();
    road_sightlines();
    roadside_visibility();
    surfaces();
    std::puts("PASS visibility, rigid and animated props, overlays, environment maps and shadow depths");
}
