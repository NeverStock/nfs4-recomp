#include "race_scene_render.hpp"
#include "vehicle_source.hpp"
#include "../shared/graphics/view_daylight.hpp"
#include <cstddef>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace nfs4vita {
using nfs4::graphics::TrackLighting;
namespace {
struct Callbacks {
    std::uintptr_t (*texture)();
    void (*upload)(std::uintptr_t,int,int,int,int,const u32*);
    std::uintptr_t (*mesh)(const mesh::Vertex*,unsigned,const u16*,unsigned);
    void (*release)(std::uintptr_t);
    void (*draw)(std::uintptr_t,std::uintptr_t,unsigned,unsigned,unsigned,int,int,const float*,const u32*,unsigned,float,float);
    unsigned (*read_file)(const char*,u8*,unsigned);
    void (*log)(const char*);
};

Callbacks callbacks{};
const u16* vram_words=nullptr;
std::array<TrackLighting,2> lights;
const TrackLighting* current_light=nullptr;
nfs4::graphics::ViewDaylight view_daylight;
const scene_geometry::SceneMemory* current_memory=nullptr;

// Packed per-frame shader offsets. The track owns the animation records.
std::vector<u8> scroll_offsets;

struct DesktopSceneBackend {
    using Texture=std::uintptr_t;
    // Object poses stay in the view until both opaque and transparent passes finish.
    using Instance=nfs4::graphics::SceneInstance;
    static inline Instance instance{};
    static inline bool graded=false;
    static void set_graded(bool value){graded=value;}

    struct Buffers {
        std::uintptr_t handle=0;
        std::vector<mesh::Vertex> vertices;
        Buffers()=default;
        Buffers(const Buffers&)=delete;
        Buffers& operator=(const Buffers&)=delete;
        ~Buffers(){if(handle)callbacks.release(handle);}

        bool upload(const scene_geometry::ResidentMeshData& data){
            if(data.indices.empty())return true;
            vertices=data.vertices;
            handle=callbacks.mesh(data.vertices.data(),unsigned(data.vertices.size()),
                                  data.indices.data(),unsigned(data.indices.size()));
            return handle!=0;
        }
    };

    static Texture create_texture(bool){return callbacks.texture();}
    static void destroy_texture(Texture texture){callbacks.release(texture);}
    static void upload_texture(Texture texture,int x,int y,int w,int h,const u32* pixels){
        callbacks.upload(texture,x,y,w,h,pixels);
    }
    static void retire(){} // Queued frames keep their own managed resource references.

    template<class Driver,class Storage>
    static void submit_batch(const Storage& storage,const Buffers& buffers,
                             const nfs4::graphics::SceneBatch& batch,const scene_geometry::ClipBasis& basis,
                             bool write,bool,u32,const std::array<float,4>*){
        set_graded(batch.graded);
        draw(storage.textures.texture(batch.page,0),buffers,batch.first_vertex,batch.vertex_count,
             batch.first_index,batch.index_count,batch.two_sided,batch.cutout,batch.blend,basis,write);
    }

    static void draw(Texture texture,const Buffers& buffers,unsigned first_vertex,unsigned vertices,
                     unsigned first_index,unsigned count,bool two_sided,bool cutout,int blend,
                     const scene_geometry::ClipBasis& basis,bool write_depth){
        const int flags=(two_sided?1:0)|(cutout?2:0)|(write_depth?4:0);
        static std::vector<u32> colors;
        colors.resize(vertices);
        const auto points=buffers.vertices.cbegin()+first_vertex;
        const auto store=[](unsigned i,const mesh::Vertex& v,u32 rgb){
            colors[i]=(rgb&0xffffffu)|(u32(scroll_offsets[v.color>>16])<<24);
        };
        if(!view_daylight.shade(*current_light,points,vertices,instance.light,basis,store)){
            for(unsigned i=0;i<vertices;++i){
                const auto& v=points[i];
                const float z=basis[3]*v.x+basis[7]*v.y+basis[11]*v.z+basis[15];
                store(i,v,current_light->sample(*current_memory,instance.origin,v,instance.light,z,instance.axes));
            }
        }
        callbacks.draw(texture,buffers.handle,first_vertex,first_index,count,flags,blend,basis.data(),
                       colors.data(),vertices,current_light->near_depth,graded?current_light->scale:0.f);
    }
};

// The process owns the bridge. Only an explicit reset may call back into managed code.
const auto renderer=new RaceSceneRenderer<DesktopSceneBackend>();
const scene_geometry::TrackGeometry* track=nullptr;
std::array<RaceSceneFrame,2> frames;
std::unordered_map<u32,unsigned> object_definitions;
unsigned frame_number=0;

bool read_file(void*,const char* path,std::vector<u8>& raw){
    const auto bytes=callbacks.read_file(path,nullptr,0);
    if(!bytes)return false;
    raw.resize(bytes);
    return callbacks.read_file(path,raw.data(),bytes)==bytes;
}
}

void log_line(const char* format,...){
    char message[256];
    std::va_list args;
    va_start(args,format);
    std::vsnprintf(message,sizeof(message),format,args);
    va_end(args);
    callbacks.log(message);
}

[[noreturn]] void unavailable(const char* service,u32){
    log_line("%s",service);
    std::abort();
}

u16 sample_page(unsigned page,unsigned clut,int u,int v){
    const unsigned depth=(page>>7)&3,x=(page&15)*64,y=((page&16)*16+v)&511;
    const auto* row=vram_words+y*1024;
    if(depth>=2)return row[(x+u)&1023];
    const unsigned shift=depth?1:2,bits=depth?8:4;
    const unsigned word=row[(x+(u>>shift))&1023];
    const unsigned index=(word>>((u&((1u<<shift)-1))*bits))&((1u<<bits)-1);
    return vram_words[((clut>>6)&511)*1024+(((clut&63)*16+index)&1023)];
}
}

using namespace nfs4vita;
using scene_geometry::SceneMemory;

static_assert(sizeof(mesh::Vertex)==36 && offsetof(mesh::Vertex,left)==28);
EXPORT void nfs4_scene_init_v4(const Callbacks* services){callbacks=*services;}

EXPORT void nfs4_scene_reset(){
    renderer->reset();
    track=nullptr;
    object_definitions.clear();
    scroll_offsets.clear();
    for(auto& frame:frames)frame.view=-1;
}

EXPORT int nfs4_scene_load_v4(const u8* ram,unsigned size,const u16* vram,const char* name,
                              u32 animations,u32 animation_count){
    SceneMemory memory(ram,size);
    vram_words=vram;
    track=renderer->load(name,memory,[](const char* path,scene_geometry::TrackScene& result){
        return scene_geometry::load_track_scene(path,read_file,nullptr,result);
    },{animations,animation_count});
    vram_words=nullptr;
    object_definitions.clear();
    if(track){
        scroll_offsets.assign(renderer->scrolls().size()+1,0);
        const u32 definitions=memory.ReadU32(0x8013e7bc);
        for(unsigned i=0;i<track->objects.size();++i)
            object_definitions.emplace(memory.ReadU32(definitions+4*i),i);
    }
    return track?1:0;
}

EXPORT float nfs4_wheel_depth_v1(const u8* ram,unsigned size,u32 owner,unsigned slot,
                                u32 axes,u32 origin,u32 mesh){
    if(!ram||!nfs4::graphics::wheel_depth::is_wheel(slot))return 0;
    SceneMemory memory(ram,size);
    scene_geometry::CameraSpaceTransform wheel;
    if(!scene_geometry::read_car_transform(memory,axes,origin,wheel))return 0;
    return nfs4::graphics::wheel_depth::offset(VehicleSource{memory},owner,slot,axes,origin,mesh,wheel);
}

// The first part always starts a fresh pose, including in mirrors. The
// renderer only receives temporary projected transforms, never physics state.
EXPORT int nfs4_present_part_v3(const u8* ram,unsigned size,u32 owner,unsigned slot,
        u32 axes,u32 origin,u32 mesh,int first,unsigned camera,int32_t* output,float* bias,float* trace){
    // Centre and depth gradient followed by the signed arch plane in wheel space.
    std::fill_n(bias,8,0.f);
    if(!ram||slot>=57)return 0;
    SceneMemory m(ram,size);
    const nfs4::graphics::VehiclePart draw{owner,slot,axes,origin,mesh};
    static thread_local nfs4::graphics::VehiclePart::Pose pose;
    scene_geometry::CameraSpaceTransform part;
    std::array<float,3> gradient{};
    std::array<float,4> clip{};
    const auto result=draw.prepare<false>(VehicleSource{m},
        camera<frames.size()?&frames[camera].camera:nullptr,first!=0,pose,part,*bias,gradient,clip);
    if(first&&trace){
        trace[0]=pose.valid;
        for(unsigned i=0;i<4;++i){
            trace[1+i]=pose.before[i];trace[5+i]=pose.after[i];trace[9+i]=pose.travel[i];
        }
    }
    if(draw.wheel()){
        std::copy(clip.begin(),clip.end(),bias+4);
        std::copy(gradient.begin(),gradient.end(),bias+1);
    }
    if(result!=nfs4::graphics::VehiclePart::Result::moved)return 0;
    for(int i=0;i<12;++i){
        const float unit=i<9?65536.f:256.f;
        output[i]=int32_t(std::round(part[i/3][i%3]*(i%3==1?-unit:unit)));
    }
    return 1;
}

EXPORT int nfs4_scene_view_slot_v4(const u8* ram,unsigned size,u32 view,u32 context,
                          float lens,float centre_x,float centre_y,u32* state,unsigned slot,const int* fog,
                          unsigned draw_percent,unsigned fog_percent){
    if(slot>=frames.size())return 0;
    nfs4::graphics::race_options.draw=draw_percent?std::clamp(draw_percent,75u,400u):0;
    nfs4::graphics::race_options.fog=fog_percent?std::clamp(fog_percent,75u,200u):0;
    auto& frame=frames[slot];
    frame.view=-1;
    SceneMemory memory(ram,size);
    if(!track||!scene_geometry::read_track_view(memory,view,context,frame.camera)||
       !frame.begin(*track,int(memory.ReadU32(view)),memory.ReadU32(0x80111ee8),lens,centre_x,centre_y))return 0;
    frame.add_scenery(*track,[&](const auto& object){return scene_geometry::displaced(memory,object);});
    lights[slot].setup(memory,view,lens,fog);
    frame.cars.clear();
    *state++=unsigned(frame.chunks.size());
    for(const auto& chunk:frame.chunks)*state++=nfs4::graphics::visibility_word(chunk);
    return 1;
}

EXPORT int nfs4_scene_view_slot_v3(const u8* ram,unsigned size,u32 view,u32 context,
                          float lens,float centre_x,float centre_y,u32* state,unsigned slot,const int* fog){
    return nfs4_scene_view_slot_v4(ram,size,view,context,lens,centre_x,centre_y,state,slot,fog,100,100);
}

EXPORT int nfs4_scene_object(unsigned slot,u32 definition,const std::int32_t* pose,int light){
    const auto mesh=object_definitions.find(definition);
    if(slot>=frames.size()||mesh==object_definitions.end())return 0;
    auto& frame=frames[slot];
    frame.add_object(mesh->second,{pose[0],pose[1],pose[2]},light,true,
                     [&](unsigned i){return pose[3+i];});
    return 1;
}

// Inputs are copied before the caller unwinds its temporary pose storage.
// Only this slot is mutable until the worker has completed the submission.
EXPORT unsigned nfs4_scene_objects_v1(unsigned slot,const std::int32_t* records,unsigned count){
    if(slot>=frames.size())return 0;
    auto& objects=frames[slot].objects;
    objects.reserve(objects.size()+count);
    for(unsigned i=0;i<count;++i,records+=14){
        if(!nfs4_scene_object(slot,u32(records[0]),records+2,records[1]))return i;
    }
    return count;
}

EXPORT void nfs4_scene_draw_slot(const u8* ram,unsigned size,const u16* vram,int view,unsigned slot){
    if(slot>=frames.size())return;
    auto& frame=frames[slot];
    if(view<0||view!=frame.view||!renderer->loaded())return;
    SceneMemory memory(ram,size);
    vram_words=vram;
    current_light=&lights[slot];
    current_memory=&memory;
    view_daylight.begin(*current_light,memory);
    const auto& scroll_windows=renderer->scrolls();
    for(unsigned i=0;i<scroll_windows.size();++i)scroll_offsets[i+1]=scroll_windows[i].sample(memory);
    if(!scroll_windows.empty()&&frame_number%120==0)
        log_line("Native texture scroll frame %u: row %u of %u",frame_number+1,
                 unsigned(scroll_offsets[1]),unsigned(scroll_windows[0].period));
    renderer->draw(memory,frame,320,240,++frame_number,0,[]{});
    current_memory=nullptr;
    current_light=nullptr;
    vram_words=nullptr;
    frame.view=-1;
}
