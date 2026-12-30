// c++ -std=c++17 -O2 tools/check_scene_passes.cpp -o check-passes
#include "../shared/graphics/scene_passes.hpp"
#include <cassert>
#include <cstdio>
#include <tuple>

using namespace nfs4::graphics;

struct World : SceneView {unsigned generation=1;};
struct Storage {
    TrackGeometry track;
    std::vector<ChunkBatches> chunks;
    std::vector<BatchList> objects;
};
static SceneBatch batch(unsigned id,int blend=-1){
    return {id,0,4,0,6,false,false,true,blend,0};
}

using Event=std::tuple<unsigned,float,bool,bool,int,unsigned,unsigned>;
static std::vector<Event> collect(World& view,const Storage& storage,bool worker){
    const unsigned terrain=42,car=71;
    const auto lens=view.projection(320,240);
    ScenePasses<unsigned> passes;
    SceneInstance current{};
    std::vector<Event> events;
    std::array<float,4> plane{1,0,0,-3};
    auto emit=[&](unsigned buffer,const SceneBatch& draw,const ClipBasis& basis,bool write,
                  bool palette,unsigned tint,const std::array<float,4>* clip){
        if(draw.page==5){
            assert(!write && !palette);
            assert(basis[14]<basis[15]-2);
        }
        if(buffer==car)assert(tint==0x12345678 && clip==&plane && !palette);
        else assert(buffer==terrain && tint==0xffffffff && !clip);
        if(draw.page==8)assert(current.axes && (*current.axes)[0]==-1);
        events.emplace_back(draw.page,basis[15],write,palette,current.light,tint,buffer);
    };
    TriangleCounts counts;
    if(worker){
        WorldPlan plan;
        plan.encode(view,storage,320,240);
        assert(plan.generation==1 && plan.width==320 && plan.height==240);
        counts=passes.consume(plan,terrain,current,emit);
        assert(!plan.generation);
    }else{
        counts=prepare_world(view,storage,lens,[&](const auto& basis,const auto& pose,bool depth,const auto& list){
            current=pose;
            return passes.submit(terrain,list,basis,pose,depth,depth,emit);
        });
    }
    assert(counts.ground==8 && counts.objects==6);
    // Depth 40 on a car is depth 10 in track units. Ties keep the earlier
    // terrain surface ahead of later car layers in the transparent pass.
    ClipBasis car_basis{};
    car_basis[15]=40;
    const BatchList parts{batch(9),batch(10,1),batch(11,3)};
    current={{},12,nullptr};
    assert(passes.submit(car,parts,car_basis,current,true,false,emit,0.25f,0x12345678,&plane)==6);
    passes.flush(current,emit);
    const auto n=events.size();
    passes.flush(current,emit);
    assert(events.size()==n);
    return events;
}

int main(){
    Storage storage;
    storage.track.chunks.resize(3);
    storage.track.chunks[0].origin[2]=10240;
    storage.track.chunks[1].origin[2]=20480;
    storage.chunks.resize(3);
    // Missing detailed mesh falls back to the far mesh. The second
    // section must use its detailed mesh even when the game marks it far.
    storage.chunks[0].far={batch(2),batch(3,2)};
    storage.chunks[0].scenery={batch(4)};
    storage.chunks[0].lines={batch(5)};
    storage.chunks[1].near={batch(6)};
    storage.chunks[1].far={batch(1)};
    storage.chunks[2].near={batch(99)};
    storage.objects={{batch(7),batch(8,1)}};
    World view;
    for(unsigned i=0;i<3;++i)view.camera.axes[i][i]=65536;
    view.camera.far_distance_squared=16;
    storage.track.slices.resize(1);
    storage.track.chunks[0].visibility={0,1,0x2002};
    storage.track.chunks[2].origin[2]=-32768;
    assert(view.begin(storage.track,2,9,160,160,120));
    assert(view.chunks.size()==2&&view.distant_chunks.empty());
    // Force low detail in the gameplay snapshot without moving the
    // surfaces whose exact depths are compared with the car below.
    for(auto& chunk:view.chunks)chunk.low_detail=true;
    view.chunks.push_back({2,false,true,false,false});
    assert(visibility_word(view.chunks[0])==0x03000000u);
    assert(visibility_word(view.chunks[2])==0x02040002u);
    int sign=-65536;
    view.add_object(0,{0,0,30720},17,true,[&](unsigned i){return i%4?0:sign;});
    sign=65536;
    assert(view.palette_count(2)==18);
    const auto direct=collect(view,storage,false);
    assert(direct==collect(view,storage,true));
    const unsigned expected[]{2,4,5,6,7,9,8,3,10,11};
    assert(direct.size()==std::size(expected));
    for(unsigned i=0;i<direct.size();++i){
        assert(std::get<0>(direct[i])==expected[i]);
        if(i>=6)assert(!std::get<2>(direct[i]));
    }
    assert(std::get<4>(direct[6])==17 && std::get<4>(direct[7])==-1);
    assert(view.begin(storage.track,3,10,192,145,110));
    assert(view.objects.empty() && view.chunks.size()==2);
    view.camera.chunk=3;
    assert(!view.begin(storage.track,4,11,160,160,120) && view.view==-1);
    std::puts("PASS immediate and worker commands, LOD, road bias, prop snapshots, car depth, stable ties and camera reset");
}
