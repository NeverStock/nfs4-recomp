#include "renderer.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#endif
#include "raster.hpp"
#include "opaque_pages.hpp"
#include "platform.hpp"
#include "menu.hpp"
#include "hud.hpp"
#include "shaders.hpp"
#ifdef NFS4_HOST_NATIVE_SCENE
#include "race_scene_render.hpp"
#endif
#ifdef __vita__
#include <psp2/types.h>
#endif
#ifdef __SWITCH__
#include <switch.h>
#include "../switch/effect_page.hpp"
#include "../shared/graphics/view_daylight.hpp"
#include <string>
#include <malloc.h>
#include "../shared/graphics/display_options.hpp"
#include "portable_atlas.hpp"
#endif
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#ifdef NFS4_HOST_NATIVE_SCENE
#include <GLES2/gl2ext.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <vector>
#ifdef __vita__
#include <psp2/kernel/modulemgr.h>
#include <psp2/sysmodule.h>
extern "C" {
#include <gpu_es4/psp2_pvr_hint.h>
}
#endif

namespace nfs4vita {
#if defined(__SWITCH__)
void switch_checkpoint(const char*,...);
unsigned switch_display_epoch();
bool switch_gpu_lost();
static double display_wait_ms=0;
void switch_add_wait(double ms){display_wait_ms+=ms;}
#endif
namespace {
#ifdef __SWITCH__
constexpr int width=1280,height=720;
#else
constexpr int width=960,height=544;
#endif
struct GpuVertex{float pos[2],w,depth,color[3],clut,page,bounds[4],uv[2];};
struct Rect {int x=0,y=0,w=0,h=0;};
struct Target {
    Rect view;
    unsigned stamp=0,scene=0;
    GLuint color=0,fbo=0,depth=0;
    bool valid=false,wide=false,changed=false;
    bool aa_resolved=false;
    // View is in game coordinates. A camera can rasterize into a smaller
    // surface while both display pages and the HUD stay at native size.
    int pixel_w=width,pixel_h=height;
};
Rect display{0,0,320,240},dirty{0,0,1024,512};
bool active=false,rgb24=false;
GLenum target_depth_format=GL_DEPTH_COMPONENT16;
bool stencil_available=false;
unsigned stamp=0;
std::array<Target,2> targets;
EGLDisplay device; EGLSurface surface;
GLuint primitive,show15,vram_tex,destination,previous;
#ifndef __SWITCH__
GLuint show24;
#endif
struct Uniforms {
    GLint fb,pos,bounds,window,depth,semi,blend,check,set,weight,filter;
} param;
const float quad[]={-1,-1,1,-1,-1,1,1,1};
unsigned scene_draws=0,guest_draws=0,presents=0,scene_updates=0,displayed_scenes=0;
u32 scene_number=0,last_displayed=0;
GLuint compile(GLenum type,const char *src,bool optional=false){
    auto id=glCreateShader(type);glShaderSource(id,1,&src,nullptr);glCompileShader(id);
    GLint ok=0;glGetShaderiv(id,GL_COMPILE_STATUS,&ok);
    if(!ok){
        char log[2048]{};glGetShaderInfoLog(id,sizeof(log),nullptr,log);log_line("Shader: %.185s",log);
        glDeleteShader(id);
        if(optional)return 0;
        unavailable("GLES shader compilation",type);
    }
    return id;
}
GLuint program(const char *vs,const char *fs,bool prim=false,bool optional=false){
    auto v=compile(GL_VERTEX_SHADER,vs,optional);
    if(!v)return 0;
    auto f=compile(GL_FRAGMENT_SHADER,fs,optional);
    if(!f){glDeleteShader(v);return 0;}
    auto p=glCreateProgram();
    glAttachShader(p,v);glAttachShader(p,f);
    const char *attribs[]={"inPos","inW","inInvDepth","inColorF","inClutF","inTexpageF","inUvBounds","inUV"};
    if(prim){for(unsigned i=0;i<8;++i)glBindAttribLocation(p,i,attribs[i]);}
    else glBindAttribLocation(p,0,"aPos");
    glLinkProgram(p);GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
    glDeleteShader(v);glDeleteShader(f);
    if(!ok){
        char log[2048]{};glGetProgramInfoLog(p,sizeof(log),nullptr,log);log_line("Program: %.185s",log);
        glDeleteProgram(p);
        if(optional)return 0;
        unavailable("GLES program link");
    }
    return p;
}
GLuint texture(unsigned unit,int w,int h,bool smooth=false,GLenum format=GL_RGBA,const void* pixels=nullptr){
    GLuint tex;glGenTextures(1,&tex);glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_2D,tex);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,smooth?GL_LINEAR:GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,smooth?GL_LINEAR:GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D,0,format,w,h,0,format,GL_UNSIGNED_BYTE,pixels);return tex;
}
void bind(unsigned unit,GLuint tex){glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_2D,tex);}
u32 expand_word(u16 v){
    auto expand=[](u32 n){return (n<<3)|(n>>2);};
    return expand(v&31)|(expand((v>>5)&31)<<8)|(expand((v>>10)&31)<<16)|(v&0x8000?0xff000000u:0u);
}
void upload(){
    if(!dirty.w)return;
    static std::vector<u32> pixels;
    pixels.resize(dirty.w*dirty.h);
    for(int y=0;y<dirty.h;++y)for(int x=0;x<dirty.w;++x){
        pixels[y*dirty.w+x]=expand_word(vram[y+dirty.y][x+dirty.x]);
    }
    bind(0,vram_tex);glTexSubImage2D(GL_TEXTURE_2D,0,dirty.x,dirty.y,dirty.w,dirty.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());dirty={};
}
#ifdef __SWITCH__
#include "../switch/presentation.inc"
// The pause menu normally uses only fixed-function blending. Borrow the
// 720p blend scratch texture while the full race is still resident.
static GLuint pause_image=0;
static unsigned pause_scene=0;
static bool pause_aa_resolved=false;
static void end_pause_copy(){
    if(!pause_scene)return;
    if(pause_image!=destination)glDeleteTextures(1,&pause_image);
    pause_scene=pause_image=0;
}
static void reserve_blend_destination(){
    // A legacy mask or blend may need its own readback. Never mix a
    // partially drawn overlay into the saved picture.
    if(pause_image && destination==pause_image)
        destination=texture(1,width,height);
}
#endif
void blit(GLuint tex,Rect src,int sw,int sh,bool flip,bool movie=false,bool race=false){
#ifdef __SWITCH__
    if(movie){
        tex=upload_movie(src);
        src={0,0,src.w,src.h};
        sw=src.w;sh=src.h;
    }
    const GLuint prog=tex==vram_tex?show_page:show15;
#else
    const GLuint prog=movie?show24:show15;
#endif
    glUseProgram(prog);bind(0,tex);
    glUniform2f(glGetUniformLocation(prog,"uOrigin"),src.x,flip?src.y+src.h:src.y);
    glUniform2f(glGetUniformLocation(prog,"uSize"),src.w,flip?-src.h:src.h);
#ifdef __SWITCH__
    glUniform2f(glGetUniformLocation(prog,"uTexSize"),sw,sh);
    if(prog==show15){
        const auto mode=race&&!movie?nfs4::graphics::display.aa:0;
        glUniform1i(glGetUniformLocation(prog,"uRaceAA"),mode);
        if(mode)glUniform2f(glGetUniformLocation(prog,"uPixel"),1.f/sw,1.f/sh);
    }
#else
    glUniform2f(glGetUniformLocation(prog,movie?"uVramSize":"uTexSize"),sw,sh);
    if(movie)glUniform1f(glGetUniformLocation(prog,"uScale"),1);
#endif
    for(unsigned i=1;i<8;++i)glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,quad);
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
}
bool create_surface(Target& rt,bool with_depth=true) {
#ifdef __SWITCH__
    // The 4:3 menu blits 1280 columns to 960. Filter the resolved image,
    // never the indexed VRAM words. The race still presents at 1:1.
    rt.color=texture(0,rt.pixel_w,rt.pixel_h,true);
#else
    rt.color=texture(0,width,height);
#endif
    glGenFramebuffers(1,&rt.fbo);glBindFramebuffer(GL_FRAMEBUFFER,rt.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,rt.color,0);
    if(with_depth){
        glGenRenderbuffers(1,&rt.depth);glBindRenderbuffer(GL_RENDERBUFFER,rt.depth);
        glRenderbufferStorage(GL_RENDERBUFFER,target_depth_format,rt.pixel_w,rt.pixel_h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,rt.depth);
        if(stencil_available)glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_STENCIL_ATTACHMENT,GL_RENDERBUFFER,rt.depth);
    }
    return rt.color&&rt.fbo&&(!with_depth||rt.depth)&&
           glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
}
void allocate(Target& rt) {
    if(!rt.color&&!create_surface(rt))unavailable("native scene framebuffer");
}
bool overlaps(Rect a,Rect b){return a.x<b.x+b.w&&b.x<a.x+a.w&&a.y<b.y+b.h&&b.y<a.y+a.h;}
Target *target(const Style& s){
    Target *best=nullptr;
    for(auto& t:targets){
        auto r=t.view;
        if(!t.stamp)continue;
        bool inside=s.l>=r.x && s.t>=r.y && s.r<r.x+r.w && s.b<r.y+r.h;
        bool covers=s.l<=r.x && s.t<=r.y && s.r>=r.x+r.w-1 && s.b>=r.y+r.h-1 &&
                    s.r-s.l+1-r.w<=64 && s.b-s.t+1-r.h<=32;
        if(!inside&&!covers)continue;
        if(!best || best->stamp<t.stamp)best=&t;
    }
    return best;
}
void scene_mask(bool write,bool car,bool decal){
    if(!stencil_available)return;
    if(!write&&!decal){glDisable(GL_STENCIL_TEST);return;}
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(decal?GL_EQUAL:GL_ALWAYS,car?1:0,255);
    glStencilOp(GL_KEEP,GL_KEEP,write?GL_REPLACE:GL_KEEP);
}
void vertex_attributes(const GpuVertex* v){
    const int sizes[]={2,1,1,3,1,1,4,2};unsigned k=0;
    for(unsigned i=0;i<8;++i){
        glEnableVertexAttribArray(i);
        const auto bytes=k*sizeof(float);
        const void* ptr=v?reinterpret_cast<const char*>(v)+bytes:reinterpret_cast<const void*>(bytes);
        glVertexAttribPointer(i,sizes[i],GL_FLOAT,GL_FALSE,sizeof(GpuVertex),ptr);
        k+=sizes[i];
    }
}
void submit(const GpuVertex *v,int count,GLenum mode,Rect clip,const Style& s,Rect view,bool depth,const Cutout& inset,
            bool car=false,bool decal=false,bool point=false){
    const int l=clip.x,r=l+clip.w,t=clip.y,b=t+clip.h;
    glEnable(GL_SCISSOR_TEST);glScissor(l,t,r-l,b-t);
    const bool write=depth&&count>=3&&!s.semi&&!s.check&&!s.set;
    scene_mask(write,car,decal);
    if(depth)glEnable(GL_DEPTH_TEST);else glDisable(GL_DEPTH_TEST);glDepthMask(write?GL_TRUE:GL_FALSE);
    glUseProgram(primitive);bind(0,vram_tex);bind(1,destination);
    glUniform2f(param.fb,2.f/view.w,2.f/view.h);glUniform2f(param.pos,0,0);glUniform1i(param.depth,depth);
    glUniform4f(param.window,255&~s.um,255&~s.vm,s.uo,s.vo);
    glUniform1f(param.semi,s.semi);glUniform1f(param.blend,(s.page>>5)&3);glUniform1f(param.set,s.set);glUniform1f(param.check,s.check);
    glUniform1f(param.weight,s.weight);
    glUniform1i(param.filter,point?3:write&&s.tex?1:0);
    if(s.fade){
        bind(2,previous);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,s.fade->width,s.fade->height,0,GL_RGBA,GL_UNSIGNED_BYTE,s.fade->rgba.data());
    }
    if(inset.address)glUniform4f(param.bounds,inset.l,inset.t,inset.r,inset.b);
    else glUniform4f(param.bounds,0,0,0,0);
    vertex_attributes(v);
    glDrawArrays(mode,0,count);
    if(stencil_available)glDisable(GL_STENCIL_TEST);
}
Rect batch_clip(const Target& target,const Style& s,float fit,float offset){
    const auto& view=target.view;
    const int w=target.pixel_w,h=target.pixel_h;
    const int l=std::max(0,int(std::floor(((s.l-view.x)*fit+offset)*w/view.w)));
    const int r=std::min(w,int(std::ceil(((s.r+1-view.x)*fit+offset)*w/view.w)));
    const int t=std::max(0,(s.t-view.y)*h/view.h);
    const int b=std::min(h,((s.b+1-view.y)*h+view.h-1)/view.h);
    return {l,t,r-l,b-t};
}
struct DrawBatch {
    Target *target=nullptr;
    Rect clip{};
    Style style{};
    bool depth=false,point=false;
#ifdef __SWITCH__
    bool menu=false,subtract=false,lines=false;
    unsigned effect=0;
    bool effect_car=false,effect_decal=false;
    struct Span {int end;bool subtract,lines;};
    std::vector<Span> spans;
    void menu_mode(bool sub,bool line){
        if(menu&&(sub!=subtract||line!=lines))
            spans.push_back({int(vertices.size()),subtract,lines});
        menu=true;subtract=sub;lines=line;
    }
#endif
    std::vector<GpuVertex> vertices;
} batch;
#ifdef __SWITCH__
#include "../switch/menu.inc"
void flush_batch();
#include "../switch/portable_ui.inc"
static unsigned ui_batches=0,dest_copies=0,ui_draws=0;
static bool model_drawn=false;
#include "../switch/frame_stats.inc"
FrameStats stats;
struct SceneTimes {
    using Clock=FrameStats::Clock;
    double prepare=0,submit=0,flush=0,upload=0,effect_ms=0;
    unsigned views=0,uploads=0,effects=0,runs=0;
    static double ms(Clock::time_point start,Clock::time_point end){
        return std::chrono::duration<double,std::milli>(end-start).count();
    }
} scene_times;
void finish_lights();
#endif
void flush_batch(){
#ifdef __SWITCH__
    finish_lights();
#endif
    if(batch.vertices.empty())return;
    glBindFramebuffer(GL_FRAMEBUFFER,batch.target->fbo);
    glViewport(0,0,batch.target->pixel_w,batch.target->pixel_h);
#ifdef __SWITCH__
    if(batch.style.ui_atlas){
        portable_ui::draw();
        ++ui_batches;
        batch.vertices.clear();
        return;
    }
    if(batch.effect){
        scene_mask(false,batch.effect_car,batch.effect_decal);
        frontend::draw_effect(batch.vertices.data(),int(batch.vertices.size()),batch.clip,
                              batch.target->view,batch.effect,batch.depth,true);
        ++scene_times.runs;
        batch.effect=0;
        batch.vertices.clear();
        return;
    }
    if(batch.menu){
        frontend::draw();
        ++ui_batches;
        batch.menu=false;
        batch.vertices.clear();
        return;
    }
#endif
    submit(batch.vertices.data(),int(batch.vertices.size()),GL_TRIANGLES,batch.clip,batch.style,batch.target->view,batch.depth,{},false,false,batch.point);
    batch.vertices.clear();
}
void check_egl(bool ok,const char *label){if(!ok)unavailable(label,eglGetError());}
#ifdef NFS4_HOST_NATIVE_SCENE
const char scene_vs[]=R"GLSL(#version 100
attribute vec4 aPos;
attribute vec2 aUV;
attribute vec4 aColor;
uniform mat4 uBasis;
uniform vec4 uArch;
varying mediump float vArch;
varying highp vec2 vUV;
varying vec3 vColor;
void main() {
    gl_Position = uBasis * aPos;
    vArch = dot(uArch, aPos);
    gl_Position.y = -gl_Position.y;
    vUV = aUV;
    vColor = aColor.rgb;
}
)GLSL";

const char scene_fs[]=R"GLSL(#version 100
precision mediump float;
uniform sampler2D uAtlas;
uniform float uCutoff;
uniform bool uTranslucent;
uniform float uLightScale;
varying mediump float vArch;
varying highp vec2 vUV;
varying vec3 vColor;
void main() {
    if (vArch < 0.0) discard;
    vec4 pixel = texture2D(uAtlas, vUV);
    if (pixel.a <= 0.0 || pixel.a < uCutoff) discard;
)GLSL"
#ifdef __SWITCH__
R"GLSL(
    // Atlas colours include coverage. Restore straight RGB for both the
    // depth-writing cutout and the GL_SRC_ALPHA translucent pass.
    pixel.rgb /= pixel.a;
)GLSL"
#endif
R"GLSL(
    gl_FragColor = vec4(pixel.rgb * vColor * uLightScale, uTranslucent ? pixel.a : 0.0);
}
)GLSL";

struct SceneProgram {
    GLuint id;
    GLint basis,uv,color,cutoff,translucent,light_scale,arch;
} scene_program{};

struct GlSceneBackend : SceneLighting {
#ifdef __SWITCH__
    static inline nfs4::graphics::ViewDaylight daylight;
#endif
    using Texture=GLuint;
#ifndef __SWITCH__
    static void bind_colors(const u32* rgb,unsigned){
        glVertexAttribPointer(scene_program.color,4,GL_UNSIGNED_BYTE,GL_TRUE,0,rgb);
    }
#endif
    static inline bool reflected_view=false,clockwise=false;
    static void winding(bool reversed){
        if(clockwise==reversed)return;
        glFrontFace(reversed?GL_CW:GL_CCW);
        clockwise=reversed;
    }
    struct Buffers : LightingSource {
#ifdef __SWITCH__
        decltype(scene_geometry::ResidentMeshData::vertices) points;
        std::vector<u16> order;
#else
        GLuint vertices=0,indices=0;
#endif
        size_t vertex_limit=0,index_limit=0;

        Buffers()=default;
        Buffers(const Buffers&)=delete;
        Buffers& operator=(const Buffers&)=delete;
#ifndef __SWITCH__
        ~Buffers(){
            glDeleteBuffers(1,&vertices);
            glDeleteBuffers(1,&indices);
        }

#endif
        bool upload(scene_geometry::ResidentMeshData& data){
            if(data.indices.empty())return true;
            vertex_limit=data.vertices.size();
            index_limit=data.indices.size();
#ifdef __SWITCH__
            // Keep a single CPU copy for both lighting and stream assembly.
            points.swap(data.vertices);
            order.swap(data.indices);
            return true;
#else
            for(const auto& batch:data.batches){
                if(size_t(batch.first_vertex)+batch.vertex_count>vertex_limit||
                   size_t(batch.first_index)+batch.index_count>index_limit)return false;
                for(unsigned i=0;i<batch.index_count;++i)
                    if(data.indices[batch.first_index+i]>=batch.vertex_count)return false;
            }
            glGenBuffers(1,&vertices);
            glGenBuffers(1,&indices);
            glBindBuffer(GL_ARRAY_BUFFER,vertices);
            glBufferData(GL_ARRAY_BUFFER,data.vertices.size()*sizeof(mesh::Vertex),
                         data.vertices.data(),GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,indices);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER,data.indices.size()*sizeof(u16),
                         data.indices.data(),GL_STATIC_DRAW);
            glBindBuffer(GL_ARRAY_BUFFER,0);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,0);
            return glGetError()==GL_NO_ERROR;
#endif
        }
    };

#ifdef __SWITCH__
#include "../switch/scene.inc"
#endif
    static Texture create_texture(bool required){
#ifdef __SWITCH__
        if(const auto error=glGetError())unavailable("Switch before scene atlas",error);
#endif
        const auto image=texture(0,AtlasLayout::size,AtlasLayout::size,true);
        const auto error=glGetError();
#ifdef __SWITCH__
        if(error==GL_NO_ERROR)atlas_filters.add(image);
#endif
        if(error==GL_NO_ERROR)return image;
        if(required)unavailable("GLES scene atlas",error);
#ifdef __SWITCH__
        log_line("Switch optional palette allocation failed %08x",unsigned(error));
#endif
        glDeleteTextures(1,&image);
        return 0;
    }

    static void destroy_texture(Texture image){
#ifdef __SWITCH__
        if(switch_gpu_lost())return;
        atlas_filters.remove(image);
#endif
        glDeleteTextures(1,&image);
    }

    static void upload_texture(Texture image,int x,int y,int w,int h,const u32* pixels){
#ifdef __SWITCH__
        const auto start=SceneTimes::Clock::now();
#endif
        bind(0,image);
        glTexSubImage2D(GL_TEXTURE_2D,0,x,y,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
#ifdef __SWITCH__
        scene_times.upload+=SceneTimes::ms(start,SceneTimes::Clock::now());
        ++scene_times.uploads;
#endif
    }

    static void retire(){
#ifdef __SWITCH__
        // The last replay view may still reference both the atlas and
        // stream buffers. Drain it before rebuilding the front end.
        if(!switch_gpu_lost()){
            glFinish();
            stream().release();
        }
#endif
    }

    static mesh::Surface* surface(unsigned count){
        static std::vector<mesh::Surface> stream;
        stream.resize(count);
        return stream.data();
    }
    static void draw(Texture image,const Buffers& buffers,unsigned first_vertex,unsigned vertex_count,
                     unsigned first_index,unsigned index_count,bool two_sided,bool cutout,int blend,
                     const scene_geometry::ClipBasis& basis,bool write_depth,bool car,u32 tint=0xffffffff,
                     const mesh::Surface* surface_data=nullptr,const std::array<float,4>* clip=nullptr,
                     const depth_palette::Pages<Texture>& palettes={}){
        if(!index_count)return;
        if(!vertex_count||size_t(first_vertex)+vertex_count>buffers.vertex_limit||
           size_t(first_index)+index_count>buffers.index_limit)
            unavailable("GLES resident range",first_index);
#ifdef __SWITCH__
        const bool baked=car&&!surface_data&&tint==unlit_car;
        auto queue=[&](Texture tex,const u32* light,bool first){
            stream().append(tex,buffers,first_vertex,vertex_count,first_index,index_count,
                            two_sided,cutout,scene_layer_blend(blend,first,write_depth,cutout),basis,first&&write_depth,
                            car,baked,light,surface_data,clip);
        };
        if(surface_data||baked){queue(image,nullptr,true);return;}
        static std::vector<u32> colors;
        colors.resize(vertex_count);
        const auto points=buffers.points.cbegin()+first_vertex;
        if(car)std::fill_n(colors.data(),vertex_count,tint);
        else if(!daylight.shade(lighting,points,vertex_count,instance.light,basis,
                                [](unsigned i,const auto&,u32 rgb){colors[i]=modulate_light(rgb);})){
            shade(points,vertex_count,basis,colors.data());
        }
        if(palettes[0]){
            static depth_palette::Layers layers;
            layers.draw(points,vertex_count,basis,
                        lighting.near_depth,lighting.scale,colors.data(),[&](unsigned i,const u32* rgb,bool first){
                            queue(palettes[i],rgb,first);
                        });
        }else queue(image,colors.data(),true);
#else
        if(two_sided)glDisable(GL_CULL_FACE);
        else{
            // The car mesh builder has already swapped reflected part indices.
            // Late translucent draws can alternate between terrain and cars.
            winding(reflected_view&&!car);
            glEnable(GL_CULL_FACE);
        }
        glDepthMask(write_depth?GL_TRUE:GL_FALSE);
        scene_mask(write_depth,car,false);
        if(blend<0)glDisable(GL_BLEND);
        else{
            glEnable(GL_BLEND);
            glBlendEquation(blend==2?GL_FUNC_REVERSE_SUBTRACT:GL_FUNC_ADD);
            glBlendFunc(GL_SRC_ALPHA,blend==0?GL_ONE_MINUS_SRC_ALPHA:GL_ONE);
        }
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,blend<0?GL_TRUE:GL_FALSE);
        glUniform1f(scene_program.cutoff,blend<0&&cutout?.5f:0.f);
        glUniform1i(scene_program.translucent,blend>=0);
        if(clip)glUniform4fv(scene_program.arch,1,clip->data());
        else glUniform4f(scene_program.arch,0,0,0,0);
        glUniformMatrix4fv(scene_program.basis,1,GL_FALSE,basis.data());
        bind(0,image);

        glBindBuffer(GL_ARRAY_BUFFER,buffers.vertices);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,buffers.indices);
        const size_t offset=size_t(first_vertex)*sizeof(mesh::Vertex);
        glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,sizeof(mesh::Vertex),reinterpret_cast<const void*>(offset));
        glVertexAttribPointer(scene_program.uv,2,GL_FLOAT,GL_FALSE,sizeof(mesh::Vertex),
                              reinterpret_cast<const void*>(offset+offsetof(mesh::Vertex,u)));
        const bool baked=car&&!surface_data&&tint==unlit_car;
        glUniform1f(scene_program.light_scale,baked?1.f:2.f);
        if(surface_data){
            glBindBuffer(GL_ARRAY_BUFFER,0);
            glVertexAttribPointer(scene_program.uv,2,GL_FLOAT,GL_FALSE,sizeof(mesh::Surface),&surface_data->u);
            glVertexAttribPointer(scene_program.color,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(mesh::Surface),&surface_data->color);
        }else if(baked)glVertexAttribPointer(scene_program.color,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(mesh::Vertex),
                                    reinterpret_cast<const void*>(offset+offsetof(mesh::Vertex,color)));
        else{
            static std::vector<u32> colors;
            colors.resize(vertex_count);
            if(car)std::fill_n(colors.data(),vertex_count,tint);
            else shade(buffers.light_vertices.data()+first_vertex,vertex_count,basis,colors.data());
            glBindBuffer(GL_ARRAY_BUFFER,0);
            if(palettes[0]){
                static depth_palette::Layers layers;
                layers.draw(buffers.light_vertices.data()+first_vertex,vertex_count,basis,
                    lighting.near_depth,lighting.scale,colors.data(),[&](unsigned i,const u32* rgb,bool first){
                        if(!first){
                            glDepthMask(GL_FALSE);
                            glEnable(GL_BLEND);
                            glBlendEquation(blend==2?GL_FUNC_REVERSE_SUBTRACT:GL_FUNC_ADD);
                            glBlendFunc(GL_SRC_ALPHA,GL_ONE);
                            glUniform1i(scene_program.translucent,1);
                            glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
                        }
                        bind(0,palettes[i]);
                        bind_colors(rgb,vertex_count);
                        glDrawElements(GL_TRIANGLES,index_count,GL_UNSIGNED_SHORT,
                                       reinterpret_cast<const void*>(size_t(first_index)*sizeof(u16)));
                    });
                return;
            }
            bind_colors(colors.data(),vertex_count);
        }
        glDrawElements(GL_TRIANGLES,index_count,GL_UNSIGNED_SHORT,
                       reinterpret_cast<const void*>(size_t(first_index)*sizeof(u16)));
#endif
    }
};

#ifdef __SWITCH__
// Both objects must outlive EGL shutdown even on exit during a race.
struct {
    GlSceneBackend::ViewStream stream;
    RaceSceneRenderer<GlSceneBackend> renderer;
} race_state;
GlSceneBackend::ViewStream& GlSceneBackend::stream(){return race_state.stream;}
auto& race_renderer=race_state.renderer;
#else
RaceSceneRenderer<GlSceneBackend> race_renderer;
#endif
Target* race_target=nullptr;
struct RaceEffect {
    std::array<Vertex,4> points;
    Style style;
    u32 command;
    int count;
    bool sprite;
};
std::vector<RaceEffect> race_effects;
#endif
#ifdef __SWITCH__
#include "../switch/graphics.inc"
#include "../switch/upscale.inc"
#endif
}

#ifdef NFS4_HOST_NATIVE_SCENE
#ifdef __SWITCH__
static u32 env_begin=0,env_end=0;
static bool race_prepared=false,first_race_view=false;
static bool first_camera_submitted=false;
static Target* opening_page=nullptr;
static SceneTimes::Clock::time_point first_view_start,first_page_ready;
static s32 prior_priority;
static bool raised_priority=false;
static s32 prior_core;
static u64 prior_mask;
static bool moved_render_thread=false;
static void isolate_render_thread(){
    // Keep the race thread off the startup core used by the background
    // writer. Leave a third core available to the audio worker.
    u64 allowed=0;
    if(svcGetCurrentProcessorNumber()!=0||
       R_FAILED(svcGetInfo(&allowed,InfoType_CoreMask,CUR_PROCESS_HANDLE,0))||
       (allowed&7)!=7||
       R_FAILED(svcGetThreadCoreMask(&prior_core,&prior_mask,CUR_THREAD_HANDLE)))return;
    moved_render_thread=R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE,1,2));
    // Keep the presentation path ahead of background application work.
    // Never demote a higher priority or outrank the audio mixer (0x25).
    constexpr s32 race_priority=0x28;
    if(moved_render_thread&&
       R_SUCCEEDED(svcGetThreadPriority(&prior_priority,CUR_THREAD_HANDLE))&&
       prior_priority>race_priority)
        raised_priority=R_SUCCEEDED(svcSetThreadPriority(CUR_THREAD_HANDLE,race_priority));
    log_line("Switch race thread core %d priority %d -> %d",svcGetCurrentProcessorNumber(),
             prior_priority,raised_priority?race_priority:prior_priority);
}
// Include the last partial 5 s window in the end-of-run validation.
static unsigned race_swaps=0,sequence_errors=0,previous_view=0;
void switch_loaded_maps(u32 first,u32 end){
    env_begin=first;env_end=end;
}
void switch_prepare_maps(Memory& m){
    race_scale.prepare();
    if(game_cpu&&env_begin&&env_end>env_begin)
        race_renderer.prepare_maps(m,game_cpu->GP,env_begin,env_end);
    env_begin=env_end=0;
    if(game_cpu){
        race_renderer.prepare_grid(m,game_cpu->GP);
        // The results transition also prepares maps, while the last
        // driving view is still waiting to be presented.
        const bool loading=!race_prepared;
        if(loading){
            GlSceneBackend::stream().prepare();
            batch.vertices.reserve(4096);
            race_prepared=first_race_view=true;
            first_camera_submitted=false;
            opening_page=nullptr;
            first_view_start=first_page_ready={};
            isolate_render_thread();
            race_swaps=sequence_errors=0;
            previous_view=scene_number;
        }
        // Drain grid uploads once, before timing the opening camera. The
        // results transition may still have a live race view in flight.
        if(loading)glFinish();
        else glFlush();
        const auto heap=mallinfo();
        log_line("Switch grid heap %u KiB used, %u KiB free in arena, %u atlas textures",
                 unsigned(heap.uordblks>>10),unsigned(heap.fordblks>>10),unsigned(atlas_filters.images.size()));
    }
}
#endif
void release_race_scene(){
#ifdef __SWITCH__
    if(raised_priority){
        if(R_FAILED(svcSetThreadPriority(CUR_THREAD_HANDLE,prior_priority)))
            log_line("Switch race thread priority restore failed");
        raised_priority=false;
    }
    if(moved_render_thread){
        if(R_FAILED(svcSetThreadCoreMask(CUR_THREAD_HANDLE,prior_core,prior_mask)))
            log_line("Switch race thread affinity restore failed");
        moved_render_thread=false;
    }
    opening_page=nullptr;
    race_prepared=first_race_view=false;
    race_scale.release();
    end_pause_copy();
    const bool loaded=race_renderer.loaded();
#endif
    race_target=nullptr;
    race_effects.clear();
    race_renderer.reset();
#ifdef __SWITCH__
    if(loaded){
        const auto heap=mallinfo();
        log_line("Switch race released, heap %u KiB used, %u KiB free in arena",
                 unsigned(heap.uordblks>>10),unsigned(heap.fordblks>>10));
    }
#endif
}

const scene_geometry::TrackGeometry* load_race_scene(const std::string& name,Memory& memory){
    if(scene_program.id)return race_renderer.load(name,memory);
    return nullptr;
}

#ifdef NFS4_INDEPENDENT_SIM
bool pipeline::freeze_render_view(Memory& m,const RaceSceneFrame& frame){
    return race_renderer.freeze(m,frame);
}
#endif
#ifdef NFS4_SCENE_JOBS
bool plan_world(const RaceSceneWorld& world){
    return race_renderer.plan_world(world);
}
#endif
void draw_race_scene(int,Memory& m,const RaceSceneFrame& frame){
    if(!race_target||!race_renderer.loaded())return;
#ifdef __SWITCH__
    const auto scene_start=SceneTimes::Clock::now();
#endif
    flush_batch();
#ifdef __SWITCH__
    race_target->changed=true;
#endif
    const auto view=race_target->view;
    GlSceneBackend::reflected_view=frame.reverse_winding;
    unsigned layers=frame.material_triangles;
    for(const auto& effect:race_effects)if(effect.count>=3&&effect.points[0].owner)layers+=effect.count-2;
    race_renderer.draw(m,frame,view.w,view.h,scene_number,frame.direct_effects+race_effects.size(),[]{
#ifdef __SWITCH__
        GlSceneBackend::daylight.begin(GlSceneBackend::lighting,*GlSceneBackend::memory);
#endif
        glBindFramebuffer(GL_FRAMEBUFFER,race_target->fbo);
        glViewport(0,0,race_target->pixel_w,race_target->pixel_h);
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glUseProgram(scene_program.id);
        for(unsigned i=0;i<8;++i)glDisableVertexAttribArray(i);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(scene_program.uv);
        glEnableVertexAttribArray(scene_program.color);
    },layers);
#ifdef __SWITCH__
    const auto submit_start=SceneTimes::Clock::now();
    atlas_filters.apply();
    GlSceneBackend::stream().submit();
    // Start the 3D pass while the CPU prepares the overlay. This is a
    // submission only. The camera, effects and HUD still share one flip.
    if(Display_RaceActive&&!pause_scene)glFlush();
    scene_times.prepare+=SceneTimes::ms(scene_start,submit_start);
    scene_times.submit+=SceneTimes::ms(submit_start,SceneTimes::Clock::now());
    ++scene_times.views;
    if(first_race_view)first_camera_submitted=true;
#endif
    glBindBuffer(GL_ARRAY_BUFFER,0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,0);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    GlSceneBackend::winding(false);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    const auto error=glGetError();
    if(error!=GL_NO_ERROR)unavailable("GLES resident scene draw",error);
    for(const auto& effect:race_effects)
        graphics_draw(effect.points.data(),effect.count,effect.style,effect.command,effect.sprite);
    race_effects.clear();
}
#endif

void graphics_init(){
#ifdef __vita__
    log_line("FIOS2 SDK module: %08x",unsigned(sceSysmoduleLoadModule(SCE_SYSMODULE_FIOS2)));
    log_line("ULT SDK module: %08x",unsigned(sceSysmoduleLoadModule(SCE_SYSMODULE_ULT)));
    for(auto file:{"app0:module/libgpu_es4_ext.suprx","app0:module/libpvr2d.suprx",
                   "app0:module/libpvrPSP2_WSEGL.suprx","app0:module/libIMGEGL.suprx"}){
        int rc=sceKernelLoadStartModule(file,0,nullptr,0,nullptr,nullptr);
        log_line("GLES module %s: %08x",file,unsigned(rc));
        if(!std::strncmp(file,"app0:",5) && rc<0){log_line("Using guest display until the graphics module loads");return;}
    }
    if(!PVRSRVInitializeAppHint || !eglGetDisplay){log_line("GLES libraries unavailable, using guest display");return;}
    PVRSRV_PSP2_APPHINT hint{};PVRSRVInitializeAppHint(&hint);
    hint.ui32CDRAMTexHeapSize=16*1024*1024;hint.ui32UNCTexHeapSize=8*1024*1024;
    hint.ui32DefaultVertexBufferSize=512*1024;hint.ui32MaxVertexBufferSize=2*1024*1024;
    hint.bEnableMemorySpeedTest=0;hint.bTrackUSCMemory=0;
    hint.bEnableCDRAMAutoExtend=hint.bEnableUNCAutoExtend=1;
    PVRSRVCreateVirtualAppHint(&hint);
    log_line("GLES2 module: %08x",unsigned(sceKernelLoadStartModule("app0:module/libGLESv2.suprx",0,nullptr,0,nullptr,nullptr)));
    const EGLint surface_type=EGL_WINDOW_BIT;
#elif defined(__SWITCH__)
    race_scene_enabled=true;
    const EGLint surface_type=EGL_WINDOW_BIT;
    auto* window=nwindowGetDefault();
    if(!window)unavailable("Switch default window");
    const auto result=nwindowSetDimensions(window,width,height);
    if(R_FAILED(result))unavailable("Switch surface dimensions",result);
#else
#ifdef NFS4_HOST_NATIVE_SCENE
    const auto* native=std::getenv("NFS4_TRACE_NATIVE_SCENE");
    race_scene_enabled=native&&std::strcmp(native,"1")==0;
#ifdef NFS4_DIRECT_DRAWS
    race_scene_enabled=true;
#endif
#ifndef NFS4_PROJECTED_PRECISION
    if(race_scene_enabled)unavailable("native race rendering requires a projected-precision host build");
#endif
    if(!std::getenv("NFS4_TRACE_GLES")&&!race_scene_enabled)return;
#else
    if(!std::getenv("NFS4_TRACE_GLES"))return;
#endif
    const EGLint surface_type=EGL_PBUFFER_BIT;
#endif
    device=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    check_egl(device!=EGL_NO_DISPLAY && eglInitialize(device,nullptr,nullptr),"eglInitialize");
#ifdef __SWITCH__
    // A failed context creation also needs to retire the display before
    // the next NRO reuses the applet process.
    static EGLContext owned_context=EGL_NO_CONTEXT;
    const auto close_display=[]{
        if(switch_gpu_lost())return;
        if(owned_context!=EGL_NO_CONTEXT){
            if(eglGetCurrentContext()==owned_context){
                release_race_scene();
                eglMakeCurrent(device,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
            }
            eglDestroyContext(device,owned_context);
        }
        if(surface!=EGL_NO_SURFACE)eglDestroySurface(device,surface);
        eglTerminate(device);
    };
    if(std::atexit(close_display)!=0){
        close_display();
        unavailable("Switch EGL cleanup registration");
    }
#endif
    log_line("EGL client APIs: %s",eglQueryString(device,EGL_CLIENT_APIS));
    check_egl(eglBindAPI(EGL_OPENGL_ES_API),"eglBindAPI");
    const EGLint attrs[]={EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_SURFACE_TYPE,surface_type,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_NONE};
    EGLConfig cfg{};EGLint n=0;check_egl(eglChooseConfig(device,attrs,&cfg,1,&n)&&n>0,"eglChooseConfig");
#ifdef __vita__
    surface=eglCreateWindowSurface(device,cfg,(EGLNativeWindowType)0,nullptr);
#elif defined(__SWITCH__)
    surface=eglCreateWindowSurface(device,cfg,window,nullptr);
#else
    const EGLint sz[]={EGL_WIDTH,width,EGL_HEIGHT,height,EGL_NONE};surface=eglCreatePbufferSurface(device,cfg,sz);
#endif
    const EGLint version[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    auto ctx=eglCreateContext(device,cfg,EGL_NO_CONTEXT,version);
#ifdef __SWITCH__
    owned_context=ctx;
#endif
    check_egl(ctx!=EGL_NO_CONTEXT&&surface!=EGL_NO_SURFACE&&eglMakeCurrent(device,surface,surface,ctx),"eglMakeCurrent");
#ifdef __SWITCH__
    check_egl(eglSwapInterval(device,1),"Switch swap interval");
    init_light_program();
    portable_ui::init();
    frontend::init();
#endif
#if defined(__SWITCH__)
    // Switch EGL may report 0 x 0 before the first buffer is acquired.
    // Check the same native window passed to eglCreateWindowSurface.
    u32 w=0,h=0;
    const auto window_size=nwindowGetDimensions(window,&w,&h);
    if(R_FAILED(window_size))unavailable("Switch window query",window_size);
    glViewport(0,0,width,height);
#else
    EGLint w=0,h=0;eglQuerySurface(device,surface,EGL_WIDTH,&w);eglQuerySurface(device,surface,EGL_HEIGHT,&h);
#endif
    if(w!=width||h!=height)unavailable("unexpected GLES surface size",u32(w)<<16|u32(h));
    log_line("GLES surface %d x %d on %s",int(w),int(h),glGetString(GL_RENDERER));
    primitive=program(shader::PrimVs120,shader::PrimFs120,true);
    show15=program(shader::FullscreenVs120,shader::PresentFs120);
#ifdef __SWITCH__
    show_page=program(shader::FullscreenVs120,page_fs);
#else
    show24=program(shader::FullscreenVs120,shader::Present24Fs120);
#endif
    glUseProgram(primitive);
    auto loc=[](const char *s){return glGetUniformLocation(primitive,s);};
    param={loc("uFbInv"),loc("uPosBias"),loc("uInsetBounds"),loc("uTexWindow"),loc("uDepthEnabled"),loc("uSemiTrans"),loc("uBlendMode"),loc("uCheckMask"),loc("uSetMask"),loc("uPreviousWeight"),loc("uPageFilter")};
    glUniform1i(loc("uVram"),0);glUniform1i(loc("uDest"),1);glUniform1i(loc("uPreviousImage"),2);
    glUniform1i(loc("uTrueColor"),1);glUniform1f(loc("uScale"),1);
    glUniform2f(loc("uVramSize"),1024,512);glUniform2f(loc("uDestSize"),width,height);
    vram_tex=texture(0,1024,512);destination=texture(1,width,height);previous=texture(2,1,1,true);
    glDisable(GL_DITHER);glDepthFunc(GL_LEQUAL);active=true;
#ifdef NFS4_HOST_NATIVE_SCENE
    if(race_scene_enabled){
        const auto* extensions=reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        if(extensions&&std::strstr(extensions,"GL_OES_packed_depth_stencil")){
            target_depth_format=GL_DEPTH24_STENCIL8_OES;
            stencil_available=true;
        }else if(extensions&&std::strstr(extensions,"GL_OES_depth24"))
            target_depth_format=GL_DEPTH_COMPONENT24_OES;
        const auto id=program(scene_vs,scene_fs);
        scene_program={id,glGetUniformLocation(id,"uBasis"),glGetAttribLocation(id,"aUV"),
                       glGetAttribLocation(id,"aColor"),glGetUniformLocation(id,"uCutoff"),
                       glGetUniformLocation(id,"uTranslucent"),glGetUniformLocation(id,"uLightScale"),glGetUniformLocation(id,"uArch")};
#ifdef __SWITCH__
        log_line("Native race scene enabled on Switch GLES");
#else
        log_line("Native race scene enabled on Windows GLES");
#endif
    }
#endif
}
static bool camera_start=false;
void graphics_begin_camera(){flush_batch();camera_start=true;}
#ifdef __SWITCH__
// Pause uses MoveImage on alternating pages. Only the render targets hold
// the native race image. Cache it once, before any menu overlay is drawn.
bool graphics_pause_copy(int x,int y,int w,int h,int dx,int dy){
    if(!active||rgb24||!scene_number||w<=0||h<=0)return false;
    race_scale.finish();
    auto contains=[&](const Rect& page,int l,int t){
        return l>=page.x&&t>=page.y&&l+w<=page.x+page.w&&t+h<=page.y+page.h;
    };
    Target *src=nullptr,*dst=nullptr;
    for(auto& page:targets){
        if(!page.stamp)continue;
        if(contains(page.view,x,y))src=&page;
        if(contains(page.view,dx,dy))dst=&page;
    }
    if(!src||!dst||src==dst||x-src->view.x!=dx-dst->view.x||
       y-src->view.y!=dy-dst->view.y)return false;
    if(!pause_scene&&(!src->valid||!src->wide||!src->scene))return false;
    flush_batch();
    if(!pause_scene){
        pause_image=destination;
        glBindFramebuffer(GL_FRAMEBUFFER,src->fbo);
        bind(0,pause_image);
        glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,width,height);
        if(const auto error=glGetError())unavailable("Switch pause capture",error);
        // Later copies read the frozen image, not the page named by
        // MoveImage. Its scene can trail the currently submitted camera.
        pause_scene=src->scene;
        pause_aa_resolved=src->aa_resolved;
        log_line("Switch pause captured scene %u",pause_scene);
    }
    allocate(*dst);
    glBindFramebuffer(GL_FRAMEBUFFER,dst->fbo);
    glViewport(0,0,width,height);
    glDisable(GL_SCISSOR_TEST);glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);glDisable(GL_STENCIL_TEST);
    blit(pause_image,{0,0,width,height},width,height,false);
    dst->valid=dst->wide=dst->changed=true;
    dst->scene=pause_scene;
    dst->aa_resolved=pause_aa_resolved;
    return true;
}
#endif
void graphics_target(int x,int y,int w,int h){
    const Rect region{x,y,w,h};
    flush_batch();
    for(auto& t:targets)if(t.stamp&&x==t.view.x&&y==t.view.y&&w==t.view.w&&h==t.view.h){t.stamp=++stamp;return;}
    auto& t=*std::min_element(targets.begin(),targets.end(),[](const Target& a,const Target& b){return a.stamp<b.stamp;});
#ifdef __SWITCH__
    if(race_scale.page==&t)race_scale.finish();
#endif
    t.view=region;t.stamp=++stamp;t.valid=false;
}
void graphics_view(int x,int y,int w,int h,bool movie){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    flush_batch();display={x,y,w,h};rgb24=movie;
    if(!active||movie)return;
    graphics_target(x,y,w,h);
}
unsigned graphics_scene_number(){
#ifdef NFS4_INDEPENDENT_SIM
    if(pipeline::pending())return pipeline::displayed();
#endif
    for(const auto& t:targets)if(!rgb24&&t.valid&&t.wide&&t.view.x==display.x&&
        t.view.y==display.y&&t.view.w==display.w&&t.view.h==display.h)return t.scene;
    return 0;
}
void graphics_begin_scene(){
    flush_batch();
#ifdef __SWITCH__
    if(first_race_view){
        if(first_view_start==SceneTimes::Clock::time_point{})
            first_view_start=SceneTimes::Clock::now();
        else if(!first_camera_submitted)
            first_race_view=false; // Don't block a non-3D transition indefinitely.
    }
    race_scale.finish();
    race_scale.prepare();
    race_scale.awaiting_camera=race_scale.mode!=0;
    if(pause_scene){
        // Retire the last overlay before the first view after a pause,
        // including the final view before returning to the menu.
        glFinish();
        if(const auto error=glGetError())unavailable("Switch pause overlay",error);
        log_line("Switch pause closed scene %u",pause_scene);
        end_pause_copy();
    }
#endif
#ifdef NFS4_HOST_NATIVE_SCENE
    race_target=nullptr;
    race_effects.clear();
#endif
    if(!scene_number)log_line("First game race scene, framebuffer %d,%d %dx%d",display.x,display.y,display.w,display.h);
    ++scene_number;++scene_updates;
}
void graphics_vram_fill(int x,int y,int w,int h,u16){graphics_vram_change(x,y,w,h);}
void graphics_vram_change(int x,int y,int w,int h){
    if(!active||w<=0||h<=0)return;
    if(x<0 || y<0 || x+w>1024 || y+h>512){x=y=0;w=1024;h=512;}
#ifdef __SWITCH__
    frontend::changing=true;
#endif
    flush_batch();
    Rect change{x,y,w,h};
#ifdef __SWITCH__
    frontend::changing=false;
    frontend::invalidate(x,y,w,h);
    if(race_scale.page&&overlaps(change,race_scale.page->view))race_scale.finish();
#endif
    invalidate_page_regions(x,y,w,h);
    if(!dirty.w)dirty=change;
    else{int r=std::max(x+w,dirty.x+dirty.w),b=std::max(y+h,dirty.y+dirty.h);dirty.x=std::min(x,dirty.x);dirty.y=std::min(y,dirty.y);dirty.w=r-dirty.x;dirty.h=b-dirty.y;}
    for(auto& t:targets)if(t.valid&&overlaps(change,t.view))t.valid=false;
}
bool graphics_draw(const Vertex *points,int count,const Style& s,u32 command,bool sprite){
#ifndef NFS4_DIRECT_DRAWS
    if(rgb24)return false;
#endif
    if(!active||s.l>s.r||s.t>s.b)return false;
    Target *rt=target(s);
    if(!rt){
        ++guest_draws;
        if(Display_RaceActive && guest_draws<4)log_line("Guest target clip %d,%d..%d,%d display %d,%d %dx%d",s.l,s.t,s.r,s.b,display.x,display.y,display.w,display.h);
        return false;
    }
    ++scene_draws;
    auto view=rt->view;
#ifdef __SWITCH__
    // Pause panels and controller guides may arrive outside a HUD pass.
    // They belong on the native page, never in the scaled race target.
    const bool hud=s.ui_atlas||drawing_hud();
    if(!batch.vertices.empty()&&batch.style.ui_atlas!=s.ui_atlas)flush_batch();
    if(rt->wide!=bool(Display_RaceActive))rt->valid=false;
    if(race_scale.mode)rt=race_scale.select(rt,Display_RaceActive&&!pause_scene&&!hud);
    if(!pause_scene&&(!rt->valid||rt->scene!=scene_number))rt->aa_resolved=false;
    if(hud&&Display_RaceActive&&!pause_scene&&rt->valid&&rt->scene==scene_number)
        race_scale.before_hud(*rt);
    const int width=rt->pixel_w,height=rt->pixel_h;
#else
    const bool hud=drawing_hud();
#endif
    if(batch.target!=rt || !rt->valid || rt->scene!=scene_number || dirty.w)flush_batch();
    upload();allocate(*rt);
    if(batch.vertices.empty()
#ifdef __SWITCH__
       &&lights.used==0
#endif
    ){
        glBindFramebuffer(GL_FRAMEBUFFER,rt->fbo);glViewport(0,0,width,height);
        glDisable(GL_SCISSOR_TEST);glDisable(GL_DEPTH_TEST);
    }
    if(!rt->valid || rt->scene!=scene_number||camera_start){
        camera_start=false;
        glDepthMask(GL_TRUE);glClearDepthf(1);glClear(GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
        rt->scene=scene_number;
    }
    if(!rt->valid){
        blit(vram_tex,view,1024,512,false);rt->valid=true;
    }
#ifdef __SWITCH__
    rt->changed=true;
#endif
    rt->wide=Display_RaceActive;
#ifdef NFS4_HOST_NATIVE_SCENE
    if(race_scene_enabled&&rt->wide&&!hud){
        race_target=rt;
        if(!s.fade&&race_scene_effect_packet(command)){
            auto& effect=race_effects.emplace_back();
            std::copy_n(points,count,effect.points.begin());
            effect.style=s;
            effect.command=command;
            effect.count=count;
            effect.sprite=sprite;
            return true;
        }
    }
#endif
    float fit=rt->wide&&hud?((4.f/3)/(float(width)/height)):1.f;
    float offset=(1-fit)*view.w*.5f*(1+(s.anchor==2?hud_side(command):s.anchor));
#ifdef __SWITCH__
    if(!nfs4::graphics::display.wide_hud)offset=(1-fit)*view.w*.5f;
    if(rt->wide&&!hud&&!sprite&&!s.tex&&!s.check&&!s.set&&!s.fade&&
       draw_light(*rt,points,count,s)){
        batch.target=rt;
        return true;
    }
    finish_lights();
    if(s.ui_atlas){
        ++ui_draws;
        portable_ui::append(*rt,points,count,s,fit,offset);
        return true;
    }
#endif
    GpuVertex v[4]{};
    float u0=points[0].u,u1=u0,v0=points[0].v,v1=v0;
    for(int i=1;i<count;++i){u0=std::min(u0,points[i].u);u1=std::max(u1,points[i].u);v0=std::min(v0,points[i].v);v1=std::max(v1,points[i].v);}
    // Clamp the bilinear footprint inside the tile, excluding the
    // half-texel endpoints of menu and HUD tiles, including flipped UVs.
    if(s.tex&&!sprite&&(!rt->wide||hud)&&count==4){
        if(u1>u0){u0=std::ceil(u0);u1=std::floor(u1);}
        if(v1>v0){v0=std::ceil(v0);v1=std::floor(v1);}
    }
    const bool point=s.tex&&!s.fade&&!rt->wide&&!hud&&!sprite&&count==3&&s.preview_reflection;
    float x0=width,y0=height,x1=0,y1=0;bool depth=rt->wide&&!hud&&!sprite&&count>=2;
    for(int i=0;i<count;++i){
        const auto& p=points[i];auto& a=v[i];a.pos[0]=(p.x-view.x)*fit+offset;a.pos[1]=p.y-view.y;
        a.w=1/std::max(1e-8f,p.q);a.depth=p.inv_depth;
        if(p.inv_depth<=0)depth=false;
        a.clut=s.clut;a.page=s.tex?(s.page&511):32768;
        a.color[0]=s.raw&&s.tex?128:p.r;a.color[1]=s.raw&&s.tex?128:p.g;a.color[2]=s.raw&&s.tex?128:p.b;
        a.bounds[0]=u0;a.bounds[1]=v0;a.bounds[2]=std::max(u0,u1-(sprite?1:0));a.bounds[3]=std::max(v0,v1-(sprite?1:0));
        a.uv[0]=p.u-(sprite?.5f:0);a.uv[1]=p.v-(sprite?.5f:0);
        float x=a.pos[0]*width/view.w,y=a.pos[1]*height/view.h;x0=std::min(x0,x);x1=std::max(x1,x);y0=std::min(y0,y);y1=std::max(y1,y);
    }
    int l=std::clamp(int(std::floor(x0))-1,0,width),r=std::clamp(int(std::ceil(x1))+1,0,width);
    int t=std::clamp(int(std::floor(y0))-1,0,height),b=std::clamp(int(std::ceil(y1))+1,0,height);
    l=std::max(l,int(std::floor(((s.l-view.x)*fit+offset)*width/view.w)));r=std::min(r,int(std::ceil(((s.r+1-view.x)*fit+offset)*width/view.w)));
    t=std::max(t,(s.t-view.y)*height/view.h);b=std::min(b,((s.b+1-view.y)*height+view.h-1)/view.h);
    if(r<=l||b<=t)return true;
    bool cutout=hud_inset.address && (command&0x1ffffc)==hud_inset.address;
#ifdef __SWITCH__
    // Like the GXM gauge, draw four disjoint tiles around the gear digit.
    // Every tile clamps its own filter footprint at the adjoining edge.
    if(cutout&&sprite&&count==4){
        const auto& a=hud_inset;
        const auto& p=points[0];
        const auto& q=points[3];
        if(p.u>=a.r||p.v>=a.b||q.u<=a.l||q.v<=a.t)cutout=false;
        else if(p.u<a.l&&p.v<a.t&&q.u>a.r&&q.v>a.b&&q.x-p.x==q.u-p.u&&q.y-p.y==q.v-p.v){
            auto region=[&](float x,float y,float right,float bottom){
                Vertex part[4];
                for(int i=0;i<4;++i){
                    part[i]=points[i];
                    part[i].u=(i&1)?right:x; part[i].v=(i&2)?bottom:y;
                    part[i].x=p.x+(part[i].u-p.u);part[i].y=p.y+(part[i].v-p.v);
                }
                return graphics_draw(part,4,s,command,true);
            };
            return region(p.u,p.v,q.u,a.t)&&region(p.u,a.b,q.u,q.v)&&
                   region(p.u,a.t,a.l,a.b)&&region(a.r,a.t,q.u,a.b);
        }
    }
    // Background panels, glow triangles and the countdown's line segments
    // share the coverage shader with the HUD. Keep texture windows, insets,
    // mask tests, depth and mixed subtractive textures on the full path.
    const unsigned op=s.semi?1+((s.page>>5)&3):0;
    const bool line=count==2;
    const bool fast=!depth&&(!line||!s.tex)&&!s.set&&!s.check&&!s.fade&&!cutout&&
                    !(s.um|s.vm|s.uo|s.vo)&&!(s.tex&&op==3);
    if(!rt->wide||hud)++ui_draws;
    const bool preview=!rt->wide&&Display_MenuModelFrame&&s.tex&&count==3;
    if(preview)model_drawn=true;
    if(batch.menu&&!fast)flush_batch();
    if(fast){
        if(!batch.menu)flush_batch();
        // The upper bits of a UI vertex's mode select its sampler. Keep
        // preview materials independent of fonts and HUD, even in one batch.
        const bool nearest=preview?!nfs4::graphics::display.linear_3d:
            (!rt->wide||hud)&&!nfs4::graphics::display.smooth_ui;
        const float mode=float(op+(nearest?16:point?8:0));
        for(int i=0;i<count;++i)v[i].depth=mode;
    }
#else
    constexpr bool fast=false;
#endif
    bool opaque=fast||(!s.semi&&!s.check&&(!s.tex || (!s.um&&!s.vm&&!s.fade &&
        !cutout && opaque_page_region(s.page,s.clut,int(u0),int(v0),int(std::ceil(u1)),int(std::ceil(v1))))));
    const bool car=depth&&points[0].owner&&std::all_of(points,points+count,[&](const auto& p){return p.owner==points[0].owner;});
    const bool decal=depth&&std::all_of(points,points+count,[](const auto& p){return p.decal;});
#ifdef __SWITCH__
    const bool textured_effect=s.tex&&s.semi&&count>=3&&!s.set&&!s.check&&!s.fade&&!cutout&&!(s.um|s.vm|s.uo|s.vo);
    // Keep mixed subtractive paint in two passes per original primitive.
    // All other billboards and tyre strips preserve order within one draw.
    const unsigned effect=depth&&textured_effect&&(op!=3||frontend::subtract_only(s.page,s.clut))?op:0;
    if(effect)++scene_times.effects;
    if(batch.effect!=effect||(effect&&(batch.effect_car!=car||batch.effect_decal!=decal)))flush_batch();
#else
    constexpr unsigned effect=0;
#endif
    if(effect || (opaque && !car && !decal && (count>=3||fast) && !s.fade && !s.um && !s.vm && !s.uo && !s.vo &&
       !cutout)){
        const Rect clip=batch_clip(*rt,s,fit,offset);
        if((!fast&&batch.point!=point)||batch.depth!=depth||batch.style.set!=s.set||batch.clip.x!=clip.x||batch.clip.y!=clip.y||
            batch.clip.w!=clip.w||batch.clip.h!=clip.h||batch.vertices.size()>8192)flush_batch();
        if(batch.vertices.empty()){batch.target=rt;batch.clip=clip;batch.depth=depth;batch.point=point;batch.style=s;}
#ifdef __SWITCH__
        batch.effect=effect;batch.effect_car=car;batch.effect_decal=decal;
        if(fast)batch.menu_mode(op==3,line);
#endif
        batch.vertices.insert(batch.vertices.end(),v,v+std::min(count,3));
        if(count==4){batch.vertices.push_back(v[2]);batch.vertices.push_back(v[1]);batch.vertices.push_back(v[3]);}
        return true;
    }
    flush_batch();
    glBindFramebuffer(GL_FRAMEBUFFER,rt->fbo);
#ifdef __SWITCH__
    if(textured_effect){
        ++scene_times.effects;
        ++scene_times.runs;
        if(!depth)for(int i=0;i<count;++i)v[i].depth=0;
        scene_mask(false,car,decal);
        frontend::draw_effect(v,count,{l,t,r-l,b-t},view,op,depth);
        return true;
    }
#endif
    if(!opaque){
#ifdef __SWITCH__
        reserve_blend_destination();
        ++dest_copies;
#endif
        bind(1,destination);glCopyTexSubImage2D(GL_TEXTURE_2D,0,l,t,l,t,r-l,b-t);
    }
    const Cutout inset=hud_inset.address && (command&0x1ffffc)==hud_inset.address?hud_inset:Cutout{};
    submit(v,count,count==2?GL_LINES:GL_TRIANGLE_STRIP,{l,t,r-l,b-t},s,view,depth,inset,car,decal,point);
    return true;

}
#ifdef __SWITCH__
static Target* shown=nullptr;
// The game checks 25 white-marker samples from the last displayed page.
// The native scene only exists in the FBO, not in the CPU texture cache.
// Sample one compact rectangle in the original (pre-present flip) orientation.
void graphics_sun_probe(Memory& m,u32 dest,u32 mark){
    std::array<u16,25> samples{};
    if(shown&&shown->valid&&shown->wide&&!shown->changed){
        const auto& r=shown->view;
        const int x0=int16_t(m.ReadU16(mark+8))-2,y0=int16_t(m.ReadU16(mark+10))-2;
        const int x1=std::max(x0,0),x2=std::min(x0+4,r.w-1);
        const int y1=std::max(y0,0),y2=std::min(y0+4,r.h-1);
        if(x1<=x2&&y1<=y2){
            auto sx=[&](int x){return (2*x+1)*width/(2*r.w);};
            auto sy=[&](int y){return (2*y+1)*height/(2*r.h);};
            const int left=sx(x1),top=sy(y1),cols=sx(x2)-left+1,rows=sy(y2)-top+1;
            // The two native guest layouts are 320x240 and 512x240.
            std::array<u32,20*15> texels{};
            if(cols*rows<=int(texels.size())){
                glBindFramebuffer(GL_FRAMEBUFFER,shown->fbo);
                glReadPixels(left,top,cols,rows,GL_RGBA,GL_UNSIGNED_BYTE,texels.data());
                glBindFramebuffer(GL_FRAMEBUFFER,0);
                for(int y=y1;y<=y2;++y)for(int x=x1;x<=x2;++x){
                    const auto rgb=texels[(sy(y)-top)*cols+sx(x)-left];
                    samples[(y-y0)*5+x-x0]=((rgb>>3)&31)|((rgb>>6)&992)|((rgb>>9)&31744);
                }
            }
        }
    }
    for(unsigned i=0;i<samples.size();++i)m.WriteU16(dest+2*i,samples[i]);
}
#endif
#ifdef __SWITCH__
void switch_record_effects(double ms){scene_times.effect_ms+=ms;}
void graphics_finish_camera_draws(){
    // PutDispEnv shows the previous page before the views for this scene
    // are drawn. Submit the new page now, before the simulation goes idle.
    if(active&&!pause_scene){
        const auto start=SceneTimes::Clock::now();
        flush_batch();
        race_scale.finish();
        race_scale.awaiting_camera=false;
        glFlush();
        const auto end=SceneTimes::Clock::now();
        scene_times.flush+=SceneTimes::ms(start,end);
        // The first PutDispEnv still points at the loading page. The
        // opening camera is complete here, including its HUD. Submit it
        // before running the next simulation step, then let PutDispEnv
        // catch up without queuing the old page or a second copy.
        if(first_race_view&&first_camera_submitted&&Display_RaceActive&&!rgb24&&
           race_target&&race_target->scene==scene_number&&race_target->valid&&
           race_target->wide&&race_target->changed){
            first_page_ready=end;
            const auto saved=display;
            display=race_target->view;
            graphics_present();
            display=saved;
            if(!first_race_view)opening_page=race_target;
        }
    }
}
#endif
bool graphics_present(u32 *capture){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    if(!active)return false;
    flush_batch();
#ifdef __SWITCH__
    if(race_scale.page&&race_scale.page->view.x==display.x&&race_scale.page->view.y==display.y)
        race_scale.finish();
    // Movie frames are uploaded directly from their packed RGB rows.
    if(!rgb24)upload();
#else
    upload();
#endif
    Target *rt=nullptr;
    for(auto& t:targets)if(!rgb24&&t.valid&&t.view.x==display.x&&t.view.y==display.y&&t.view.w==display.w&&t.view.h==display.h)rt=&t;
#ifdef __SWITCH__
    // VSync and PutDispEnv can both request the same race surface. Only
    // suppress a repeated page with no intervening writes, including HUD.
    // On entry PutDispEnv points at the old loading page, before the
    // first camera has even run. Keep the last complete image on screen
    // instead of queuing a second fullscreen copy of it ahead of the race.
    // A fade can tag the old page with the new scene number and wide
    // flag. Only the camera submission confirms there is a 3D view.
    if(first_race_view&&Display_RaceActive&&!rgb24&&!capture&&
       !first_camera_submitted)return true;
    if(opening_page&&Display_RaceActive&&!rgb24&&!capture){
        if(rt!=opening_page&&scene_number-previous_view<=1&&
           (!rt||!rt->wide||rt->scene!=previous_view+1))return true;
        opening_page=nullptr;
    }
    if(Display_RaceActive&&rt&&rt==shown&&!rt->changed&&!capture)return true;
    // The first command on the window can sleep until the next refresh.
    // Retire the offscreen page before entering that wait if at least a quarter of
    // a refresh remains. Never drain an opening, late or incomplete page.
    if(Display_RaceActive&&rt&&rt->wide&&rt->changed&&!pause_scene&&!capture&&
       !first_race_view&&stats.mode==FrameStats::Race&&stats.epoch==switch_display_epoch()&&
       SceneTimes::ms(stats.last,SceneTimes::Clock::now())<750.0/60)
        glFinish();
    const auto resolve_start=SceneTimes::Clock::now();
#endif
    glBindFramebuffer(GL_FRAMEBUFFER,0);glDisable(GL_DEPTH_TEST);glDisable(GL_SCISSOR_TEST);
#ifdef __SWITCH__
    const int wide=nfs4::graphics::display.use_full_width(rt&&rt->wide,rgb24)?width:(height*4+1)/3;
    // A full-width opaque race copy replaces every pixel. Keep the clear
    // for borders, movies, captures and the front end.
    if(!Display_RaceActive||!rt||!rt->wide||wide!=width||capture||pause_scene){
        glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    }
#else
    glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    const int wide=rt&&rt->wide?width:(height*4+1)/3;
#endif
    glViewport((width-wide)/2,0,wide,height);
    if(rt)blit(rt->color,{0,0,width,height},width,height,true,false,rt->wide&&!rt->aa_resolved);
    else blit(vram_tex,display,1024,512,true,rgb24);
    if(capture){
        glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,capture);
        for(int y=0;y<height/2;++y)std::swap_ranges(capture+y*width,capture+(y+1)*width,capture+(height-1-y)*width);
    }
#ifdef __SWITCH__
    const auto before_swap=std::chrono::steady_clock::now();
#endif
    check_egl(eglSwapBuffers(device,surface),"eglSwapBuffers");
#if defined(__SWITCH__)
    const auto after_swap=std::chrono::steady_clock::now();
    if(first_race_view&&first_camera_submitted&&Display_RaceActive&&rt&&rt->wide&&rt->scene){
        first_race_view=false;
        if(first_page_ready!=SceneTimes::Clock::time_point{})
            log_line("Switch first page ready %.2f to resolve %.2f waits %.2f ms",
                     SceneTimes::ms(first_view_start,first_page_ready),
                     SceneTimes::ms(first_page_ready,resolve_start),display_wait_ms);
        log_line("Switch first frame setup %.2f submit %.2f flush %.2f resolve %.2f swap %.2f ms",
                 scene_times.prepare,scene_times.submit,scene_times.flush,
                 SceneTimes::ms(resolve_start,before_swap),SceneTimes::ms(before_swap,after_swap));
        log_line("Switch first race view %u begin through swap %.2f ms",rt->scene,
                 SceneTimes::ms(first_view_start,after_swap));
    }
    if(race_swaps==1&&Display_RaceActive)
        log_line("Switch second race view gap %.2f ms",SceneTimes::ms(stats.last,after_swap));
    if(Display_RaceActive&&rt&&rt->scene%120==0&&scene_times.effects>=100)
        log_line("Switch effects scene %u primitives %u runs %u prepare %.2f ms",rt->scene,scene_times.effects,scene_times.runs,scene_times.effect_ms);
    if(Display_RaceActive&&stats.mode==FrameStats::Race&&stats.epoch==switch_display_epoch()){
        const auto gap=SceneTimes::ms(stats.last,after_swap);
        static unsigned traces=0;
        if(gap>1000.0/60+1&&traces<80){
            ++traces;
            log_line("Slow scene %u gap %.2f views %u prep %.2f submit %.2f flush %.2f resolve %.2f swap %.2f wait %.2f ms, uploads %u %.2f ms, effects %u runs %u %.2f ms",
                     rt?rt->scene:0,gap,scene_times.views,scene_times.prepare,scene_times.submit,
                     scene_times.flush,SceneTimes::ms(resolve_start,before_swap),
                     SceneTimes::ms(before_swap,after_swap),display_wait_ms,scene_times.uploads,scene_times.upload,
                     scene_times.effects,scene_times.runs,scene_times.effect_ms);
        }
    }
    scene_times={};
    static bool first_swap=true;
    if(first_swap){
        first_swap=false;
        EGLint w=0,h=0;
        if(eglQuerySurface(device,surface,EGL_WIDTH,&w)&&eglQuerySurface(device,surface,EGL_HEIGHT,&h))
            log_line("First swap complete, EGL reports %d x %d",int(w),int(h));
        else log_line("First swap complete, EGL query error %08x",unsigned(eglGetError()));
    }
    static bool first_model=true;
    if(model_drawn&&first_model){
        first_model=false;
        switch_checkpoint("First detailed menu model presented, GL status %04x",unsigned(glGetError()));
    }
    stats.present(rgb24?FrameStats::Movie:Display_RaceActive?FrameStats::Race:
                  model_drawn?FrameStats::Preview:FrameStats::Menu,
                  switch_display_epoch(),before_swap,after_swap,display_wait_ms,rt?rt->scene:0,resolve_start);
    display_wait_ms=0;
    model_drawn=false;
    shown=rt;
    if(rt)rt->changed=false;
    if(Display_RaceActive){
        ++race_swaps;
        if(!rt||!rt->wide||rt->scene!=previous_view+1)++sequence_errors;
        if(rt)previous_view=rt->scene;
    }
#endif
    if(Display_RaceActive){
        ++presents;
        if(rt&&rt->wide&&rt->scene!=last_displayed){last_displayed=rt->scene;++displayed_scenes;}
        using namespace std::chrono;
        static auto start=steady_clock::now();auto now=steady_clock::now();
        double sec=duration<double>(now-start).count();
        if(sec>=5){
            log_line("Race %.2fs: %u presents, %u scene starts, %u distinct native scenes, %u GPU / %u guest primitives",sec,presents,scene_updates,displayed_scenes,scene_draws,guest_draws);
#ifdef __SWITCH__
            if(frontend::cached_triangles){
                log_line("Expanded effect triangles %u uploads %u",frontend::cached_triangles,frontend::decoded);
                frontend::cached_triangles=frontend::decoded=0;
            }
#endif
            start=now;presents=scene_updates=scene_draws=guest_draws=displayed_scenes=0;
        }
    }
    return true;
}
#ifdef __SWITCH__
void switch_report_frames(){
    stats.finish();
    if(race_swaps)
        log_line("Switch race swaps %u last view %u sequence errors %u",
                 race_swaps,previous_view,sequence_errors);
}
#endif
}
