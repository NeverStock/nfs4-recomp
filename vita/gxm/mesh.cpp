// Use the same GXM context and memory pool as the statically linked SDL2 Vita backend.
#include "mesh.hpp"
#include "platform.hpp"
#include "scene_meshes.hpp"
extern "C" {
#include "src/render/vitagxm/SDL_render_vita_gxm_tools.h"
void StartDrawing(SDL_Renderer *);
}
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cstdlib>
#include <utility>
namespace nfs4vita::mesh {
#include "clip.hpp"
namespace {
alignas(16) const unsigned char clip_program[]={
#include "mesh_program.inc"
};
alignas(16) const unsigned char coverage_program[]={
#include "coverage_program.inc"
};
alignas(16) const unsigned char road_binary[]={
#include "road_program.inc"
};
alignas(16) const unsigned char light_binary[]={
#include "light_program.inc"
};
enum LightMode {Opaque,Translucent,Additive,Subtractive,LightModeCount};
SceGxmFragmentProgram *light_programs[LightModeCount]{};
Sampling bound_sampling=Sampling::Default;
SceGxmVertexProgram *road_program=nullptr;
SceGxmVertexProgram *lit_program=nullptr;
SceGxmVertexProgram *surface_program=nullptr;
SceGxmVertexProgram *bound_program=nullptr;
const SceGxmProgramParameter* basis_uniform=nullptr;
float bound_basis[16];
SceGxmCullMode scene_cull=SCE_GXM_CULL_NONE;
SceGxmCullMode view_cull=SCE_GXM_CULL_NONE;
SceGxmCullMode bound_cull=SCE_GXM_CULL_NONE;
SDL_Renderer *renderer=nullptr;
VITA_GXM_RenderData *driver=nullptr;
SceGxmVertexProgram *program=nullptr;
SceGxmFragmentProgram *depth_only=nullptr;
SceGxmFragmentProgram *covered_depth=nullptr,*subtract=nullptr;
const SceGxmProgramParameter *coverage_cut=nullptr,*coverage_tint=nullptr;
bool use_coverage=false;
bool use_covered_light=true;
bool use_daylight=false;
SceGxmShaderPatcherId program_id{};
int width=0,height=0;
bool use_owners=true;
const Vertex *uploaded=nullptr;
const void *bound_stream=nullptr,*bound_aux=nullptr;
unsigned uploaded_count=0;
SceGxmFragmentProgram *bound_fragment=nullptr;
SDL_Texture *bound_texture=nullptr;
int depth_state=-1,stencil_rule=-1,stencil_value=-1;
void bind_fragment(SceGxmFragmentProgram *fragment){
    if(fragment!=bound_fragment){
        sceGxmSetFragmentProgram(driver->gxm_context,fragment);
        bound_fragment=fragment;
    }
}
VITA_GXM_TextureData* texture_data(SDL_Texture *tex){
    return static_cast<VITA_GXM_TextureData*>(tex->driverdata);
}

int allocate_geometry(unsigned bytes,void*& buffer){
    if(!bytes||bytes>0xfffff000u)return -1;
    const unsigned capacity=(bytes+4095u)&~4095u;
    const auto block=sceKernelAllocMemBlock("NFS4 geometry",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,capacity,nullptr);
    if(block<0)return -1;
    void* memory=nullptr;
    if(sceKernelGetMemBlockBase(block,&memory)<0||sceGxmMapMemory(memory,capacity,SCE_GXM_MEMORY_ATTRIB_READ)<0){
        sceKernelFreeMemBlock(block);
        return -1;
    }
    buffer=memory;
    return block;
}
}
bool begin(bool fresh_depth,bool transient_depth){
    if(!renderer||!renderer->target||SDL_RenderFlush(renderer)<0)return false;
    auto *target=texture_data(renderer->target);
    auto *surface=&target->tex->gxm_depthstencil;
    sceGxmDepthStencilSurfaceSetBackgroundDepth(surface,1.0f);
    sceGxmDepthStencilSurfaceSetBackgroundStencil(surface,0);
    sceGxmDepthStencilSurfaceSetForceLoadMode(surface,fresh_depth?SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED:SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
    // Transient cameras still perform all depth and stencil tests on tile.
    // Subsequent passes never load their results from main memory.
    sceGxmDepthStencilSurfaceSetForceStoreMode(surface,fresh_depth&&transient_depth?
        SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED:SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
    StartDrawing(renderer);
    bound_cull=SCE_GXM_CULL_NONE;
    view_cull=scene_cull;
    uploaded=nullptr;uploaded_count=0;bound_stream=bound_aux=nullptr;bound_fragment=nullptr;bound_texture=nullptr;
    depth_state=stencil_rule=stencil_value=-1;
    sceGxmSetVertexProgram(driver->gxm_context,program);
    bound_program=program;
    width=renderer->target->w;height=renderer->target->h;
    sceGxmSetViewport(driver->gxm_context,width*.5f,width*.5f,height*.5f,-height*.5f,.5f,.5f);
    return true;
}
Vertex* reserve_stream(unsigned count){
    if(!count||count>65535)return nullptr;
    auto* buffer=static_cast<Vertex*>(pool_memalign(driver,count*sizeof(Vertex),4));
    if(buffer){uploaded=buffer;uploaded_count=count;}
    return buffer;
}
std::uint16_t* reserve_indices(unsigned count){
    if(!count||count>65535)return nullptr;
    // SDL's next vertex allocation uses pool_malloc without realigning the cursor.
    const unsigned padded_count=(count+1)&~1u;
    return static_cast<std::uint16_t*>(pool_memalign(driver,padded_count*sizeof(std::uint16_t),4));
}
ResidentBuffer::~ResidentBuffer(){
    if(!memory)return;
    sceGxmUnmapMemory(memory);
    sceKernelFreeMemBlock(block);
}
ResidentBuffer::ResidentBuffer(ResidentBuffer&& other) noexcept:
    memory(std::exchange(other.memory,nullptr)),block(std::exchange(other.block,-1)){}

bool ResidentBuffer::upload(const void* data,unsigned bytes){
    if(memory||!data)return false;
    block=allocate_geometry(bytes,memory);
    if(block<0)return false;
    std::memcpy(memory,data,bytes);
    return true;
}

std::uint16_t* allocate_resident_indices(unsigned count){
    if(count>0x7ffff800u)return nullptr;
    void* memory=nullptr;
    if(allocate_geometry(count*sizeof(std::uint16_t),memory)<0)return nullptr;
    // Retain the mapping for the lifetime of the process and all queued draws.
    return static_cast<std::uint16_t*>(memory);
}
void finish_sampling(){sceGxmFinish(driver->gxm_context);}
bool read_scene_rgb(SDL_Texture* texture,unsigned stride,std::uint8_t* output){
    if(!texture||!stride||!output)return false;
    const auto* data=texture_data(texture);
    if(!data||data->w%stride||data->h%stride)return false;
    finish_sampling();
    const auto* bytes=static_cast<const std::uint8_t*>(gxm_texture_get_datap(data->tex));
    if(!bytes)return false;
    for(unsigned y=0;y<data->h;y+=stride){
        const auto* row=bytes+y*data->pitch;
        for(unsigned x=0;x<data->w;x+=stride){
            std::memcpy(output,row+4*x,3);
            output+=3;
        }
    }
    return true;
}
void set_scene_winding(bool reversed){
    // Keep the startup probe's reference direction and its no-cull fallback.
    view_cull=scene_cull;
    if(reversed&&scene_cull!=SCE_GXM_CULL_NONE)
        view_cull=scene_cull==SCE_GXM_CULL_CW?SCE_GXM_CULL_CCW:SCE_GXM_CULL_CW;
}
static void bind_cull(SceGxmCullMode mode){
    if(mode!=bound_cull){
        sceGxmSetCullMode(driver->gxm_context,mode);
        bound_cull=mode;
    }
}
void set_scene_cull(bool active){
    bind_cull(active?view_cull:SCE_GXM_CULL_NONE);
}
void set_car_cull(bool active){
    // Mirrored car parts already swap face indices when the mesh is built.
    // Blended car and terrain batches may alternate in the final pass.
    bind_cull(active?scene_cull:SCE_GXM_CULL_NONE);
}
void end(){
    auto *ctx=driver->gxm_context;
    set_scene_cull(false);
    sceGxmSetFrontDepthFunc(ctx,SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(ctx,SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(ctx,SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetBackDepthWriteEnable(ctx,SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetFrontStencilRef(ctx,1);sceGxmSetBackStencilRef(ctx,1);
    unset_clip_rectangle(driver);
    sceGxmSetBackStencilFunc(ctx,SCE_GXM_STENCIL_FUNC_ALWAYS,SCE_GXM_STENCIL_OP_KEEP,SCE_GXM_STENCIL_OP_KEEP,SCE_GXM_STENCIL_OP_KEEP,255,255);
    sceGxmEndScene(ctx,nullptr,nullptr);
    driver->drawing=SDL_FALSE;
    driver->drawstate.cliprect_dirty=SDL_TRUE;
    driver->drawstate.cliprect_enabled_dirty=SDL_TRUE;
}
bool road_available(){return road_program!=nullptr;}
bool scene_lighting_available(){return road_program&&lit_program&&surface_program;}
bool daylight_available(){return use_daylight;}
Surface* reserve_surface(unsigned count){
    if(!count||count>65535)return nullptr;
    return static_cast<Surface*>(pool_memalign(driver,count*sizeof(Surface),4));
}
std::uint32_t* reserve_colors(unsigned count){
    if(!count||count>65535)return nullptr;
    return static_cast<std::uint32_t*>(pool_memalign(driver,count*sizeof(std::uint32_t),4));
}
bool draw_layers(SDL_Texture *texture,const Vertex *v,unsigned count,int blend,bool depth_test,bool depth_write,unsigned owner,bool decal,bool cutout,int stream_offset,const float* road_basis,IndexedDraw indexed,Sampling sampling,bool modulated){
    if(!texture||!count||count>65535)return false;
    auto *ctx=driver->gxm_context;
    const bool lit=indexed.colors!=nullptr;
    if(lit&&(!lit_program||!road_basis))return false;
    if(indexed.surface&&(!surface_program||!road_basis||lit))return false;
    auto *next_program=indexed.surface?surface_program:lit?lit_program:road_basis?road_program:program;
    const bool switch_program=next_program!=bound_program;
    if(switch_program||
       (road_basis&&std::memcmp(road_basis,bound_basis,sizeof(bound_basis))!=0)){
        if(switch_program){
            sceGxmSetVertexProgram(ctx,next_program);
            bound_stream=bound_aux=nullptr;
            bound_program=next_program;
        }
        if(road_basis){
            void* buffer=nullptr;
            if(sceGxmReserveVertexDefaultUniformBuffer(ctx,&buffer)<0||!buffer||
               sceGxmSetUniformDataF(buffer,basis_uniform,0,16,road_basis)<0)return false;
            std::memcpy(bound_basis,road_basis,sizeof(bound_basis));
        }
    }
    const void *vertices=nullptr;
    const std::uint16_t* draw_indices=indexed.indices?indexed.indices:driver->linearIndices;
    const unsigned vertex_count=indexed.indices?indexed.vertices:count;
    if(!vertex_count||vertex_count>count)return false;
    if(indexed.resident_vertices){
        if(!indexed.indices||!indexed.local)return false;
        vertices=indexed.resident_vertices;
    }
    else if(uploaded&&stream_offset>=0&&unsigned(stream_offset)+vertex_count<=uploaded_count){
        // Group indices address the complete native stream. For non-indexed
        // triangles keep the linear index pointer word-aligned even at odd offsets.
        const unsigned parity=indexed.indices?0u:unsigned(stream_offset)&1u;
        vertices=uploaded+(indexed.local?unsigned(stream_offset):parity);
        if(!indexed.indices)draw_indices+=unsigned(stream_offset)-parity;
    }
    else{
        if(!v)return false;
        void *data=pool_memalign(driver,vertex_count*sizeof(Vertex),4);
        if(!data)return false;
        std::memcpy(data,v,vertex_count*sizeof(Vertex));vertices=data;
    }
    auto& programs=driver->blendFragmentPrograms;
    auto *fragment=blend==subtract_blend&&subtract?subtract:blend==SDL_BLENDMODE_ADD?programs.blend_mode_add.texture:
                   blend==SDL_BLENDMODE_NONE?programs.blend_mode_none.texture:programs.blend_mode_blend.texture;
    if(lit||indexed.surface||modulated){
        fragment=light_programs[blend==subtract_blend?Subtractive:blend==SDL_BLENDMODE_ADD?Additive:
                                blend==SDL_BLENDMODE_NONE?Opaque:Translucent];
        if(!fragment)return false;
    }
    bind_fragment(fragment);
    if(texture!=bound_texture||sampling!=bound_sampling){
        // HUD, preview and world geometry can all share an atlas page.
        auto sampler=texture_data(texture)->tex->gxm_tex;
        if(sampling!=Sampling::Default)sceGxmTextureSetMagFilter(&sampler,SCE_GXM_TEXTURE_FILTER_POINT);
        if(sampling==Sampling::Point)sceGxmTextureSetMinFilter(&sampler,SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmSetFragmentTexture(ctx,0,&sampler);
        bound_texture=texture;bound_sampling=sampling;
    }
    if(vertices!=bound_stream){sceGxmSetVertexStream(ctx,0,vertices);bound_stream=vertices;}
    const void* aux=lit?static_cast<const void*>(indexed.colors):static_cast<const void*>(indexed.surface);
    if(aux&&aux!=bound_aux){sceGxmSetVertexStream(ctx,1,aux);bound_aux=aux;}
    auto stencil=[&](SceGxmStencilFunc test,unsigned id,bool write){
        const int rule=int(test)*2+int(write);
        // The stencil reference and operations are independent GXM states.
        // Switching between road and car masks often changes only the ID.
        if(int(id)!=stencil_value){
            sceGxmSetFrontStencilRef(ctx,id);sceGxmSetBackStencilRef(ctx,id);
            stencil_value=id;
        }
        if(rule==stencil_rule)return;
        stencil_rule=rule;
        auto op=write?SCE_GXM_STENCIL_OP_REPLACE:SCE_GXM_STENCIL_OP_KEEP;
        sceGxmSetFrontStencilFunc(ctx,test,SCE_GXM_STENCIL_OP_KEEP,SCE_GXM_STENCIL_OP_KEEP,op,255,255);
        sceGxmSetBackStencilFunc(ctx,test,SCE_GXM_STENCIL_OP_KEEP,SCE_GXM_STENCIL_OP_KEEP,op,255,255);
    };
    auto depth=[&](bool test,bool write){
        // Extra distance palettes can only illuminate samples that passed
        // the first layer's coverage test. Keep normal Z if probing failed.
        const bool covered=test&&indexed.covered_light&&use_coverage&&use_covered_light;
        const int state=int(covered)*4+int(test)*2+int(write);
        if(depth_state==state)return;
        // The first draw after SDL must always set both states. Coverage
        // and colour passes normally toggle only depth writes.
        if(depth_state<0||(depth_state&6)!=(state&6)){
            auto func=covered?SCE_GXM_DEPTH_FUNC_EQUAL:test?SCE_GXM_DEPTH_FUNC_LESS_EQUAL:SCE_GXM_DEPTH_FUNC_ALWAYS;
            sceGxmSetFrontDepthFunc(ctx,func);sceGxmSetBackDepthFunc(ctx,func);
        }
        if(depth_state<0||(depth_state&1)!=int(write)){
            auto mode=write?SCE_GXM_DEPTH_WRITE_ENABLED:SCE_GXM_DEPTH_WRITE_DISABLED;
            sceGxmSetFrontDepthWriteEnable(ctx,mode);sceGxmSetBackDepthWriteEnable(ctx,mode);
        }
        depth_state=state;
    };
    auto issue=[&](){return sceGxmDraw(ctx,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,
                                      draw_indices,count)>=0;};
    auto write_samples=[&](){
        bind_fragment(cutout?covered_depth:depth_only);
        if(cutout){
            void *buffer=nullptr;
            constexpr float threshold=.5f,tint[]={1,1,1,1};
            if(sceGxmReserveFragmentDefaultUniformBuffer(ctx,&buffer)<0||!buffer)return false;
            sceGxmSetUniformDataF(buffer,coverage_cut,0,1,&threshold);
            sceGxmSetUniformDataF(buffer,coverage_tint,0,4,tint);
        }
        return issue();
    };
    if(cutout&&!use_coverage)depth_write=false;
    if(!owner||!use_owners){
        // A resident car uses ordinary inter-part depth testing. Its covered
        // samples still protect bodywork from subsequent road decals.
        const unsigned mask=indexed.blocks_decals&&use_owners?255u:0u;
        if(cutout&&depth_write){
            // A material batch can contain both the front and the back
            // of a cabin, or several interleaved pieces of scenery. Resolve
            // coverage BEFORE colouring the batch. Otherwise the last
            // triangle wins inside it, and only later palette passes see Z.
            // Decals still need to test the stencil before it is modified.
            if(!decal&&depth_test){
                stencil(SCE_GXM_STENCIL_FUNC_ALWAYS,mask,true);
                depth(true,true);
                if(!write_samples())return false;
                bind_fragment(fragment);
                stencil(SCE_GXM_STENCIL_FUNC_ALWAYS,0,false);
                depth(true,false);
                return issue();
            }
            stencil(decal?SCE_GXM_STENCIL_FUNC_EQUAL:SCE_GXM_STENCIL_FUNC_ALWAYS,0,false);
            depth(depth_test,false);
            if(!issue())return false;
            stencil(decal?SCE_GXM_STENCIL_FUNC_EQUAL:SCE_GXM_STENCIL_FUNC_ALWAYS,mask,true);
            depth(depth_test,true);
            return write_samples();
        }
        stencil(decal?SCE_GXM_STENCIL_FUNC_EQUAL:SCE_GXM_STENCIL_FUNC_ALWAYS,mask,depth_write);
        depth(depth_test,depth_write);
        return issue();
    }
    // On its own bodywork the car composites wheels, lights and paint in the
    // original order. Its silhouette is still occluded by nearer track geometry.
    stencil(SCE_GXM_STENCIL_FUNC_NOT_EQUAL,owner,false);depth(true,false);
    if(!issue())return false;
    stencil(SCE_GXM_STENCIL_FUNC_EQUAL,owner,false);depth(false,false);
    if(!issue())return false;
    if(!depth_write)return true;
    stencil(SCE_GXM_STENCIL_FUNC_ALWAYS,owner,true);depth(true,true);
    return write_samples();
}
bool initialize(SDL_Renderer *gpu){
    renderer=gpu;driver=static_cast<VITA_GXM_RenderData*>(renderer->driverdata);
    auto *binary=reinterpret_cast<const SceGxmProgram*>(clip_program);
    int rc=sceGxmProgramCheck(binary);
    if(rc>=0)rc=sceGxmShaderPatcherRegisterProgram(driver->shaderPatcher,binary,&program_id);
    if(rc<0){log_line("Native mesh program rejected %08x",rc);return false;}
    SceGxmVertexAttribute attributes[3]{};
    const char* names[]={"aPosition","aTexcoord","aColor"};
    unsigned offsets[]={offsetof(Vertex,x),offsetof(Vertex,u),offsetof(Vertex,color)};
    for(int i=0;i<3;++i){
        auto *param=sceGxmProgramFindParameterByName(binary,names[i]);
        if(!param)return false;
        attributes[i].streamIndex=0;
        attributes[i].regIndex=sceGxmProgramParameterGetResourceIndex(param);
        attributes[i].offset=offsets[i];attributes[i].componentCount=i==1?2:4;
        attributes[i].format=i==2?SCE_GXM_ATTRIBUTE_FORMAT_U8N:SCE_GXM_ATTRIBUTE_FORMAT_F32;
    }
    SceGxmVertexStream stream{};stream.stride=sizeof(Vertex);stream.indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    rc=sceGxmShaderPatcherCreateVertexProgram(driver->shaderPatcher,program_id,attributes,3,&stream,1,&program);
    if(rc<0){log_line("Native mesh vertex layout rejected %08x",rc);return false;}
    auto* road=reinterpret_cast<const SceGxmProgram*>(road_binary);
    SceGxmShaderPatcherId road_id{};
    rc=sceGxmProgramCheck(road);
    if(rc>=0)rc=sceGxmShaderPatcherRegisterProgram(driver->shaderPatcher,road,&road_id);
    if(rc>=0){
        basis_uniform=sceGxmProgramFindParameterByName(road,"clipBasis");
        if(basis_uniform)rc=sceGxmShaderPatcherCreateVertexProgram(driver->shaderPatcher,road_id,attributes,3,&stream,1,&road_program);
        if(road_program){
            // Keep positions and UVs resident. Only the four colour bytes
            // per visible vertex come from the current frame's pool.
            SceGxmVertexStream streams[]={stream,stream};
            streams[1].stride=sizeof(std::uint32_t);
            attributes[2].streamIndex=1;
            attributes[2].offset=0;
            rc=sceGxmShaderPatcherCreateVertexProgram(driver->shaderPatcher,road_id,attributes,3,streams,2,&lit_program);
            if(rc<0)log_line("GXM lighting stream rejected %08x",rc);
            streams[1].stride=sizeof(Surface);
            attributes[1].streamIndex=1;
            attributes[1].offset=offsetof(Surface,u);
            attributes[2].offset=offsetof(Surface,color);
            rc=sceGxmShaderPatcherCreateVertexProgram(driver->shaderPatcher,road_id,attributes,3,streams,2,&surface_program);
            if(rc<0)log_line("GXM car surface stream rejected %08x",rc);
        }
    }
    if(!road_program)log_line("Weighted road program registration %08x, uniform %s",rc,basis_uniform?"found":"missing");
    SceGxmBlendInfo shadow{};
    shadow.colorFunc=SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT;
    shadow.alphaFunc=SCE_GXM_BLEND_FUNC_ADD;
    shadow.colorSrc=SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    shadow.colorDst=SCE_GXM_BLEND_FACTOR_ONE;
    shadow.alphaSrc=SCE_GXM_BLEND_FACTOR_ZERO;
    shadow.alphaDst=SCE_GXM_BLEND_FACTOR_ONE;
    shadow.colorMask=SCE_GXM_COLOR_MASK_ALL;
    if(sceGxmShaderPatcherCreateFragmentProgram(driver->shaderPatcher,driver->textureFragmentProgramId,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&shadow,binary,&subtract)<0){
        log_line("GXM subtractive material program unavailable");subtract=nullptr;
    }
    auto *light=reinterpret_cast<const SceGxmProgram*>(light_binary);
    SceGxmShaderPatcherId light_id{};
    if(sceGxmProgramCheck(light)<0||sceGxmShaderPatcherRegisterProgram(driver->shaderPatcher,light,&light_id)<0){
        log_line("GXM light program rejected");return false;
    }
    SceGxmBlendInfo modes[LightModeCount]{};
    modes[Opaque].colorMask=SCE_GXM_COLOR_MASK_ALL;
    modes[Opaque].colorFunc=modes[Opaque].alphaFunc=SCE_GXM_BLEND_FUNC_NONE;
    modes[Subtractive]=modes[Additive]=modes[Translucent]=shadow;
    modes[Additive].colorFunc=modes[Translucent].colorFunc=SCE_GXM_BLEND_FUNC_ADD;
    modes[Translucent].colorDst=modes[Translucent].alphaDst=SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    modes[Translucent].alphaSrc=SCE_GXM_BLEND_FACTOR_ONE;
    for(unsigned i=0;i<LightModeCount;++i){
        if(sceGxmShaderPatcherCreateFragmentProgram(driver->shaderPatcher,light_id,
                SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&modes[i],road,&light_programs[i])<0){
            log_line("GXM light blend %u rejected",i);return false;
        }
    }
    SceGxmBlendInfo masked{};
    masked.colorMask=SCE_GXM_COLOR_MASK_NONE;
    use_owners=sceGxmShaderPatcherCreateFragmentProgram(driver->shaderPatcher,driver->textureFragmentProgramId,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&masked,binary,&depth_only)>=0;
    auto *coverage=reinterpret_cast<const SceGxmProgram*>(coverage_program);
    SceGxmShaderPatcherId mask_id{};
    if(sceGxmProgramCheck(coverage)>=0&&sceGxmShaderPatcherRegisterProgram(driver->shaderPatcher,coverage,&mask_id)>=0){
        coverage_cut=sceGxmProgramFindParameterByName(coverage,"cut");
        coverage_tint=sceGxmProgramFindParameterByName(coverage,"tint");
        use_coverage=coverage_cut&&coverage_tint&&sceGxmShaderPatcherCreateFragmentProgram(driver->shaderPatcher,
            mask_id,SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&masked,binary,&covered_depth)>=0;
    }
    // Check the actual varying interface, texture coordinates, color modulation and
    // depth rejection on hardware before using this pipeline for a single game draw.
    auto *target=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_TARGET,64,32);
    auto *test=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STATIC,2,1);
    auto *holes=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STATIC,2,1);
    const uint32_t stencil_texels[]={0,0xff00ff00};
    use_coverage=use_coverage&&holes&&SDL_SetTextureScaleMode(holes,SDL_ScaleModeNearest)==0&&
                 SDL_UpdateTexture(holes,nullptr,stencil_texels,8)==0;
    bool ok=target&&test;
    const uint32_t texels[]={0xff283cf0u,0xffd08020u};
    if(ok)ok=SDL_SetTextureScaleMode(test,SDL_ScaleModeNearest)==0&&
             SDL_UpdateTexture(test,nullptr,texels,8)==0&&SDL_SetRenderTarget(renderer,target)==0;
    if(ok){
        SDL_SetRenderDrawColor(renderer,0,0,0,255);SDL_RenderClear(renderer);
        ok=begin(true);
        if(ok){
            const Vertex quad[]={{-1,-1,-.5f,1,0,.5f,0xffffffff},{1,-1,-.5f,1,1,.5f,0xffffffff},{-1,1,-.5f,1,0,.5f,0xffffffff},
                                 {-1,1,-.5f,1,0,.5f,0xffffffff},{1,-1,-.5f,1,1,.5f,0xffffffff},{1,1,-.5f,1,1,.5f,0xffffffff}};
            Vertex near[6],far[6];std::copy_n(quad,6,near);
            for(auto& p:near){
                if(p.x>0){p.x*=2;p.y*=2;p.z*=2;p.w*=2;}
                p.color=0xff80ffff;
            }
            std::copy_n(near,6,far);
            for(auto& p:far){p.z=.5f*p.w;p.color=0xff000000;}
            ok=draw_layers(test,near,6,SDL_BLENDMODE_NONE,true,true,0,false)&&draw_layers(test,far,6,SDL_BLENDMODE_NONE,true,true,0,false);
            // This dark patch lies behind the nearer surface but belongs to the
            // same car. Its authored layer should remain visible only on the edge.
            for(auto& p:far)if(p.x>0)p.x=-.875f*p.w;
            for(auto& p:near)if(p.x>0)p.x=-.875f*p.w;
            ok=ok&&draw_layers(test,near,6,SDL_BLENDMODE_NONE,true,true,1,false);
            ok=ok&&draw_layers(test,far,6,SDL_BLENDMODE_NONE,true,false,1,false);
            std::copy_n(quad,6,near);
            for(auto& p:near){p.y=-.75f+.25f*p.y;p.color=0xff808080;}
            const bool drew_subtract=subtract&&draw_layers(test,near,6,subtract_blend,false,false,0,false);
            if(use_coverage){
                std::copy_n(quad,6,near);std::copy_n(quad,6,far);
                for(auto& p:near){p.y=.75f+.25f*p.y;p.z=-.8f;}
                for(auto& p:far){p.y=.75f+.25f*p.y;p.z=-.6f;p.color=0xff000000;}
                // The rear surface follows the front one in the SAME draw.
                // Through the hole it must be visible. A black spill onto
                // the green side would expose a late depth-only pass.
                Vertex overlap[12];
                std::copy_n(near,6,overlap);
                std::copy_n(far,6,overlap+6);
                for(unsigned k=6;k<12;++k)overlap[k].u=.75f;
                use_coverage=draw_layers(holes,overlap,12,SDL_BLENDMODE_BLEND,true,true,0,false,true);
                for(auto& p:far){p.z=-.55f;p.color=0xffffffff;}
                use_coverage=use_coverage&&draw_layers(test,far,6,SDL_BLENDMODE_NONE,true,true,0,false);
                // A second palette spans the middle half of the strip. Even
                // with a fully opaque sample it must leave the hole untouched.
                for(auto& p:near){p.x*=.5f;p.u=.25f;p.color=0xff0000ff;}
                IndexedDraw light{};
                light.covered_light=true;
                use_covered_light=use_coverage&&draw_layers(test,near,6,SDL_BLENDMODE_ADD,
                    true,false,0,false,false,-1,nullptr,light,Sampling::Point);
            }
            end();sceGxmFinish(driver->gxm_context);
            auto *data=texture_data(target);
            const auto *bytes=static_cast<const unsigned char*>(gxm_texture_get_datap(data->tex));
            const auto *row=reinterpret_cast<const uint32_t*>(bytes+16*data->pitch);
            auto close=[](uint32_t a,uint32_t b){
                for(unsigned k=0;k<32;k+=8)if(std::abs(int((a>>k)&255)-int((b>>k)&255))>2)return false;
                return true;
            };
            auto left=row[8],middle=row[36],right=row[56];
            log_line("Native mesh probe pixels %08x %08x %08x",left,middle,right);
            ok=ok&&close(left,0xff143cf0)&&close(middle,0xff143cf0)&&close(right,0xff688020);
            const auto *bottom=reinterpret_cast<const uint32_t*>(bytes+28*data->pitch);
            const bool subtract_ok=drew_subtract&&close(bottom[8],0xff001e78);
            log_line("Subtractive material probe %s, pixel %08x",subtract_ok?"passed":"failed",bottom[8]);
            if(!subtract_ok)subtract=nullptr;
            use_owners=use_owners&&close(row[1],0xff000000);
            log_line("Car ownership probe %s, pixel %08x",use_owners?"passed":"fell back to depth",row[1]);
            const auto *top=reinterpret_cast<const uint32_t*>(bytes+4*data->pitch);
            use_coverage=use_coverage&&close(top[8],0xff000000)&&close(top[56],0xff00ff00);
            log_line("Cutout depth probe %s, pixels %08x %08x",use_coverage?"passed":"fell back to read-only depth",top[8],top[56]);
            use_covered_light=use_covered_light&&use_coverage&&close(top[20],0xff000000)&&close(top[44],0xff00fff0);
            log_line("Cutout light probe %s, pixels %08x %08x",use_covered_light?"passed":"fell back to regular depth",top[20],top[44]);
        }
        if(ok && road_program){
            // Render the same sloping patch with different W, UVs and tint on
            // opposite corners. Compare a separate GXM submission by readback.
            const float clip[4][4]={{-.9f,-.8f,0,1},{1.8f,-1.6f,0,2},{1.5f,1.6f,0,2},{-.7f,.9f,0,1}};
            float basis[16];
            for(int i=0;i<4;++i)for(int j=0;j<4;++j)basis[i*4+j]=clip[i][j]-(i<3?clip[3][j]:0);
            uint32_t reference[4]{};
            const float camera_projection[]={2,0,0,0, 0,.5f,0,0, 0,0,1,1, 0,0,-2,0};
            const scene_geometry::CameraSpaceTransform camera_space={{{1,0,0},{0,1,0},{0,0,1},{0,0,0}}};
            const auto resident_projection=scene_geometry::clip_basis(camera_space,{2,.5f,0,0,1,8192});
            const int sample_xy[][2]={{9,17},{28,8},{47,24},{57,12}};
            bool passed=true,resident_passed=false;
            use_daylight=false;
            for(int pass=0;pass<9;++pass){
                SDL_SetRenderDrawColor(renderer,0,0,0,255);SDL_RenderClear(renderer);
                Vertex probe[6],corners[4];IndexedDraw indexed{};
                ResidentBuffer resident_vertices,resident_indices;
                constexpr int order[]={0,1,3,3,1,2};
                for(int i=0;i<6;++i){
                    int k=order[i];
                    probe[i]={clip[k][0],clip[k][1],clip[k][2],clip[k][3],
                        float(k==1||k==2),.5f,k==1?0xff80afffu:0xfff0ffb0u};
                    if(pass&&pass!=5){probe[i].x=float(k==0);probe[i].y=float(k==1);probe[i].z=float(k==2);probe[i].w=float(8*k);}
                    if(pass==3||pass==4||pass>=7){
                        probe[i].x=128*clip[k][0];probe[i].y=512*clip[k][1];probe[i].z=256*clip[k][3];
                    }
                    corners[k]=probe[i];
                }
                if(pass>=6){
                    scene_geometry::IndexedMesh patch;
                    patch.vertices.assign(corners,corners+4);
                    // A stale vertex layout must not pass the lighting test
                    // by reading baked colours from the resident buffer.
                    if(pass==7)for(auto& point:patch.vertices)point.color=0xff000000;
                    // Exercise the same modulation with packed resident
                    // colours and no second vertex stream.
                    if(pass==8)for(auto& point:patch.vertices)
                        point.color=0xff000000u|((point.color&0xfefefeu)>>1);
                    patch.indices={0,1,3,3,1,2};
                    patch.batches={{0,0,0,3,0,3},{0,0,0,4,0,6}};
                    scene_geometry::ResidentMeshData slab;
                    slab.append(patch);
                    if(!resident_vertices.upload(slab.vertices.data(),slab.vertices.size()*sizeof(Vertex))||
                       !resident_indices.upload(slab.indices.data(),slab.indices.size()*sizeof(std::uint16_t))){
                        if(pass<8)resident_passed=false;
                        break;
                    }
                    const auto& batch=slab.batches.back();
                    indexed={static_cast<const std::uint16_t*>(resident_indices.data())+batch.first_index,batch.vertex_count,
                             true,static_cast<const Vertex*>(resident_vertices.data())+batch.first_vertex};
                }
                if(!begin(true)){
                    if(pass<6)passed=false;
                    else if(pass<8)resident_passed=false;
                    break;
                }
                if(pass>=2&&pass<=4){
                    if(auto* ids=reserve_indices(6)){
                        for(unsigned j=0;j<6;++j)ids[j]=std::uint16_t(order[j]+(pass==4?3:0));
                        indexed={ids,4};
                    }
                    else passed=false;
                }
                const float* matrix=pass==3||pass==4?camera_projection:(pass==1||pass==2||pass==6?basis:nullptr);
                if(pass>=7)matrix=resident_projection.data();
                if(pass==7){
                    auto* colors=reserve_colors(4);
                    // Half RGB must reproduce the original sloping patch. Alpha is unchanged.
                    if(colors)for(unsigned i=0;i<4;++i)colors[i]=0xff000000u|((corners[i].color&0xfefefeu)>>1);
                    indexed.colors=colors;
                    indexed.blocks_decals=true;
                }
                const Vertex* vertices=indexed.indices?corners:probe;
                const int offset=pass==4||pass==5?3:-1;
                if(offset>=0){
                    unsigned count=pass==4?4:6;
                    auto* stream=reserve_stream(count+offset);
                    if(stream)std::copy_n(vertices,count,stream+offset);
                    else passed=false;
                    vertices=nullptr;
                }
                bool matched=draw_layers(test,vertices,6,SDL_BLENDMODE_NONE,true,true,0,false,false,offset,matrix,indexed,
                                         Sampling::Default,pass==8);
                if(pass==7&&matched&&use_owners){
                    // A closer black decal must leave the car samples intact.
                    Vertex overlay[6];
                    for(unsigned i=0;i<6;++i)overlay[i]={clip[order[i]][0],clip[order[i]][1],
                        -.9f*clip[order[i]][3],clip[order[i]][3],0,.5f,0xff000000};
                    matched=draw_layers(test,overlay,6,SDL_BLENDMODE_NONE,true,false,0,true);
                }
                end();finish_sampling();
                auto* data=texture_data(target);
                auto* pixels=static_cast<const unsigned char*>(gxm_texture_get_datap(data->tex));
                for(int i=0;i<4;++i){
                    auto color=reinterpret_cast<const uint32_t*>(pixels+data->pitch*sample_xy[i][1])[sample_xy[i][0]];
                    if(!pass){reference[i]=color;matched&=(color&0xffffff)!=0;}
                    else for(unsigned shift=0;shift<32;shift+=8)matched&=std::abs(int((color>>shift)&255)-int((reference[i]>>shift)&255))<=2;
                    if(!matched)log_line("Road probe pass %d sample %d: normal %08x read %08x",pass,i,reference[i],color);
                }
                if(pass==6)resident_passed=matched;
                else if(pass==7)resident_passed&=matched;
                else if(pass==8)use_daylight=matched;
                else passed&=matched;
            }
            log_line("Resident daylight probe %s",use_daylight?"passed":"using dynamic colours");
            log_line("Resident scene buffers probe %s",resident_passed?"passed":"unavailable");
            if(!resident_passed)lit_program=nullptr;
            if(!passed)road_program=nullptr;
        }
        if(ok&&road_program){
            // These triangles have opposite winding in framebuffer coordinates.
            // The legacy NCLIP test keeps the clockwise (left) triangle.
            constexpr Vertex winding[]={
                {-.95f,.8f,0,1,.5f,.5f,0xffffffff},{-.05f,.8f,0,1,.5f,.5f,0xffffffff},
                {-.5f,-.8f,0,1,.5f,.5f,0xffffffff},{.05f,.8f,0,1,.5f,.5f,0xffffffff},
                {.5f,-.8f,0,1,.5f,.5f,0xffffffff},{.95f,.8f,0,1,.5f,.5f,0xffffffff}};
            SDL_SetRenderDrawColor(renderer,0,0,0,255);
            SDL_RenderClear(renderer);
            if(begin(true)){
                bound_cull=SCE_GXM_CULL_CCW;
                sceGxmSetCullMode(driver->gxm_context,bound_cull);
                const bool drew=draw_layers(test,winding,6,SDL_BLENDMODE_NONE,false,false,0,false);
                end();
                finish_sampling();
                const auto* data=texture_data(target);
                const auto* bytes=static_cast<const u8*>(gxm_texture_get_datap(data->tex));
                const auto* row=reinterpret_cast<const uint32_t*>(bytes+8*data->pitch);
                const bool left=row[16]&0xffffff,right=row[48]&0xffffff;
                if(drew&&left!=right)scene_cull=left?SCE_GXM_CULL_CCW:SCE_GXM_CULL_CW;
            }
            log_line("Native race scene winding %s",scene_cull==SCE_GXM_CULL_NONE?"unavailable":"verified");
        }
        log_line("Road weighted GXM comparison %s",road_program?"passed":"unavailable");
        SDL_SetRenderTarget(renderer,nullptr);
    }
    if(test)SDL_DestroyTexture(test);
    if(holes)SDL_DestroyTexture(holes);
    if(target)SDL_DestroyTexture(target);
    log_line("Native perspective and depth probe %s",ok?"passed":"fell back to SDL");
    return ok;
}
}
