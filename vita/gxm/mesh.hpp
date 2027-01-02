#pragma once
#include <cstdint>
#include <vector>
struct SDL_Renderer;
struct SDL_Texture;
namespace nfs4vita::mesh {
constexpr int subtract_blend=0x4e4653;
// Glints keep linear minification. Point also disables it for distant geometry.
enum class Sampling : std::uint8_t { Default, Glint, Point };
struct Vertex {
    float x,y,z,w,u,v;
    std::uint32_t color;
#ifdef NFS4_DESKTOP_MESH
    // Inclusive texel coordinates on the ungraded atlas page.
    std::uint16_t left=0,top=0,right=0,bottom=0;
#endif
};
bool initialize(SDL_Renderer *renderer);
bool road_available();
bool scene_lighting_available();
bool daylight_available();
std::uint32_t* reserve_colors(unsigned count);
bool begin(bool fresh_depth,bool transient_depth=false);
void end();
void set_scene_winding(bool reversed);
void set_scene_cull(bool active);
void set_car_cull(bool active);
void finish_sampling();
bool read_scene_rgb(SDL_Texture* texture,unsigned stride,std::uint8_t* output);
Vertex* reserve_stream(unsigned count);
// The car body stays in GPU memory. Reflections need only new UVs and tint.
struct Surface {float u,v;std::uint32_t color;};
Surface* reserve_surface(unsigned count);
// Local indices start at the group's vertex stream offset.
struct IndexedDraw {
    const std::uint16_t *indices=nullptr;
    unsigned vertices=0;
    bool local=false;
    const Vertex* resident_vertices=nullptr;
    bool blocks_decals=false;
    const std::uint32_t* colors=nullptr;
    const Surface* surface=nullptr;
    bool covered_light=false;
};
// Reusable scene geometry uses GPU-mapped storage independent of the per-frame
// pool. Finish pending draws before releasing a buffer that has been submitted.
class ResidentBuffer {
public:
    ResidentBuffer()=default;
    ~ResidentBuffer();
    ResidentBuffer(const ResidentBuffer&)=delete;
    ResidentBuffer& operator=(const ResidentBuffer&)=delete;
    ResidentBuffer(ResidentBuffer&& other) noexcept;
    ResidentBuffer& operator=(ResidentBuffer&&)=delete;
    bool upload(const void* data,unsigned bytes);
    const void* data() const{return memory;}
private:
    void* memory=nullptr;
    int block=-1;
};
std::uint16_t* reserve_indices(unsigned count);
std::uint16_t* allocate_resident_indices(unsigned count);
bool draw_layers(SDL_Texture *texture,const Vertex *v,unsigned count,int blend,bool depth_test,bool depth_write,unsigned owner,bool decal,bool cutout=false,int stream_offset=-1,const float* road_basis=nullptr,IndexedDraw indexed={},Sampling sampling=Sampling::Default,bool modulated=false);
void append_clipped(std::vector<Vertex>& output,const Vertex* triangle,const float bounds[4]);
}
