// Native Vita display and textured geometry using SDL's statically linked GXM backend.
#if defined(__vita__) || defined(NFS4_GXM_REFERENCE)
#define SDL_MAIN_HANDLED
#include <SDL.h>
#ifdef __vita__
#include <psp2/display.h>
#include <psp2/power.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include <psp2/gxm.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <chrono>
#endif
#include "renderer.hpp"
#include "ground_effects.hpp"
#include "portable_atlas.hpp"
#include "../shared/graphics/display_options.hpp"
#include "../shared/graphics/preview_material.hpp"
#include "../shared/graphics/command_rules.hpp"
#include "frontend_profile.hpp"
#include "feedback.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include "direct_commands.hpp"
#endif
#include "atlas_layout.hpp"
#include "menu_changes.hpp"
#include "platform.hpp"
#include "race_latency.hpp"
#include <new>
#include "raster.hpp"
#include "texture_decode.hpp"
#include "road_mesh.hpp"
#include <deque>
#include "hud.hpp"
#include "menu.hpp"
#include "phase.hpp"
#include "race_scene.hpp"
#include "gxm/mesh.hpp"
#ifdef NFS4_DIRECT_GXM
#include "gxm/wheel_clip.hpp"
#include "gxm/daylight.hpp"
#include "opaque_pages.hpp"
#include "race_scene_render.hpp"
#endif
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <vector>
#include <unordered_map>
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include "gxm/frame_probe.hpp"
#endif
namespace nfs4vita {
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM) && defined(NFS4_DIRECT_DRAWS)
void finish_race_camera(bool complete);
#endif
namespace {
using mesh::Sampling;
const auto& prefs=nfs4::graphics::display;
Sampling scene_filter(bool glint=false){
    if(!prefs.linear_3d)return Sampling::Point;
    return glint?Sampling::Glint:Sampling::Default;
}
constexpr int W=960,H=544,menu_width=H*4/3,atlas_size=AtlasLayout::size;
SDL_Texture* shared_atlas=nullptr;
float atlas_uv=1.f/atlas_size;
struct Rect{int x,y,w,h;};
struct Target{
    Rect rect{},guest_clip{},native_clip{};
    SDL_Texture *image=nullptr;
    int width=W;
    bool aa_failed=false;
    unsigned stamp=0,scene=0;
    int layout=-10,clear_colour=-1;
    float xscale=1,yscale=1;
    bool valid=false,wide=false,dirty=false,fresh_depth=true;
};
SDL_Window *window=nullptr;
SDL_Renderer *gpu=nullptr;
SDL_Texture *guest=nullptr,*bound=nullptr;
Rect display{0,0,320,240},last_clip{};
Target targets[2];
bool mesh_available=false;
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
Target opening;
bool prime_display=true,pause_saved=false;
#endif
#ifdef NFS4_DIRECT_DRAWS
struct { Target* target; unsigned stamp; Rect clip; } recent_target{};
#endif
bool video24=false,have_clip=false;
unsigned stamp=0,scene=0,rendered=0,submitted=0,guest_count=0,presented=0,last_scene=0;
uint64_t interval=0;
#ifdef __vita__
struct RaceTimings {
    std::array<unsigned,300> gaps{};
    uint64_t last=0,work_start[3]{};
    unsigned previous_vblank=0, missed=0, same_refresh=0, count=0;
    void observe(uint64_t now,unsigned vblank) {
        if(!last)race_work_snapshot(now,work_start);
        if(last){
            gaps[count++]=unsigned(now-last);
            unsigned elapsed=vblank-previous_vblank;
            if(elapsed>1)missed+=elapsed-1;
            if(!elapsed)++same_refresh;
        }
        last=now;previous_vblank=vblank;
        if(count!=gaps.size())return;
        uint64_t total=0;for(auto gap:gaps)total+=gap;
        std::sort(gaps.begin(),gaps.end());
        uint64_t work[3];race_work_snapshot(now,work);
        double ms[3];
        for(unsigned i=0;i<3;++i){
            ms[i]=(work[i]-work_start[i])/(1000.*gaps.size());work_start[i]=work[i];
        }
        log_line("Mean wall ms/scene: world list %.2f, car list %.2f, command list %.2f, other %.2f",
                 ms[0],ms[1],ms[2],total/(1000.*gaps.size())-ms[0]-ms[1]-ms[2]);
        log_line("Driving 300 frame intervals %.3f s %.2f fps, median/p95/p99/max %.2f/%.2f/%.2f/%.2f ms, skipped vblanks %u, same vblank %u",
                 total/1e6,300e6/total,gaps[149]/1000.,gaps[284]/1000.,gaps[296]/1000.,gaps.back()/1000.,missed,same_refresh);
#ifdef NFS4_DIRECT_DRAWS
        race_latency::report();
        if(game_disc&&full_race_test())game_disc->report_streaming();
#endif
        count=missed=same_refresh=0;
    }
} race_timings;
// Include the intro, finish, result frames and the partial final window.
// Readback is deferred until after the last measured present.
struct CompleteRaceTiming {
    uint64_t first=0,last=0;
    unsigned start_scene=0,previous=0,count=0,skipped=0,repeated=0,peak=0;
    bool sealed=false;
    void observe(uint64_t time,unsigned tick,unsigned id){
        if(sealed)return;
        if(!first){first=time;start_scene=id;}
        else{
            ++count;
            const auto elapsed=tick-previous;
            skipped+=elapsed?elapsed-1:0;
            repeated+=elapsed==0;
            peak=std::max(peak,unsigned(time-last));
        }
        last=time;previous=tick;
        if(full_race_results()>=60&&count){
            sealed=true;
            log_line("Full race display scenes %u-%u intervals %u us %llu peak %u skipped %u same %u",
                     start_scene,id,count,(unsigned long long)(time-first),peak,skipped,repeated);
        }
    }
} complete_race;
#endif
void check(bool ok,const char *what){if(!ok){log_line("%s: %.170s",what,SDL_GetError());unavailable(what);}}
bool intersects(Rect a,Rect b){return a.x<b.x+b.w&&b.x<a.x+a.w&&a.y<b.y+b.h&&b.y<a.y+a.h;}
using nfs4::graphics::CommandRules;
bool same(Rect a,Rect b){return CommandRules::SameClip(a.x,a.y,a.w,a.h,b.x,b.y,b.w,b.h);}
bool camera_start=false;
bool submit_geometry(bool keep_mesh_open=false,bool transient_depth=false);
void target(SDL_Texture *img){
    if(img!=bound){ScopedPhase timing(Phase::Target);submit_geometry();check(SDL_SetRenderTarget(gpu,img)==0,"GXM render target");bound=img;have_clip=false;SDL_RenderSetClipRect(gpu,nullptr);}
}
void clip(Rect r){
    if(have_clip&&same(last_clip,r))return;
    SDL_Rect c{r.x,r.y,r.w,r.h};SDL_RenderSetClipRect(gpu,(r.x==0&&r.y==0&&r.w==W&&r.h==H)?nullptr:&c);last_clip=r;have_clip=true;
}
u32 rgb(u16 p){
    auto expand=[](int n){return (n<<3)|(n>>2);};
    return expand(p&31)|(expand((p>>5)&31)<<8)|(expand((p>>10)&31)<<16)|0xff000000u;
}
std::vector<u32> pixels;
SDL_Texture *make(int w,int h,int kind){
    auto *tex=SDL_CreateTexture(gpu,SDL_PIXELFORMAT_ABGR8888,kind,w,h);
    check(tex!=nullptr,"GXM texture allocation");SDL_SetTextureScaleMode(tex,SDL_ScaleModeLinear);
    return tex;
}
#ifdef NFS4_DIRECT_DRAWS
// UI textures live outside the evictable guest-page cache. The original
// order list still chooses the viewport, per-player anchor and draw order.
struct UiSheet { SDL_Texture* image=nullptr; unsigned revision=0; };
UiSheet ui_sheets[2];
template<unsigned Id>
SDL_Texture* ui_texture(){
    auto& sheet=ui_sheets[Id-1];
    bool ready=direct::ui::atlas_pixels(Id,sheet.revision,[](const unsigned char* pixels,int size){
        auto& texture=ui_sheets[Id-1].image;
        submit_geometry();
        check(SDL_RenderFlush(gpu)==0,"UI upload synchronization");
        if(!texture)texture=make(size,size,SDL_TEXTUREACCESS_STATIC);
        check(SDL_UpdateTexture(texture,nullptr,pixels,size*4)==0,"UI texture upload");
    });
    if(!ready)unavailable("UI texture",Id);
    return sheet.image;
}
#endif
// Direct draws use clip coordinates. The GXM viewport follows the physical
// target, while the HUD, projection and scissors keep their 960x544 units.
void ensure_surface(Target& t,bool race){
    bool supersample=false;
#if defined(__vita__) && defined(NFS4_DIRECT_GXM)
    supersample=race&&mesh_available&&nfs4::graphics::display.aa!=0;
#endif
    if(!supersample)t.aa_failed=false;
    const int width=supersample&&!t.aa_failed?2*W:W;
    if(t.image&&t.width==width)return;
    if(t.image){
        target(nullptr);
        SDL_RenderFlush(gpu);
#if defined(__vita__) && defined(NFS4_DIRECT_GXM)
        if(mesh_available)mesh::finish_sampling();
#endif
        SDL_DestroyTexture(t.image);
        t.image=nullptr;
        t.valid=false;
        t.layout=-10;
    }
    t.width=width;
    if(width!=W){
        t.image=SDL_CreateTexture(gpu,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_TARGET,width,H);
        if(t.image)SDL_SetTextureScaleMode(t.image,SDL_ScaleModeLinear);
        else{
            log_line("SSAA unavailable, using native size: %s",SDL_GetError());
            t.width=W;
            t.aa_failed=true;
        }
    }
    if(!t.image)t.image=make(W,H,SDL_TEXTUREACCESS_TARGET);
}
void guest_blit(Rect r,bool movie,SDL_Rect dst){
    ScopedPhase timing(Phase::GuestImage);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    front_profile::Timer timer(front_profile::blit_us);
#endif
    static int oldw=0,oldh=0;
    if(!guest||oldw!=r.w||oldh!=r.h){
        if(guest)SDL_DestroyTexture(guest);
        guest=make(r.w,r.h,SDL_TEXTUREACCESS_STREAMING);oldw=r.w;oldh=r.h;
    }
    void* address=nullptr;
    int pitch=0;
    check(SDL_LockTexture(guest,nullptr,&address,&pitch)==0,"GXM display upload");
    for(int j=0;j<r.h;++j){auto *row=vram[(r.y+j)&511];
        auto* out=reinterpret_cast<u32*>(static_cast<u8*>(address)+j*pitch);
        int i=0;
#ifdef __ARM_NEON
        // The movie pages are packed RGB24. Expand to ABGR8888 in the
        // streaming texture, leaving wraparound and tails to the scalar path.
        if(movie && r.x>=0 && r.x*2+r.w*3<=2048){
            const auto* src=reinterpret_cast<const u8*>(row)+r.x*2;
            for(;i+16<=r.w;i+=16){
                const auto rgb=vld3q_u8(src+3*i);
                uint8x16x4_t rgba;
                for(int k=0;k<3;++k)rgba.val[k]=rgb.val[k];
                rgba.val[3]=vdupq_n_u8(255);
                vst4q_u8(reinterpret_cast<u8*>(out+i),rgba);
            }
        }
#endif
        for(;i<r.w;++i){
            u32 p;
            if(!movie)p=rgb(row[(r.x+i)&1023]);
            else{
                auto byte=[&](int a){return (row[(a>>1)&1023]>>(8*(a&1)))&255u;};
                int a=r.x*2+i*3;p=byte(a)|(byte(a+1)<<8)|(byte(a+2)<<16)|0xff000000u;
            }
            out[i]=p;
        }
    }
    SDL_UnlockTexture(guest);
    SDL_SetTextureScaleMode(guest,(movie?prefs.smooth_movies:prefs.smooth_ui)?SDL_ScaleModeLinear:SDL_ScaleModeNearest);
    SDL_SetTextureBlendMode(guest,SDL_BLENDMODE_NONE);SDL_RenderCopy(gpu,guest,nullptr,&dst);
}
struct Key{unsigned page,clut;int l,t,r,b,um,vm,uo,vo,pass,blend;u32 left=0,right=0;};
bool operator==(const Key& a,const Key& b){
    return a.page==b.page&&a.clut==b.clut&&a.l==b.l&&a.t==b.t&&a.r==b.r&&a.b==b.b&&a.um==b.um&&a.vm==b.vm&&a.uo==b.uo&&a.vo==b.vo&&a.pass==b.pass&&a.blend==b.blend&&a.left==b.left&&a.right==b.right;
}
struct Material {
    SDL_Texture *texture=nullptr;
    SDL_Rect region{};
    bool opaque=false;
    unsigned page=0;
    bool visible=true;
};
struct Image { Material material; bool stale=false,has_signature=false; uint64_t signature=0; unsigned cover_epoch=0; Rect texels{},palette{}; };
struct KeyHash {
    size_t operator()(const Key& k) const {
        uint32_t h=(k.page|(k.clut<<9))^k.left^(k.right*31u);
        for(int x:{k.l,k.r,k.t,k.b,k.um,k.vm,k.uo,k.vo,k.pass,k.blend})h=(h^uint32_t(x))*16777619u;
        return h;
    }
};
// Queue draw calls until the next render-target switch. Newly assigned atlas regions
// can then be uploaded without flushing earlier triangles from this same draw list.
struct PixelBounds {
    float left,top,right,bottom;
    void include(const PixelBounds& other){
        left=std::min(left,other.left);top=std::min(top,other.top);
        right=std::max(right,other.right);bottom=std::max(bottom,other.bottom);
    }
    bool overlaps(const PixelBounds& other) const{
        return !(right<other.left||other.right<left||bottom<other.top||other.bottom<top);
    }
};
struct Batch {
    SDL_Texture *texture;
    SDL_BlendMode mode;
    Rect scissor;
    size_t first,count;
    bool mesh=false,depth=false,write_depth=false;
    unsigned owner=0;
    bool decal=false,cutout=false;
    PixelBounds bounds{};
    unsigned page=0;
    const float *road_basis=nullptr;
    bool compact_quads=false;
    Sampling sampling=Sampling::Default;
    bool modulated=false;
};
#ifdef NFS4_DIRECT_GXM
SDL_Texture* solid_white=nullptr;
float white_uv=.5f;
std::vector<u32> scene_owners;
unsigned stencil_id(u32 owner){
    if(!owner)return 0;
    auto it=std::find(scene_owners.begin(),scene_owners.end(),owner);
    if(it!=scene_owners.end())return 1+unsigned(it-scene_owners.begin());
    if(scene_owners.size()==254)return 0; // 255 is reserved for resident cars.
    scene_owners.push_back(owner);return unsigned(scene_owners.size());
}
std::vector<mesh::Vertex> mesh_vertices;
using RoadUniform=std::array<float,16>;
std::deque<RoadUniform> road_uniforms;
unsigned road_draws=0,direct_road_draws=0,road_indices=0,road_vertices=0;
const float* road_uniform(const RoadProjection& basis,float ax,float bx,float ay,float by){
    const RoadUniform matrix={ax*basis.projection,0,0,0, 0,ay*basis.projection,0,0,
        ax*basis.center_x+bx,ay*basis.center_y+by,1,1, 0,0,-2.f/basis.scale,0};
    for(const auto& value:road_uniforms)if(value==matrix)return value.data();
    road_uniforms.push_back(matrix);
    return road_uniforms.back().data();
}
#endif
std::vector<Batch> batches;
std::vector<SDL_Vertex> vertices;
unsigned mesh_passes=0,mesh_calls=0,sdl_calls=0;
// A resident camera can continue directly into its effects and HUD. Every
// target/camera change and every SDL draw first drains submit_geometry().
bool camera_open=false;
bool compatible(const Batch& last,const Batch& batch){
    return last.sampling==batch.sampling&&last.modulated==batch.modulated&&last.texture==batch.texture&&last.mode==batch.mode&&
           last.mesh==batch.mesh&&last.write_depth==batch.write_depth&&last.cutout==batch.cutout&&last.road_basis==batch.road_basis&&
           CommandRules::SameScope(last.owner,batch.owner,last.depth,batch.depth,last.decal,batch.decal,same(last.scissor,batch.scissor));
}
void append_batch(const Batch& batch){
    if(!batches.empty()){
        auto& last=batches.back();
        if(last.page==batch.page&&last.compact_quads==batch.compact_quads&&compatible(last,batch)&&CommandRules::Fits(last.count,batch.count,32767)){
            last.bounds.include(batch.bounds);
            last.count+=batch.count;
            return;
        }
    }
    batches.push_back(batch);
}
#ifdef NFS4_DIRECT_GXM
struct MeshPacket {
    Vertex points[4];
    Batch state;
    Rect view,uv;
    SDL_Rect region;
    float fit,offset,xscale,yscale,texture_scale;
    unsigned n;
    bool textured,raw,sprite,local;
    u8 alpha;
    std::array<u8,4> grid;
    RoadBasis::Point camera[4];
};
constexpr unsigned quad_order[]={0,1,2,2,1,3};
struct PreparedBlock {
    std::vector<Batch> batches;
    std::vector<mesh::Vertex> vertices;
};
bool direct_preparation=true;
// The resident GXM transform shader also accepts screen pixels. Preserve
// cap widths and scissor tests in pixel units, then project in the vertex pass.
constexpr float pixel_basis[16]={2.f/W,0,0,0, 0,-2.f/H,0,0, 0,0,-2,0, -1,1,1,1};
// One atlas texel per physical pixel. A bilinear translation of the mask
// keeps the integrated colour and the centroid independent of pixel phase.
// Texel (0,0) still belongs to the flat material. The 3x3 star is centred
// on (4,3), and a single row at (1,6) gives a smooth one-pixel light ray.
constexpr std::array<u32,64> light_mask(){
    std::array<u32,64> mask{};
    for(auto& pixel:mask)pixel=0x00ffffffu;
    mask[0]=mask[6*8+1]=0xffffffffu;
    constexpr auto edge=u32((float(H)/240-1)*127.5f+.5f);
    for(unsigned y=2;y<=4;++y)for(unsigned x=3;x<=5;++x)
        mask[y*8+x]|=(y==3?255u:edge)<<24;
    return mask;
}
template<bool local>
void prepare_vertices(const MeshPacket& p,PreparedBlock& block,const Vertex* vertices_in){
    auto& output=direct_preparation?mesh_vertices:block.vertices;
    auto batch=p.state;
    batch.modulated=p.textured&&!p.raw;
    batch.first=output.size();
    mesh::Vertex v[4];
    PixelBounds bounds{float(W),float(H),0,0};
    unsigned outside=15;
    bool affine=false;
    if constexpr(local){
        // Light beams are expanded into quads below. Preserve both endpoint
        // depths for them. Ordinary HUD and rain lines have no inverse depth.
        batch.depth=p.n>=2;
        for(unsigned i=0;i<p.n;++i){
            affine|=vertices_in[i].q==1.f;
            batch.depth&=vertices_in[i].inv_depth>0;
        }
    }
    const bool pixels=local&&(p.n==2||affine);
    const auto shape=vertices_in[0].light;
    const bool star=shape==LightShape::Star&&p.n==4&&!p.textured;
    if(star)batch.mode=SDL_BLENDMODE_BLEND;
    for(unsigned i=0;i<p.n;++i){
        const auto& src=vertices_in[i];
        float sx=src.x,sy=src.y;
        if constexpr(local){sx+=p.uv.x;sy+=p.uv.y;}
        float x=((sx-p.view.x)*p.fit+p.offset)*p.xscale;
        float y=(sy-p.view.y)*p.yscale;
        if(star){
            x+=((i&1)?1.f:-1.f)*(2.f-.5f*p.fit*p.xscale);
            y+=((i&2)?1.f:-1.f)*(2.f-.5f*p.yscale);
        }
        if constexpr(local){
            const auto& r=batch.scissor;
            outside&=unsigned(x<r.x-2.f)|(unsigned(x>r.x+r.w+2.f)<<1)|
                     (unsigned(y<r.y-2.f)<<2)|(unsigned(y>r.y+r.h+2.f)<<3);
        }
        // Include line caps, clipping roundoff and fixed-point raster edges.
        // Treat non-finite positions as barriers to moving this draw.
        if(std::isfinite(x)&&std::isfinite(y))bounds.include({x-2,y-2,x+2,y+2});
        else bounds.include({-INFINITY,-INFINITY,INFINITY,INFINITY});
        auto channel=[&](float c){
            return u32(std::clamp(p.textured&&p.raw?255.f:c,0.f,255.f));
        };
        u32 rgba=channel(src.r)|(channel(src.g)<<8)|(channel(src.b)<<16)|(u32(p.alpha)<<24);
        float w=affine?1.f:1.f/std::max(1.e-8f,src.q);
        float u=white_uv,t=white_uv;
        if(star){
            u=((i&1)?13.f:5.f)*white_uv;
            t=((i&2)?11.f:3.f)*white_uv;
        }else if(p.textured){
            float offset=p.sprite?0.f:.5f;
            u=(p.region.x+1+std::clamp(src.u-p.uv.x+offset,0.f,float(p.uv.w)))*p.texture_scale;
            t=(p.region.y+1+std::clamp(src.v-p.uv.y+offset,0.f,float(p.uv.h)))*p.texture_scale;
        }
        if(batch.road_basis){
            const auto& point=p.camera[i];
            v[i]={point.x,point.y,point.z,float(p.grid[i]),u,t,rgba};
        }else if(pixels)v[i]={x,y,batch.depth?src.inv_depth:.5f,1,u,t,rgba};
        else if(p.n==2)v[i]={x,y,batch.depth?src.inv_depth:.5f,1,u,t,rgba};
        else v[i]={(2.f/W*x-1)*w,(1-2.f/H*y)*w,batch.depth?(1-2*src.inv_depth)*w:0.f,w,u,t,rgba};
    }
    if constexpr(local){if(outside)return;}
    if(p.n==2){
        const auto a=v[0],b=v[1];
        float dx=b.x-a.x,dy=b.y-a.y,length=std::sqrt(dx*dx+dy*dy);
        const bool ray=shape==LightShape::Ray&&!p.textured&&length>0;
        if(length>0){dx*=.5f/length;dy*=.5f/length;}else{dx=.5f;dy=0;}
        for(unsigned i=0;i<4;++i){
            const auto& end=(i&1)?b:a;
            float cap=(i&1)?1.f:-1.f,side=(i&2)?1.f:-1.f;
            if(ray)side*=2;
            const float x=end.x+cap*dx-side*dy,y=end.y+cap*dy+side*dx;
            const float u=ray?3*white_uv:end.u,t=ray?(13+side)*white_uv:end.v;
            if(pixels)v[i]={x,y,end.z,1,u,t,end.color};
            else v[i]={2.f/W*x-1,1-2.f/H*y,1-2*end.z,1,u,t,end.color};
        }
    }
    const auto scissor=batch.scissor;
    const int count=p.n==3?3:6;
    const bool interior=bounds.left>=scissor.x&&bounds.right<=scissor.x+scissor.w&&
                        bounds.top>=scissor.y&&bounds.bottom<=scissor.y+scissor.h;
    if(batch.road_basis||interior||(!scissor.x&&!scissor.y&&scissor.w==W&&scissor.h==H)){
        if(pixels)batch.road_basis=pixel_basis;
        batch.compact_quads=count==6;
        output.insert(output.end(),v,v+(batch.compact_quads?4:3));
        batch.count=count;
    }else{
        if(pixels)for(unsigned i=0;i<(p.n==3?3u:4u);++i){
            v[i].x=2.f/W*v[i].x-1;v[i].y=1-2.f/H*v[i].y;v[i].z=1-2*v[i].z;
        }
        const float bounds[]={2.f*scissor.x/W-1,2.f*(scissor.x+scissor.w)/W-1,
                              1-2.f*(scissor.y+scissor.h)/H,1-2.f*scissor.y/H};
        for(int i=0;i<count;i+=3){
            mesh::Vertex tri[]={v[quad_order[i]],v[quad_order[i+1]],v[quad_order[i+2]]};
            mesh::append_clipped(output,tri,bounds);
        }
        batch.count=output.size()-batch.first;
    }
    batch.bounds=bounds;
    if(batch.count){
        if(direct_preparation)append_batch(batch);
        else block.batches.push_back(batch);
    }
}
void prepare_mesh(const MeshPacket& p,PreparedBlock& block){
    if(p.local&&p.textured){
        // The packet owns these four points. Apply the same slope bias on
        // the geometry worker, before conversion to clip coordinates.
        Vertex adjusted[4];
        std::copy_n(p.points,4,adjusted);
        adjust_ground_depth(adjusted,4);
        prepare_vertices<false>(p,block,adjusted);
    }else if(p.local)prepare_vertices<true>(p,block,p.points);
    else prepare_vertices<false>(p,block,p.points);
}
void commit_mesh(PreparedBlock& block){
    if(block.batches.empty())return;
    const auto base=mesh_vertices.size();
    mesh_vertices.insert(mesh_vertices.end(),block.vertices.begin(),block.vertices.end());
    for(auto& batch:block.batches){
        batch.first+=base;
        append_batch(batch);
    }
    block.vertices.clear();
    block.batches.clear();
}
#include "gxm/packet_queue.hpp"
PacketQueue<MeshPacket,PreparedBlock,prepare_mesh,commit_mesh> preparation;
#ifdef __vita__
struct CpuSample {
    SceKernelSystemInfo system{};
    SceKernelThreadInfo main{}, workers[2]{}, draw_lists{};
    std::uint64_t timestamp=0,queue_wait=0;
    int system_rc=0,main_rc=0,worker_rc[2]{}, draw_lists_rc=-1;

    void read(){
        timestamp=sceKernelGetProcessTimeWide();
        system.size=sizeof(system);
        main.size=sizeof(main);
        system_rc=sceKernelGetSystemInfo(&system);
        main_rc=sceKernelGetThreadInfo(sceKernelGetThreadId(),&main);
        for(unsigned i=0;i<2;++i){
            workers[i].size=sizeof(workers[i]);
            const int id=preparation.thread_id(i);
            worker_rc[i]=id>=0?sceKernelGetThreadInfo(id,&workers[i]):-1;
        }
        const int draw_lists_id=draw_list_worker_id();
        draw_lists.size=sizeof(draw_lists);
        draw_lists_rc=draw_lists_id>=0?sceKernelGetThreadInfo(draw_lists_id,&draw_lists):-1;
        queue_wait=preparation.queue_wait_us();
    }
};
CpuSample cpu_baseline;
// Sample short bursts without logging from the critical path every frame.
// Thread run clocks follow migrations. Idle clocks cover *all* activity
// on a core and must be kept separate from the per-thread estimate.
struct CpuBursts {
    CpuSample previous{};
    unsigned peak[3]{},main_peak=0,valid=0,high[3]{},main_high=0;
    void observe(const CpuSample& sample){
        const auto span=sample.timestamp-previous.timestamp;
        if(span&&!sample.system_rc&&!previous.system_rc&&!sample.main_rc&&!previous.main_rc){
            const auto used=sample.main.runClocks-previous.main.runClocks;
            unsigned active[3]{};
            bool ok=used<=span+span/50;
            for(unsigned i=0;i<3;++i){
                const auto idle=sample.system.cpuInfo[i].idleClock-previous.system.cpuInfo[i].idleClock;
                if(idle>span+span/50)ok=false;
                active[i]=idle>=span?0:unsigned((span-idle)*1000/span);
            }
            if(ok){
                ++valid;
                const auto busy=std::min(1000u,unsigned(used*1000/span));
                main_peak=std::max(main_peak,busy);main_high+=busy>=990;
                for(unsigned i=0;i<3;++i){
                    peak[i]=std::max(peak[i],active[i]);high[i]+=active[i]>=990;
                }
            }
        }
        previous=sample;
    }
    void report(){
        log_line("CPU bursts 15 frames valid %u peak permille %u/%u/%u main %u near full %u/%u/%u main %u",
            valid,peak[0],peak[1],peak[2],main_peak,high[0],high[1],high[2],main_high);
        for(unsigned i=0;i<3;++i)peak[i]=high[i]=0;
        valid=main_peak=main_high=0;
    }
};
CpuBursts bursts;
unsigned cpu_frames=0;
bool pinned_geometry=false;
void measure_cpu(){
    if(!cpu_baseline.timestamp){
        preparation.begin_measurement();
        cpu_baseline.read();
        bursts.previous=cpu_baseline;
        if(pinned_geometry){
            for(unsigned i=0;i<2;++i)if(cpu_baseline.worker_rc[i]>=0)
                log_line("Geometry worker %u affinity request %08x",i+1,unsigned(preparation.affinity_result(i)));
        }
        return;
    }
    if(++cpu_frames%15)return;
    CpuSample now;
    now.read();
    bursts.observe(now);
    if(cpu_frames<300)return;
    const auto elapsed=now.timestamp-cpu_baseline.timestamp;
    if(now.system_rc>=0&&cpu_baseline.system_rc>=0&&elapsed){
        double loads[4];
        for(unsigned i=0;i<4;++i){
            const auto idle=now.system.cpuInfo[i].idleClock-cpu_baseline.system.cpuInfo[i].idleClock;
            loads[i]=idle<=elapsed+elapsed/100?std::max(0.,100.-100.*idle/elapsed):-1.;
        }
        log_line("CPU 300 frames %.3f s active mask %08x, busy core 0/1/2/3 %.1f/%.1f/%.1f/%.1f%%",
                 elapsed/1e6,unsigned(now.system.activeCpuMask),loads[0],loads[1],loads[2],loads[3]);
    }else log_line("CPU system statistics unavailable: %08x/%08x",unsigned(now.system_rc),unsigned(cpu_baseline.system_rc));
    if(now.main_rc>=0&&cpu_baseline.main_rc>=0)
        log_line("CPU 300 frames main %.2f ms/frame affinity %08x core %d, queue wait %.2f ms/frame",
                 (now.main.runClocks-cpu_baseline.main.runClocks)/300000.,unsigned(now.main.currentCpuAffinityMask),now.main.lastExecutedCpuId,
                 (now.queue_wait-cpu_baseline.queue_wait)/300000.);
    for(unsigned i=0;i<2;++i)if(now.worker_rc[i]>=0&&cpu_baseline.worker_rc[i]>=0){
        const auto& worker=now.workers[i];
        log_line("CPU 300 frames geometry %u %.2f ms/frame affinity %08x core %d",i+1,
                 (worker.runClocks-cpu_baseline.workers[i].runClocks)/300000.,unsigned(worker.currentCpuAffinityMask),worker.lastExecutedCpuId);
    }
    if(now.draw_lists_rc>=0&&cpu_baseline.draw_lists_rc>=0){
        const auto& worker=now.draw_lists;
        log_line("CPU 300 frames draw lists %.2f ms/frame affinity %08x core %d",
                 (worker.runClocks-cpu_baseline.draw_lists.runClocks)/300000.,
                 unsigned(worker.currentCpuAffinityMask),worker.lastExecutedCpuId);
    }
    bursts.report();
    cpu_baseline=now;
    cpu_frames=0;
}
bool profile_gpu=false;
unsigned gpu_probe_passes=0;
std::uint64_t gpu_probe_us=0;
#endif
// Preserve order at shared pixels. Batches may only pass draws whose
// guarded screen rectangles they do not touch.
struct DrawGroup {
    Batch state;
    unsigned first,last;
    bool needs_indices;
    mesh::IndexedDraw indexed{};
};
struct ResidentIndices {
    static constexpr unsigned capacity=128*1024;
    struct Entry { unsigned hash=0,count=0,offset=0,first_scene=0; };
    std::array<Entry,4096> entries{};
    std::vector<std::uint16_t> mirror;
    std::uint16_t* gpu_indices=nullptr;
    unsigned used=0;
    struct Counters { unsigned draws=0,reused=0,uploads=0,fallbacks=0; } counters;

    const std::uint16_t* find_or_upload(const std::uint16_t* data,unsigned count,unsigned current_scene){
        if(!gpu_indices){
            if(!mirror.empty())return nullptr;
            mirror.resize(capacity);
            gpu_indices=mesh::allocate_resident_indices(capacity);
            if(!gpu_indices)return nullptr;
        }
        const unsigned bytes=count*sizeof(*data);
        unsigned hash=2166136261u;
        for(unsigned i=0;i+1<count;i+=2){
            unsigned pair;
            std::memcpy(&pair,data+i,sizeof(pair));
            hash=(hash^pair)*16777619u;
        }
        if(count&1)hash=(hash^data[count-1])*16777619u;
        const unsigned slot=(hash^(hash>>16))&(entries.size()-1);
        for(unsigned probe=0;probe<16;++probe){
            auto& entry=entries[(slot+probe)&(entries.size()-1)];
            if(!entry.count){
                const unsigned length=(count+1)&~1u;
                if(length>capacity-used)return nullptr;
                entry={hash,count,used,current_scene};
                std::memcpy(mirror.data()+used,data,bytes);
                std::memcpy(gpu_indices+used,data,bytes);
                used+=length;
                ++counters.draws;++counters.uploads;
                return gpu_indices+entry.offset;
            }
            if(entry.hash==hash&&entry.count==count&&
               std::memcmp(mirror.data()+entry.offset,data,bytes)==0){
                ++counters.draws;
                counters.reused+=entry.first_scene!=current_scene;
                return gpu_indices+entry.offset;
            }
        }
        return nullptr;
    }
    void report(const char* geometry){
        log_line("Resident indices %s: %u draws, %u reused across scenes, %u uploads, %u fallbacks, %u bytes",
                 geometry,counters.draws,counters.reused,counters.uploads,counters.fallbacks,
                 unsigned(used*sizeof(std::uint16_t)));
        counters={};
    }
};
static ResidentIndices resident_road_indices,resident_car_indices;
static std::vector<std::uint16_t> group_indices;
static std::vector<DrawGroup> draw_groups;
static std::vector<unsigned> next_draw;
bool upload_grouped_stream(){
    auto* buffer=mesh::reserve_stream(unsigned(mesh_vertices.size()));
    if(!buffer)return false;
    draw_groups.clear();next_draw.resize(batches.size());
    for(unsigned i=0;i<batches.size();++i){
        const auto& batch=batches[i];
        unsigned dest=draw_groups.size();
        const bool layered=batch.owner||(batch.cutout&&batch.write_depth);
        const unsigned limit=dest>9?dest-9:0;
        for(unsigned k=dest;k>limit;){
            const auto& prior=draw_groups[--k].state;
            const bool overlaps=batch.bounds.overlaps(prior.bounds);
            if(compatible(prior,batch)&&CommandRules::Fits(prior.count,batch.count,32767)&&(!layered||!overlaps)){
                dest=k;break;
            }
            if(overlaps)break;
        }
        const bool road=batch.road_basis&&batch.road_basis!=pixel_basis;
        const bool needs_indices=batch.compact_quads||(road&&batch.count>3);
        if(dest==draw_groups.size())draw_groups.push_back({batch,i,i,needs_indices});
        else{
            auto& group=draw_groups[dest];
            next_draw[group.last]=i;group.last=i;
            group.state.count+=batch.count;group.state.bounds.include(batch.bounds);
            group.needs_indices|=needs_indices||road;
        }
    }
    const bool use_resident=Display_RaceActive&&race_test_resident_indices();
    unsigned index_count=0;
    for(auto& group:draw_groups){
        group.indexed.local=use_resident&&group.state.road_basis!=pixel_basis&&(group.state.road_basis||group.state.owner);
        if(group.indexed.local)group.needs_indices=true;
        else if(group.needs_indices)index_count+=(unsigned(group.state.count)+1)&~1u;
    }
    auto* indices=mesh::reserve_indices(index_count);
    if(index_count&&!indices)return false;
    struct Reuse {const mesh::Vertex* source=nullptr;unsigned group=0,index=0;};
    std::array<Reuse,81> road_cache{};
    std::array<Reuse,128> car_cache{};
    unsigned offset=0,index_offset=0,group_id=0;
    for(auto& group:draw_groups){
        ++group_id;
        group.state.first=offset;
        const bool indexed=group.needs_indices;
        const bool local=group.indexed.local;
        const bool car=local&&group.state.owner&&!group.state.road_basis;
        const unsigned index_base=local?offset:0;
        std::uint16_t* dst=nullptr;
        if(local){
            group_indices.resize(unsigned(group.state.count));
            dst=group_indices.data();
        }else if(indexed){
            dst=indices+index_offset;
            group.indexed.indices=dst;
        }
        for(unsigned i=group.first;;i=next_draw[i]){
            const auto& batch=batches[i];
            const auto* src=mesh_vertices.data()+batch.first;
            if(indexed&&batch.road_basis!=pixel_basis&&(batch.road_basis||car)){
                auto vertex_index=[&](const mesh::Vertex& v){
                    Reuse* entry;
                    if(car){
                        unsigned position[3];
                        std::memcpy(position,&v,sizeof(position));
                        unsigned key=position[0]*73856093u^position[1]*19349663u^position[2]*83492791u;
                        key^=key>>16;
                        entry=&car_cache[key&(car_cache.size()-1)];
                    }else entry=&road_cache[unsigned(v.w)];
                    auto& last=*entry;
                    // Compare all attributes to preserve UV seams and lighting.
                    if(last.group!=group_id||std::memcmp(last.source,&v,sizeof(v))!=0){
                        last={&v,group_id,offset};++group.indexed.vertices;buffer[offset++]=v;
                    }
                    return std::uint16_t(last.index-index_base);
                };
                if(batch.compact_quads){
                    for(unsigned j=0;j<batch.count;j+=6,src+=4){
                        std::uint16_t ids[4];
                        for(unsigned k=0;k<4;++k)ids[k]=vertex_index(src[k]);
                        for(unsigned k:quad_order)*dst++=ids[k];
                    }
                }else{
                    for(unsigned j=0;j<batch.count;++j)*dst++=vertex_index(src[j]);
                }
            }else{
                const unsigned n=batch.compact_quads?unsigned(batch.count)/6*4:unsigned(batch.count);
                if(indexed){
                    const unsigned base=offset-index_base;
                    if(batch.compact_quads){
                        for(unsigned j=0;j<n;j+=4)for(unsigned id:quad_order)
                            *dst++=std::uint16_t(base+j+id);
                    }else for(unsigned j=0;j<n;++j)*dst++=std::uint16_t(base+j);
                    group.indexed.vertices+=n;
                }
                std::memcpy(buffer+offset,src,n*sizeof(*buffer));offset+=n;
            }
            if(i==group.last)break;
        }
        if(indexed){
            const unsigned count=unsigned(group.state.count);
            if(local){
                auto& cache=car?resident_car_indices:resident_road_indices;
                group.indexed.indices=cache.find_or_upload(group_indices.data(),count,scene);
                if(!group.indexed.indices){
                    auto* temporary=mesh::reserve_indices(count);
                    if(!temporary)return false;
                    std::memcpy(temporary,group_indices.data(),count*sizeof(*temporary));
                    group.indexed.indices=temporary;
                    ++cache.counters.fallbacks;
                }
            }else index_offset+=(count+1)&~1u;
            if(group.state.road_basis){road_indices+=unsigned(group.state.count);road_vertices+=group.indexed.vertices;}
        }
    }
    return true;
}
#endif
bool submit_geometry(bool keep_mesh_open,bool transient_depth){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM) && defined(NFS4_DIRECT_DRAWS)
    // A target change, atlas retirement or other barrier during capture
    // needs the original order and a depth store for later effects.
    finish_race_camera(false);
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    front_profile::Timer front_timer(front_profile::submit_us);
#endif
    ScopedPhase timing(Phase::Submit);
#ifdef NFS4_DIRECT_GXM
    preparation.drain();
    // A colour-only background can share the race scene's depth clear.
    // Depth or stencil users need a separate scene, even on the same target.
    if(keep_mesh_open)for(const auto& batch:batches)
        if(batch.depth||batch.owner||!batch.mesh){keep_mesh_open=false;break;}
#endif
#ifdef NFS4_DIRECT_GXM
    transient_depth=transient_depth&&keep_mesh_open;
    bool direct=camera_open;
    camera_open=false;
    bool first_mesh=true;
    const bool one_stream=!mesh_vertices.empty()&&vertices.empty();
    Target *destination=nullptr;
    for(auto& t:targets)if(t.image==bound)destination=&t;
    const auto end_mesh=[](){
#ifdef __vita__
        const auto start=profile_gpu?sceKernelGetProcessTimeWide():0;
#endif
        mesh::end();
#ifdef __vita__
        if(profile_gpu){
            mesh::finish_sampling();
            gpu_probe_us+=sceKernelGetProcessTimeWide()-start;
            ++gpu_probe_passes;
        }
#endif
    };
#endif
    for(const auto& batch:batches){
#ifdef NFS4_DIRECT_GXM
        if(batch.mesh){
            if(!direct||first_mesh){
                first_mesh=false;
                if(!direct){
#ifdef __vita__
                    if(profile_gpu)mesh::finish_sampling();
#endif
                    check(destination&&mesh::begin(destination->fresh_depth,transient_depth),"GXM mesh scene");
                    ++mesh_passes;
                    destination->fresh_depth=false;direct=true;
                }
                if(one_stream&&upload_grouped_stream()){
                    for(const auto& group:draw_groups){
                        const auto& state=group.state;
                        check(mesh::draw_layers(state.texture,nullptr,unsigned(state.count),state.mode,state.depth,
                                     state.write_depth,state.owner,state.decal,state.cutout,int(state.first),state.road_basis,group.indexed,state.sampling,state.modulated),"GXM grouped draw");
                    }
                    mesh_calls+=unsigned(draw_groups.size());
                    break;
                }
            }
            const auto* data=mesh_vertices.data()+batch.first;
            if(batch.compact_quads){
                static std::vector<mesh::Vertex> expanded;
                expanded.resize(batch.count);
                for(unsigned j=0;j<batch.count;j+=6)for(unsigned k=0;k<6;++k)
                    expanded[j+k]=data[(j/6)*4+quad_order[k]];
                data=expanded.data();
            }
            check(mesh::draw_layers(batch.texture,data,batch.count,batch.mode,
                             batch.depth,batch.write_depth,batch.owner,batch.decal,batch.cutout,-1,batch.road_basis,{},batch.sampling,batch.modulated),"GXM mesh draw");
            ++mesh_calls;
            continue;
        }
        if(direct){end_mesh();direct=false;have_clip=false;}
#endif
        clip(batch.scissor);
        if(batch.texture){
            const auto mode=batch.sampling==Sampling::Point?SDL_ScaleModeNearest:SDL_ScaleModeLinear;
            SDL_ScaleMode current;
            if(SDL_GetTextureScaleMode(batch.texture,&current)==0&&current!=mode){
                check(SDL_RenderFlush(gpu)==0,"GXM filter change");
                SDL_SetTextureScaleMode(batch.texture,mode);
            }
            SDL_SetTextureBlendMode(batch.texture,batch.mode);
        }
        else SDL_SetRenderDrawBlendMode(gpu,batch.mode);
        check(SDL_RenderGeometry(gpu,batch.texture,vertices.data()+batch.first,
                                 int(batch.count),nullptr,0)==0,"GXM geometry");
        ++sdl_calls;
    }
#ifdef NFS4_DIRECT_GXM
    if(direct&&!keep_mesh_open){end_mesh();have_clip=false;}
    mesh_vertices.clear();
    road_uniforms.clear();
#endif
    batches.clear();
    vertices.clear();
#ifdef NFS4_DIRECT_GXM
    return direct&&keep_mesh_open;
#else
    (void)keep_mesh_open;
    return false;
#endif
}
struct Atlas : AtlasLayout {
    SDL_Texture *texture=nullptr;
};
std::array<Atlas,4> atlases;
// Reserve the flat texel and the light masks, including after page eviction.
void reserve_white_texel(Atlas& atlas){
    atlas.shelves.push_back({0,8,8});
    atlas.bottom=8;
}
unsigned active_atlas=0,evictions=0,reused=0,material_uploads=0,material_pixels=0;
std::unordered_map<Key,Image,KeyHash> image_index;
// GP0 uploads are usually small palette changes. Visit materials which read
// the touched VRAM tiles instead of walking every atlas entry six times a frame.
std::array<std::vector<Image*>,16*32> material_tiles;
template<class F> void split_vram(Rect r,F emit){
    if(!r.w||!r.h)return;
    int x=r.x&1023,y=r.y&511,w=std::min(r.w,1024-x),h=std::min(r.h,512-y);
    emit(Rect{x,y,w,h});
    if(w<r.w)emit(Rect{0,y,r.w-w,h});
    if(h<r.h)emit(Rect{x,0,w,r.h-h});
    if(w<r.w&&h<r.h)emit(Rect{0,0,r.w-w,r.h-h});
}
template<class F> void visit_tiles(Rect r,F visit){
    for(int y=r.y/16;y<=(r.y+r.h-1)/16;++y)
        for(int x=r.x/64;x<=(r.x+r.w-1)/64;++x)visit(material_tiles[y*16+x]);
}
void index_material(Image& image){
    for(auto r:{image.texels,image.palette})split_vram(r,[&](Rect span){
        visit_tiles(span,[&](auto& tile){tile.push_back(&image);});
    });
}
void set_footprint(Image& image,const Key& k){
    int d=(k.page>>7)&3,pack=d==0?4:d==1?2:1;
    bool wrap_u=k.um||k.l<0||k.r>255,wrap_v=k.vm||k.t<0||k.b>255;
    int l=wrap_u?0:k.l,r=wrap_u?255:k.r,t=wrap_v?0:k.t,b=wrap_v?255:k.b;
    image.texels={int(k.page&15)*64+l/pack,int(k.page&16)*16+t,r/pack-l/pack+1,b-t+1};
    if(d<2)image.palette={int(k.clut&63)*16,int(k.clut>>6)&511,d?256:16,1};
    // A VRAM update to either neighbouring column also invalidates
    // the decoded edge. Expand the footprint only for these sky tiles.
    for(u32 edge:{k.left,k.right})if(edge){
        const unsigned source=edge>>16;
        const unsigned page=(source&dome_edge_tag)?k.page:source;
        if(source&dome_edge_tag){
            const int cx=(source&63)*16,cy=(source>>6)&511;
            const auto p=image.palette;
            const int x0=std::min(p.x,cx),y0=std::min(p.y,cy);
            image.palette={x0,y0,std::max(p.x+p.w,cx+16)-x0,std::max(p.y+p.h,cy+1)-y0};
        }
        const int x=(page&15)*64+(edge&255)/pack;
        const int y=(page&16)*16+int((edge>>8)&255);
        const int left=std::min(x,image.texels.x);
        const int top=std::min(std::max(0,y-(b-t)),image.texels.y);
        image.texels={left,top,std::max(x+1,image.texels.x+image.texels.w)-left,
                      std::max(y+1,image.texels.y+image.texels.h)-top};
    }
    index_material(image);
}

// Consecutive road faces use a small working set of atlas regions. Entries in
// the owning map survive rehashing. Invalidate these pointers before eviction.
struct RecentImage {Key key{};Image *image=nullptr;};
std::array<RecentImage,128> recent_images{};
// Polygon UV extrema are texel centres. An enclosing image of the same PS1
// material can serve its exact texels, including subsequent bilinear samples.
using ImageEntry=decltype(image_index)::value_type;
std::array<const ImageEntry*,4096> covering_images{};
unsigned cover_epoch=1,subimage_hits=0;
static unsigned cover_slot(const Key& k,int x,int y){
    unsigned layer=(k.clut<<9)|k.page;
    layer^=u32(k.pass*5+k.blend+1)*0x9e3779b9u;
    return (layer*0x85ebca6bu+u32(x)*0xc2b2ae35u+u32(y)*0x27d4eb2fu)>>(32-12);
}
static bool contains_image(const Key& k,const Key& inner){
    return k.page==inner.page&&k.clut==inner.clut&&k.pass==inner.pass&&k.blend==inner.blend&&
           k.um==inner.um&&k.vm==inner.vm&&k.uo==inner.uo&&k.vo==inner.vo&&
           k.l<=inner.l&&k.r>=inner.r&&k.t<=inner.t&&k.b>=inner.b;
}
static void remember_image(ImageEntry& entry){
    auto& image=entry.second;
    if(image.cover_epoch==cover_epoch)return;
    image.cover_epoch=cover_epoch;
    const auto& k=entry.first;
    for(int y=k.t/16;y<=k.b/16;++y)for(int x=k.l/16;x<=k.r/16;++x){
        auto& slot=covering_images[cover_slot(k,x,y)];
        if(!slot||slot->second.stale||!contains_image(slot->first,k))slot=&entry;
    }
}
static bool find_subimage(const Key& k,Material& material){
    const auto* entry=covering_images[cover_slot(k,k.l/16,k.t/16)];
    if(!entry||entry->second.stale||!contains_image(entry->first,k))return false;
    material=entry->second.material;
    material.region.x+=k.l-entry->first.l;
    material.region.y+=k.t-entry->first.t;
    material.region.w=k.r-k.l+3;material.region.h=k.b-k.t+3;
    ++subimage_hits;return true;
}
Material allocate_material(int width,int height){
    SDL_Rect rect{};
    if(!atlases[active_atlas].reserve(width+2,height+2,rect)){
        active_atlas=(active_atlas+1)%atlases.size();
        auto& next=atlases[active_atlas];
        if(next.texture){
            recent_images.fill({});covering_images.fill(nullptr);++cover_epoch;
            // SDL synchronizes the retired texture with the GPU before its memory can be reused.
            submit_geometry();
            for(auto i=image_index.begin();i!=image_index.end();){
                if(i->second.material.page==active_atlas)i=image_index.erase(i);
                else ++i;
            }
            for(auto& tile:material_tiles)tile.clear();
            for(auto& pair:image_index)index_material(pair.second);
#ifdef NFS4_DIRECT_GXM
            if(shared_atlas){
                check(SDL_RenderFlush(gpu)==0,"GXM atlas flush");
                mesh::finish_sampling();
            }else
#endif
                SDL_DestroyTexture(next.texture);
            next={};
            if(shared_atlas&&active_atlas==0)reserve_white_texel(next);
            ++evictions;
        }
        check(next.reserve(width+2,height+2,rect),"GXM atlas region size");
    }
    auto& atlas=atlases[active_atlas];
    if(shared_atlas){
        atlas.texture=shared_atlas;
        rect.x+=int(active_atlas&1)*atlas_size;
        rect.y+=int(active_atlas>>1)*atlas_size;
    }else if(!atlas.texture)atlas.texture=make(atlas_size,atlas_size,SDL_TEXTUREACCESS_STATIC);
    return {atlas.texture,rect,false,active_atlas};
}
// During a screen change the game can write hundreds of small regions
// to the same few palette tiles. Resolve their union on the render owner,
// before even the most recent material is eligible for reuse.
MenuChanges menu_changes;
static void invalidate_menu_tiles(){
    menu_changes.drain([](unsigned slot){
        for(auto* image:material_tiles[slot]){
            if(image->stale)continue;
            auto test=[&](Rect s){
                if(menu_changes.touches(slot,s.x,s.y,s.w,s.h))image->stale=true;
            };
            split_vram(image->texels,test);
            if(!image->stale)split_vram(image->palette,test);
        }
    });
}
Material page_image(Key key,const TileFade *fade,float weight,Cutout cut,bool share,bool reflection){
    if(!menu_changes.empty())invalidate_menu_tiles();
    ScopedPhase lookup(Phase::MaterialLookup);
    const bool dynamic=fade||cut.address;
    const u32 hash=key.clut*31+key.page*13+u32(key.l/16)*29+u32(key.t/16)*7+key.r+key.b+
                   u32(key.pass)*43+u32(key.blend+1)*19;
    auto& recent=recent_images[hash&(recent_images.size()-1)];
    auto found=image_index.end();
    if(!dynamic){
        if(recent.image&&recent.key==key&&!recent.image->stale)return recent.image->material;
        Material sub{};
        if(share&&find_subimage(key,sub))return sub;
        found=image_index.find(key);
        if(found!=image_index.end()){
            recent={key,&found->second};
            if(!found->second.stale){
                if(share)remember_image(*found);
                return found->second.material;
            }
        }
    }
    ScopedPhase timing(Phase::Material);
    int w=key.r-key.l+1,h=key.b-key.t+1;
    // Compare packed PS words only when an upload actually touched this material.
    // Some animated palettes share a VRAM row with otherwise static palettes.
    auto signature=[&](){
        uint64_t hash=14695981039346656037ull;
        auto add=[&](u16 v){hash=(hash^v)*1099511628211ull;};
        int depth=(key.page>>7)&3,pack=depth==0?4:depth==1?2:1;
        int px=(key.page&15)*64,py=(key.page&16)*16;
        bool wrap_u=key.um||key.l<0||key.r>255,wrap_v=key.vm||key.t<0||key.b>255;
        int u0=wrap_u?0:key.l,u1=wrap_u?255:key.r,v0=wrap_v?0:key.t,v1=wrap_v?255:key.b;
        for(int y=v0;y<=v1;++y)for(int x=u0/pack;x<=u1/pack;++x)add(vram[(py+y)&511][(px+x)&1023]);
        if(depth<2){int cx=(key.clut&63)*16;for(int i=0;i<(depth?256:16);++i)add(vram[(key.clut>>6)&511][(cx+i)&1023]);}
        return hash;
    };
    // Live race pages rarely survive an actual VRAM change byte-for-byte.
    // Decode changed entries directly; the menus reuse content across tile uploads.
    const bool verify_content=!dynamic&&!Display_RaceActive;
    const uint64_t content=verify_content?signature():0;
    if(verify_content&&found!=image_index.end()&&found->second.has_signature&&found->second.signature==content){
        found->second.stale=false;++reused;return found->second.material;
    }
    Material material=allocate_material(w,h);
    bool opaque=true;
    const int stride=w+2;
    ++material_uploads;material_pixels+=w*h;
    pixels.resize(stride*(h+2));
    const unsigned depth=(key.page>>7)&3;
    const bool indexed=!dynamic&&!key.um&&!key.vm&&!key.uo&&!key.vo&&key.l>=0&&key.r<=255&&
                       depth<2&&w*h>=(depth?256:16);
    if(indexed){
        auto *out=pixels.data()+stride+1;
        opaque=depth?decode_indexed<8>(vram,key.page,key.clut,key.l,key.t,w,h,key.pass,key.blend,out,stride):
                     decode_indexed<4>(vram,key.page,key.clut,key.l,key.t,w,h,key.pass,key.blend,out,stride);
    }else for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        int u=(key.l+x)&255,v=(key.t+y)&255;
        u16 word=sample_page(key.page,key.clut,(u&~key.um)|key.uo,(v&~key.vm)|key.vo);
        u32 p=texture_colour(word,key.pass,key.blend);
        if(cut.address&&u>=cut.l&&v>=cut.t&&u<cut.r&&v<cut.b)p=0;
        if(fade){
            unsigned ox=std::min(unsigned(x)*fade->width/unsigned(w),unsigned(fade->width-1));
            unsigned oy=std::min(unsigned(y)*fade->height/unsigned(h),unsigned(fade->height-1));
            u32 old=fade->rgba[oy*fade->width+ox],mixed=0;
            for(unsigned c=0;c<4;++c){unsigned shift=c*8;float a=(p>>shift)&255,b=(old>>shift)&255;mixed|=u32(a+(b-a)*weight)<<shift;}p=mixed;
        }
        opaque&=(p>>24)==255;
        pixels[(y+1)*stride+x+1]=p;
    }
    if((key.left||key.right)&&w>1&&!key.pass){
        auto fetch=[&](unsigned source,int u,int v){
            const bool dome=(source&dome_edge_tag)!=0;
            return texture_colour(sample_page(dome?key.page:source,dome?source&0x7fffu:key.clut,u,v),0,-1);
        };
        horizon_column(pixels.data()+stride+1,stride,h,key.left,fetch);
        horizon_column(pixels.data()+stride+w,stride,h,key.right,fetch);
    }
    material.opaque=opaque;
    // Additive/subtractive pages have separate draws for flagged and
    // ordinary texels. Many effects contain just one of the two classes.
    if(key.pass&&!opaque){
        material.visible=false;
        for(int y=1;y<=h&&!material.visible;++y){
            const auto* row=pixels.data()+y*stride+1;
            material.visible=std::any_of(row,row+w,[](u32 p){return p!=0;});
        }
    }
    if(material.visible){
        // Also extend the inside edge of the gear socket. Filtering a
        // black transparent cut against the gauge draws a second frame.
        if(!opaque)
            extend_cutout_rgb(pixels.data()+stride+1,w,h,stride);
        for(int y=1;y<=h;++y){
            auto row=pixels.data()+y*stride;row[0]=row[1];row[w+1]=row[w];
        }
        std::copy_n(pixels.data()+stride,stride,pixels.data());
        std::copy_n(pixels.data()+h*stride,stride,pixels.data()+(h+1)*stride);
        check(SDL_UpdateTexture(material.texture,&material.region,pixels.data(),stride*4)==0,"GXM atlas upload");
    }
    if(!dynamic){
        auto [entry,inserted]=image_index.try_emplace(key);
        auto& image=entry->second;
        if(inserted)set_footprint(image,key);
        image.material=material;image.stale=false;image.signature=content;image.has_signature=verify_content;
        recent={key,&image};
        if(share)remember_image(*entry);
    }
    return material;
}
void invalidate(Rect change){
    auto check_image=[&](Image& image){
        if(image.stale)return;
        for(auto r:{image.texels,image.palette})split_vram(r,[&](Rect span){
            image.stale|=intersects(change,span);
        });
    };
    if(change.w*change.h>=1024*128){
        for(auto& entry:image_index)check_image(entry.second);
    }else{
        visit_tiles(change,[&](const auto& tile){for(auto *image:tile)check_image(*image);});
    }
}
struct PerspectiveVertex{SDL_Vertex v;float q;};
std::vector<SDL_Vertex> sdl_polygon;
float error(const PerspectiveVertex& a,const PerspectiveVertex& b,int w,int h){
    float f=std::fabs(a.q-b.q)/std::max(.0000001f,2*(a.q+b.q));
    return f*std::max(w*std::fabs(a.v.tex_coord.x-b.v.tex_coord.x),h*std::fabs(a.v.tex_coord.y-b.v.tex_coord.y));
}
PerspectiveVertex middle(const PerspectiveVertex& a,const PerspectiveVertex& b){
    PerspectiveVertex c{};c.q=(a.q+b.q)*.5f;float af=a.q/(a.q+b.q),bf=1-af;
    c.v.position={(a.v.position.x+b.v.position.x)*.5f,(a.v.position.y+b.v.position.y)*.5f};
    c.v.tex_coord={a.v.tex_coord.x*af+b.v.tex_coord.x*bf,a.v.tex_coord.y*af+b.v.tex_coord.y*bf};
    auto avg=[&](u8 x,u8 y){return u8(x*af+y*bf);};
    c.v.color={avg(a.v.color.r,b.v.color.r),avg(a.v.color.g,b.v.color.g),avg(a.v.color.b,b.v.color.b),avg(a.v.color.a,b.v.color.a)};
    return c;
}
void emit(PerspectiveVertex a,PerspectiveVertex b,PerspectiveVertex c,int w,int h,unsigned depth){
    if(depth){
        float ab=error(a,b,w,h),bc=error(b,c,w,h),ca=error(c,a,w,h);
        float worst=std::max({ab,bc,ca});
        if(worst>.35f){
            if(worst==bc){auto t=a;a=b;b=c;c=t;}
            else if(worst==ca){auto t=c;c=b;b=a;a=t;}
            auto m=middle(a,b);emit(a,m,c,w,h,depth-1);emit(m,b,c,w,h,depth-1);return;
        }
    }
    sdl_polygon.push_back(a.v);sdl_polygon.push_back(b.v);sdl_polygon.push_back(c.v);
}
#ifdef NFS4_DIRECT_GXM
struct RaceEffect {
    Vertex points[4];
    Style style;
    u32 command;
    int count;
    bool sprite;
};
std::vector<RaceEffect> race_effects;

#ifdef __vita__
void capture_race_layer(SDL_Texture* target,const char* path){
    constexpr unsigned stride=4;
    int width=0;
    if(SDL_QueryTexture(target,nullptr,nullptr,&width,nullptr)<0)return;
    std::vector<u8> rgb(width*H*3/(stride*stride));
    if(!mesh::read_scene_rgb(target,stride,rgb.data()))return;
    if(auto* file=std::fopen(path,"wb")){
        std::fprintf(file,"P6\n%d %d\n255\n",width/stride,H/stride);
        std::fwrite(rgb.data(),1,rgb.size(),file);
        std::fclose(file);
    }
}
#endif


struct GxmSceneBackend : SceneLighting {
    using Texture=SDL_Texture*;
    struct Buffers : LightingSource {
        mesh::ResidentBuffer vertex_buffer,index_buffer;
#ifdef NFS4_INDEPENDENT_SIM
        mesh::ResidentDaylight daylight;
#endif
        // GXM geometry lives in USER_RW_UNCACHE. Keep the original indexed
        // data for wheels in normal RAM for CPU clipping. Unclipped draws
        // continue using the resident buffers directly.
        std::vector<mesh::Vertex> clip_vertices;
        std::vector<u16> clip_indices;
        void retain_wheel(scene_geometry::ResidentMeshData& data){
            clip_vertices.swap(data.vertices);
            clip_indices.swap(data.indices);
        }
        bool upload(const scene_geometry::ResidentMeshData& data){
            return data.indices.empty()||
                (vertex_buffer.upload(data.vertices.data(),unsigned(data.vertices.size()*sizeof(mesh::Vertex)))&&
                 index_buffer.upload(data.indices.data(),unsigned(data.indices.size()*sizeof(u16))));
        }
    };

    static Texture create_texture(bool required){
        if(required)return make(atlas_size,atlas_size,SDL_TEXTUREACCESS_STATIC);
        auto* result=SDL_CreateTexture(gpu,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STATIC,atlas_size,atlas_size);
        if(result)SDL_SetTextureScaleMode(result,SDL_ScaleModeLinear);
        return result;
    }

    static void destroy_texture(Texture texture){SDL_DestroyTexture(texture);}

    static void upload_texture(Texture texture,int x,int y,int w,int h,const u32* pixels){
        const SDL_Rect region{x,y,w,h};
        check(SDL_UpdateTexture(texture,&region,pixels,w*4)==0,"GXM scene material upload");
    }

    static void retire(){
        join_preview(); // A view can be discarded on restart without being submitted.
        submit_geometry();
        SDL_RenderFlush(gpu);
        mesh::finish_sampling();
    }

    static mesh::Surface* surface(unsigned count){
        auto* data=mesh::reserve_surface(count);
        check(data!=nullptr,"GXM car surface");
        return data;
    }
    // Only the producer calls SDL/GXM graphics functions or allocates pool
    // space. The worker receives disjoint colour ranges and immutable poses.
    // The game thread cannot resume simulation until finish_terrain returns.
    struct TerrainDraw {
        Texture texture;
        const mesh::Vertex* vertices;
        const LightVertex* source;
        const u16* indices;
        u32* colors;
        unsigned count,index_count;
        int mode;
        bool two_sided,write_depth,cutout;
        scene_geometry::ClipBasis basis;
        Instance pose;
        depth_palette::Pages<Texture> palettes;
        void illuminate()const{shade(source,count,basis,colors,pose);}
        void submit(bool ready){
            mesh::set_scene_cull(!two_sided);
#ifdef NFS4_INDEPENDENT_SIM
            if(resident_day){
                // Per-instance overrides still use the current view's colour.
                // Keep the same 128-neutral fragment program for both streams.
                const auto* tint=pose.light<0?nullptr:
                    car_colors(modulate_light(sealed_light->palette[pose.light]),count);
                check(mesh::draw_layers(texture,nullptr,index_count,mode,true,write_depth,0,false,
                                        cutout,-1,basis.data(),{indices,count,true,vertices,false,tint},
                                        scene_filter(),true),"GXM daylight terrain");
                return;
            }
#endif
            auto submit_layer=[&](Texture image,const u32* src,bool first){
                auto* dst=mesh::reserve_colors(count);
                check(dst!=nullptr,"GXM terrain colours");
                if(src)std::memcpy(dst,src,count*sizeof(u32));
                else shade(source,count,basis,dst,pose);
                // Apply material coverage, stencil and Z once. The other
                // palettes contribute only their share of the lit RGB.
                const int pass=first||mode==mesh::subtract_blend?mode:int(SDL_BLENDMODE_ADD);
                check(mesh::draw_layers(image,nullptr,index_count,pass,true,first&&write_depth,0,false,
                                        first&&cutout,-1,basis.data(),
                                        {indices,count,true,vertices,false,dst,nullptr,
                                         !first&&write_depth&&cutout&&mode==SDL_BLENDMODE_BLEND},scene_filter()),"GXM terrain");
            };
            // With distance fog disabled every vertex selects palette zero
            // with weight 256. The lighting stream is already opaque, so
            // use it directly, including in the early-lighting path.
            if(!palettes[0]||lighting.scale==0.f){
                submit_layer(texture,ready?colors:nullptr,true);
                return;
            }
            // Submission is single-threaded. Keep the scratch in cached
            // memory, and only copy finished colours to the GPU pool.
            static depth_palette::Layers layers;
            static std::vector<u32> scratch;
            const u32* src=colors;
            if(!ready){
                scratch.resize(count);
                shade(source,count,basis,scratch.data(),pose);
                src=scratch.data();
            }
            layers.draw(source,count,basis,lighting.near_depth,lighting.scale,src,
                [&](unsigned i,const u32* rgb,bool first){submit_layer(palettes[i],rgb,first);});
        }
    };
    static inline std::vector<TerrainDraw> jobs;
    static inline SDL_Thread* light_worker=nullptr;
    static inline SDL_sem *start_light=nullptr,*end_light=nullptr;
    static inline std::atomic<bool> quit_light{false};
    static inline unsigned split=0,total_vertices=0;
    static inline bool collecting=false;
    static inline LightPreview preview;
    // The semaphore pair transfers exclusive ownership of the lighting input
    // and staged colours. Only the main thread owns jobs and GPU resources.
    static inline bool preview_pending=false;
    static inline unsigned previews=0,matched=0,requested=0;
    static bool can_preview(){return light_worker&&!preview_pending;}
    static void join_preview(){
        if(preview_pending){
            NFS4_MEASURE_RACE(LightingJoin);
            check(SDL_SemWait(end_light)==0,"GXM early lighting join");
            preview_pending=false;
        }
    }
    static int light_loop(void*){
        for(;;){
            if(SDL_SemWait(start_light)!=0)return 1;
            if(quit_light.load(std::memory_order_acquire))return 0;
            if(preview_pending)preview.run(staged.get());
            else for(unsigned i=split;i<jobs.size();++i)jobs[i].illuminate();
            SDL_SemPost(end_light);
        }
    }
    static void stop_light(){
        join_preview();
        if(light_worker){
            quit_light.store(true,std::memory_order_release);
            SDL_SemPost(start_light);
            SDL_WaitThread(light_worker,nullptr);
            light_worker=nullptr;
        }
        if(start_light)SDL_DestroySemaphore(start_light);
        if(end_light)SDL_DestroySemaphore(end_light);
        start_light=end_light=nullptr;
    }
    static void start_lighting(){
        start_light=SDL_CreateSemaphore(0);end_light=SDL_CreateSemaphore(0);
        if(start_light&&end_light)
            light_worker=SDL_CreateThreadWithStackSize(light_loop,"NFS4 lighting",64*1024,nullptr);
        if(light_worker)std::atexit(stop_light);else stop_light();
        log_line("CPU terrain lighting worker %u",unsigned(light_worker!=nullptr));
    }
    // SDL owns the graphics pool. The worker runs before the scene starts,
    // so it writes to a reusable CPU buffer and never touches the pool.
    static inline std::unique_ptr<u32[]> staged;
    static inline unsigned capacity=0;
    // The entire indexed part reads a single constant tint. Reuse its
    // immutable prefix across parts until the end of this view. A larger
    // part always gets fresh storage, since GXM can still read prior draws.
    struct TintStream {u32 tint; unsigned size; const u32* data;};
    static inline TintStream tints[4]{};
    static inline unsigned tint_next=0,tint_hits=0,tint_saved=0;
    static const u32* car_colors(u32 tint,unsigned count){
        for(const auto& s:tints)
            if(s.data&&s.tint==tint&&count<=s.size){
                ++tint_hits;tint_saved+=count;
                return s.data;
            }
        u32* dst=mesh::reserve_colors(count);
        check(dst!=nullptr,"GXM car colours");
        std::fill_n(dst,count,tint);
        tints[tint_next++%4]={tint,count,dst};
        return dst;
    }
    static inline unsigned culled=0;
    static void skip_batch(){
        ++culled;
        // Early lighting ran before the final projection was available.
        // Preserve its range indices for the remaining visible batches.
        if(collecting&&preview_pending)jobs.emplace_back();
    }
    static inline bool resident_day=false;
    static void begin_terrain(const Buffers& terrain){
#ifdef NFS4_INDEPENDENT_SIM
        // Verify again after the game has finished building this view.
        // A queued preview must still be joined before reusing its storage.
        resident_day=!preview_pending&&sealed_light&&terrain.daylight.matches(*sealed_light);
        if(full_race_test()){
            static unsigned views=0,hits=0;
            hits+=resident_day;
            if(++views%600==0){
                log_line("Resident daylight views %u of 600",hits);
                hits=0;
            }
        }
#endif
        for(auto& s:tints)s={};
        tint_next=0;
        if(race_test_enabled()){
            static unsigned views=0;
            if(++views%600==0){
                log_line("Vehicle tint streams: %u reused, %u colour words saved",tint_hits,tint_saved);
                log_line("Offscreen batches skipped %u",culled);
                culled=0;
                tint_hits=tint_saved=0;
            }
        }
        jobs.clear();total_vertices=0;collecting=true;
    }
    static bool ensure_staging(unsigned needed){
        if(needed>capacity){
            const unsigned room=(needed+1023)&~1023u;
            auto* buffer=new(std::nothrow) u32[room];
            if(!buffer)return false;
            staged.reset(buffer);
            capacity=room;
        }
        return true;
    }
    static void launch_preview(){
        if(preview.total<512||!ensure_staging(preview.total))return;
        preview_pending=true;
        if(SDL_SemPost(start_light)!=0)preview_pending=false;
    }
    static void launch_terrain(){
        collecting=false;
        if(preview_pending)return;
        split=unsigned(jobs.size());
        if(resident_day||!light_worker||total_vertices<512)return;
        unsigned prefix=0,vertices=0;
        while(vertices<total_vertices/5&&prefix<jobs.size())vertices+=jobs[prefix++].count;
        if(prefix==jobs.size()||!ensure_staging(total_vertices-vertices))return;
        auto* dst=staged.get();
        for(unsigned i=prefix;i<jobs.size();++i){
            jobs[i].colors=dst;
            dst+=jobs[i].count;
        }
        split=prefix;
        if(SDL_SemPost(start_light)!=0)split=unsigned(jobs.size());
    }
    static void finish_terrain(){
        if(preview_pending){
            join_preview();
            // Palette links, camera and scroll state can all change in between.
            // Reject stale results per range without affecting submission order.
            const bool current=jobs.size()==preview.ranges.size()&&
#ifdef NFS4_INDEPENDENT_SIM
                (sealed_light?sealed_match:preview.matches(*memory,lighting));
#else
                preview.matches(*memory,lighting);
#endif
            auto* src=staged.get();
            for(unsigned i=0;i<jobs.size();++i){
                auto& job=jobs[i];
                if(!job.count){
                    if(current)src+=preview.ranges[i].count;
                    continue;
                }
                const bool hit=current&&preview.ranges[i].matches(job.source,job.count,job.pose.light,job.basis)&&
                               (!lighting.night||preview.ranges[i].same_pose(job.pose));
                if(hit){job.colors=src;matched+=job.count;}
                if(current)src+=preview.ranges[i].count;
                requested+=job.count;
                job.submit(hit);
            }
            if(full_race_test()&&++previews%600==0){
                log_line("Early %s views 600, reused %u of %u vertices",lighting.night?"night":"daylight",matched,requested);
                matched=requested=0;
            }
            return;
        }
        for(unsigned i=0;i<split;++i)jobs[i].submit(false);
        if(split==jobs.size())return;
        {
            NFS4_MEASURE_RACE(LightingJoin);
            check(SDL_SemWait(end_light)==0,"GXM terrain lighting join");
        }
        for(unsigned i=split;i<jobs.size();++i)jobs[i].submit(true);
    }
    static void draw(Texture texture,const Buffers& buffers,unsigned first_vertex,unsigned vertex_count,
                     unsigned first_index,unsigned index_count,bool two_sided,bool cutout,int blend,
                     const scene_geometry::ClipBasis& basis,bool write_depth,bool car,u32 tint=0xffffffff,
                     const mesh::Surface* surface_data=nullptr,const std::array<float,4>* clip=nullptr,
                     const depth_palette::Pages<Texture>& palettes={}){
        const auto* index=static_cast<const u16*>(buffers.index_buffer.data())+first_index;
        const auto* vertex=static_cast<const mesh::Vertex*>(buffers.vertex_buffer.data())+first_vertex;
        const int mode=blend==2?mesh::subtract_blend:blend>0?SDL_BLENDMODE_ADD:
                       blend==0||cutout?SDL_BLENDMODE_BLEND:SDL_BLENDMODE_NONE;
        // A clipped wheel is tiny. Submit its triangles through the
        // existing per-frame pool, leaving the cached mesh immutable.
        const mesh::Vertex* stream=nullptr;
        if(clip&&*clip!=std::array<float,4>{}){
            static std::vector<mesh::Vertex> trimmed;
            if(!buffers.clip_indices.empty()){
                vertex=buffers.clip_vertices.data()+first_vertex;
                index=buffers.clip_indices.data()+first_index;
            }
            mesh::clip_wheel(trimmed,vertex,index,index_count,*clip,surface_data);
            if(trimmed.empty())return;
            vertex_count=index_count=unsigned(trimmed.size());
            stream=trimmed.data();
            vertex=nullptr;index=nullptr;
            if(surface_data){
                auto* uv=surface(vertex_count);
                for(unsigned i=0;i<vertex_count;++i)
                    uv[i]={stream[i].u,stream[i].v,stream[i].color};
                surface_data=uv;
            }
        }
        const u32* colors=nullptr;
        if(!car){
            TerrainDraw draw{texture,vertex,buffers.light_vertices.data()+first_vertex,index,nullptr,vertex_count,
                             index_count,mode,two_sided,write_depth,cutout,basis,instance,palettes};
            if(collecting){
                jobs.push_back(draw);
                total_vertices+=vertex_count;
            }else draw.submit(false);
            return;
        }else if(!surface_data&&tint!=SceneLighting::unlit_car){
            colors=car_colors(tint,vertex_count);
        }
        mesh::set_car_cull(!two_sided);
        check(mesh::draw_layers(texture,stream,index_count,mode,true,write_depth,0,false,cutout,-1,basis.data(),
                                {index,vertex_count,true,vertex,car,colors,surface_data},scene_filter()),"GXM resident scene mesh");
    }
};

RaceSceneRenderer<GxmSceneBackend> race_renderer;
unsigned horizon_draws=0;
Material scene_horizon_material(unsigned page,int l,int t,int r,int b){
    const auto material=race_renderer.horizon_material(page,l,t,r,b);
    if(!material.texture)return {};
    if(!horizon_draws++)log_line("Native race horizon using resident PSH textures");
    return {material.texture,{material.x,material.y,material.w,material.h},material.opaque,material.page};
}
#endif
}

#ifdef __vita__
#if defined(NFS4_DIRECT_GXM) && defined(NFS4_DIRECT_DRAWS)
void preview_race_lighting(Memory& m,const RaceSceneFrame& frame){
    race_renderer.preview_lighting(m,frame);
}
#endif
void release_race_scene(){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    opening.valid=pause_saved=false;
    prime_display=true;
#endif
#ifdef NFS4_DIRECT_GXM
    race_effects.clear();
    race_renderer.reset();
#endif
}

const scene_geometry::TrackGeometry* load_race_scene(const std::string& name,Memory& memory){
#ifdef NFS4_DIRECT_GXM
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    if(pipeline::pending()){
        if(const auto* track=race_renderer.resident_track(name))return track;
        pipeline::acquire();
    }
#endif
    if(mesh_available&&mesh::scene_lighting_available()){
        auto* geometry=race_renderer.load(name,memory);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
        // The producer still owns the scene here, before pipeline::prepare.
        if(geometry&&game_cpu&&!Display_RaceActive)
            race_renderer.prepare_grid(memory,game_cpu->GP);
#endif
        return geometry;
    }
#else
    (void)name;
    (void)memory;
#endif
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
#ifdef __vita__
// The GPU may still be presenting the previous scene. Associate the hint
// with its scene number and never read the live simulation from capture.
static std::atomic<unsigned> traffic_scene{0};
bool graphics_traffic_visible(unsigned displayed){
    const auto seen=traffic_scene.load(std::memory_order_relaxed);
    return seen&&displayed+1>=seen&&displayed<=seen+1;
}
#endif
#if defined(NFS4_INDEPENDENT_SIM) && defined(NFS4_DIRECT_DRAWS)
// The render worker owns the sealed view until submit_view returns. Keep
// the background separate while preparing post-camera geometry. Draining
// the vertex worker before both swaps protects its output pointers.
namespace {
struct CameraStage {
    Memory* memory=nullptr;
    int view=0;
    unsigned effects=0,triangles=0;
    bool transient=false;
    PreparedBlock background;
    std::deque<RoadUniform> matrices;
    void exchange(){
        preparation.drain();
        background.batches.swap(batches);
        background.vertices.swap(mesh_vertices);
        matrices.swap(road_uniforms);
    }
} camera_stage;
}
bool stage_race_camera(int view,Memory& m,unsigned effects,unsigned triangles){
    auto& s=camera_stage;
    if(!bound||camera_open||!vertices.empty()||!race_effects.empty()||
       !race_renderer.loaded()||!mesh_available||camera_start||
       (scene==420&&race_test_enabled()&&!full_race_test()))return false;
    s.exchange();
    s.memory=&m;s.view=view;s.effects=effects;s.triangles=triangles;
    return true;
}
void finish_race_camera(bool complete){
    auto& s=camera_stage;
    if(!s.memory)return;
    auto* memory=s.memory;
    s.memory=nullptr;
    s.exchange();
    s.transient=complete&&vertices.empty();
    submit_race_scene(s.view,*memory,s.effects,s.triangles);
    s.transient=false;
    // A view without resident geometry can leave its background pending.
    if(!batches.empty())submit_geometry();
    s.exchange();
}
#endif
void draw_race_scene(int,Memory& m,const RaceSceneFrame& frame){
#ifdef NFS4_DIRECT_GXM
    if(!race_renderer.loaded()||!bound)return;
    bool transient=false;
#if defined(NFS4_INDEPENDENT_SIM) && defined(NFS4_DIRECT_DRAWS)
    transient=camera_stage.transient;
    if(full_race_test()){
        static unsigned views=0,local=0;
        local+=transient;
        if(++views%600==0){
            log_line("Transient depth cameras %u of 600",local);
            local=0;
        }
    }
#endif
    auto destination=std::find_if(std::begin(targets),std::end(targets),[](const auto& target){return target.image==bound;});
    if(destination==std::end(targets))return;
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    if(motion_capture_enabled()&&full_race_test()){
        // Ignore the player's separate wheels and glass. Look for a second
        // material table in the central field of view on a solo drive.
        u32 first=0;
        for(const auto& car:frame.cars){
            const auto& p=car.part.transform[3];
            if(p[2]<=0||p[2]>4200||std::abs(p[0])>.68f*p[2])continue;
            if(!first)first=car.materials;
            if(first!=car.materials){
                traffic_scene.store(scene,std::memory_order_relaxed);
                break;
            }
        }
    }
#endif
    const bool capture=scene==420&&race_test_enabled()&&!full_race_test();
    NFS4_MEASURE_RACE(Scene);
    unsigned layers=frame.material_triangles;
    for(const auto& effect:race_effects)if(effect.count>=3&&effect.points[0].owner)layers+=effect.count-2;
    race_renderer.draw(m,frame,std::max(1,destination->rect.w),std::max(1,destination->rect.h),
                       scene,frame.direct_effects+race_effects.size(),[&]{
        if(capture){
            submit_geometry();
            capture_race_layer(bound,"ux0:data/nfs4hs/race-background.ppm");
        }
        // Another camera can reuse this colour target during the same scene.
        // Only the full-screen resident pass starts with fresh depth/stencil.
        if(!submit_geometry(destination->fresh_depth&&!capture,transient)){
            check(mesh::begin(true,transient),"GXM race scene begin");
            ++mesh_passes;
        }
        mesh::set_scene_winding(frame.reverse_winding);
        destination->fresh_depth=false;
    },layers);
#ifdef NFS4_DIRECT_DRAWS
    frame_probe::mark_mesh(scene);
    if(!capture){
        // Drop the terrain cull mode before screen-space primitives, while
        // preserving colour, depth and the per-car stencil in tile memory.
        mesh::set_scene_cull(false);
        camera_open=true;
    }else
#endif
        mesh::end();
    if(capture)capture_race_layer(bound,"ux0:data/nfs4hs/race-geometry.ppm");
    have_clip=false;
    destination->dirty=true;
    for(const auto& effect:race_effects)
        graphics_draw(effect.points,effect.count,effect.style,effect.command,effect.sprite);
    race_effects.clear();
#else
    (void)m;
    (void)frame;
#endif
}
#endif
void graphics_init(){
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    race_test_enabled(); // one-shot trace selection before SDL creates the GXM queue
#endif
    SDL_SetMainReady();check(SDL_Init(SDL_INIT_VIDEO)==0,"GXM video");
    #ifdef __vita__
    constexpr auto visibility=SDL_WINDOW_SHOWN;
#else
    constexpr auto visibility=SDL_WINDOW_HIDDEN;
#endif
    window=SDL_CreateWindow("Need for Speed 4: High Stakes",0,0,W,H,visibility);check(window,"GXM window");
    gpu=SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC|SDL_RENDERER_TARGETTEXTURE);check(gpu,"GXM renderer");
    int w,h;SDL_RendererInfo info{};SDL_GetRendererInfo(gpu,&info);SDL_GetRendererOutputSize(gpu,&w,&h);
    check(w==W&&h==H,"GXM native size");log_line("Native %s surface %d x %d",info.name,w,h);
#ifdef NFS4_DIRECT_GXM
    mesh_available=mesh::initialize(gpu);
#ifdef NFS4_DIRECT_DRAWS
    check(mesh_available&&mesh::scene_lighting_available(),"GXM direct draw initialization");
#endif
    if(mesh_available){
        // The four independently retired 1024-pixel pages can share one
        // sampler. Fall back to separate allocations on fragmented GPU memory.
        shared_atlas=SDL_CreateTexture(gpu,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STATIC,2*atlas_size,2*atlas_size);
        if(shared_atlas){
            SDL_SetTextureScaleMode(shared_atlas,SDL_ScaleModeLinear);
            atlas_uv=.5f/atlas_size;
        }
        log_line("Material atlas %s",shared_atlas?"2048 x 2048 shared":"four independent pages");
#ifdef __vita__
        pinned_geometry=race_test_pin_geometry();
        const unsigned workers=preparation.start(race_test_geometry_workers(),pinned_geometry);
        if(pinned_geometry&&workers==2){
            const int rc=sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(),SCE_KERNEL_CPU_MASK_USER_1);
            log_line("Main CPU affinity request %08x",unsigned(rc));
        }
#else
        const unsigned workers=preparation.start();
#endif
        // A single worker can append directly. Separate blocks are required
        // only when multiple workers prepare packets at the same time.
        direct_preparation=workers<2;
        log_line("Geometry preparation workers %u",workers);
        std::atexit([]{preparation.close();});
        GxmSceneBackend::start_lighting();
        constexpr auto mask=light_mask();
        SDL_Rect texel{0,0,8,8};
        if(shared_atlas){
            reserve_white_texel(atlases[0]);
            solid_white=shared_atlas;white_uv=.5f*atlas_uv;
        }else{
            solid_white=make(8,8,SDL_TEXTUREACCESS_STATIC);
            white_uv=.5f/8;
        }
        check(SDL_UpdateTexture(solid_white,&texel,mask.data(),8*sizeof(u32))==0,"GXM solid material");
    }
#endif
    sdl_polygon.reserve(1024);
}
void graphics_target(int x,int y,int w,int h){
    const Rect region{x,y,w,h};
    for(auto& t:targets)if(t.stamp&&same(t.rect,region)){t.stamp=++stamp;return;}
    submit_geometry();
    auto &t=targets[targets[1].stamp<targets[0].stamp?1:0];t.rect=region;t.stamp=++stamp;t.valid=false;t.layout=-10;t.clear_colour=-1;t.xscale=float(W)/w;t.yscale=float(H)/h;
}
void graphics_view(int x,int y,int w,int h,bool movie){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    display={x,y,w,h};video24=movie;if(movie||!gpu)return;
    graphics_target(x,y,w,h);
}
void graphics_begin_camera(){camera_start=true;}
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
void graphics_finish_camera_draws(){
    // The game selects this target for display on the next frame. Submit
    // after the last view now so GXM overlaps the next simulation step.
    // Keep the texture bound. No swap, fence wait or extra VBlank here.
    if(!bound)return;
    // Short diagnostic runs sample the pass at its new submission site.
    // Full races always use asynchronous notifications instead.
    profile_gpu=Display_RaceActive&&scene>=260&&scene<380&&scene%10==0&&race_test_enabled()&&!full_race_test();
    if(profile_gpu){gpu_probe_us=0;gpu_probe_passes=0;}
    submit_geometry();
    if(profile_gpu){
        log_line("GXM completion scene %u, mesh passes %u, end through finish %.3f ms",scene,gpu_probe_passes,gpu_probe_us/1000.);
        profile_gpu=false;
    }
}
#endif
#ifdef NFS4_INDEPENDENT_SIM
void pipeline::start_probe(){
    frame_probe::begin(scene+1);
}
#endif
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
// The race is frozen while the menu is redrawn. Keep one pristine colour
// buffer, so successive translucent menu passes never darken one another.
// Reuse the staging image that is idle once the loading screen has gone.
bool graphics_pause_copy(int x,int y,int w,int h,int dx,int dy){
    if(!gpu||video24||opening.valid||!scene||w<=0||h<=0)return false;
    // The first copy spans the frame. Later copies address just the
    // menu rectangle inside both pages, using the same local offset.
    auto contains=[&](const Rect& page,int l,int t){
        return l>=page.x&&t>=page.y&&l+w<=page.x+page.w&&t+h<=page.y+page.h;
    };
    Target *src=nullptr,*dst=nullptr;
    for(auto& t:targets){
        if(!t.stamp)continue;
        if(contains(t.rect,dx,dy))dst=&t;
        if(contains(t.rect,x,y))src=&t;
    }
    if(!dst||!src||src==dst||x-src->rect.x!=dx-dst->rect.x||
       y-src->rect.y!=dy-dst->rect.y)return false;
    if(!pause_saved){
        if(!src->valid||!src->wide||!src->scene||!src->image)return false;
        if(!opening.image)opening.image=SDL_CreateTexture(gpu,SDL_PIXELFORMAT_ABGR8888,
                                                          SDL_TEXTUREACCESS_TARGET,W,H);
        if(!opening.image)return false;
        target(opening.image);clip({0,0,W,H});
        SDL_SetTextureBlendMode(src->image,SDL_BLENDMODE_NONE);
        check(SDL_RenderCopy(gpu,src->image,nullptr,nullptr)==0,"GXM save pause background");
        if(contact_capture_enabled())log_line("Pause background scene %u (%d,%d) to (%d,%d)",src->scene,x,y,dx,dy);
        opening.scene=src->scene;
        pause_saved=true;
    }
    // Restore the pristine image before the next full menu draw. The
    // outer region stays identical, even if a submenu changes size.
    if(contact_capture_enabled()&&test_pause_draws()==1)
        log_line("Pause restore %dx%d at %d,%d",w,h,dx,dy);
    ensure_surface(*dst,true);
    target(dst->image);clip({0,0,W,H});
    SDL_SetTextureBlendMode(opening.image,SDL_BLENDMODE_NONE);
    check(SDL_RenderCopy(gpu,opening.image,nullptr,nullptr)==0,"GXM restore pause background");
    target(nullptr);
    dst->valid=dst->wide=dst->dirty=dst->fresh_depth=true;
    dst->clear_colour=-1;
    dst->scene=opening.scene;
    return true;
}
#endif
void graphics_begin_scene(){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    pause_saved=false;
#endif
#ifdef NFS4_DIRECT_GXM
    scene_owners.clear();
    race_effects.clear();
#endif
    if(!scene){log_line("First game race scene");start_race_profile();}++scene;
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS) && !defined(NFS4_INDEPENDENT_SIM)
    frame_probe::begin(scene);
#endif
}
#ifdef __vita__
bool graphics_results_ready(){return complete_race.sealed;}
#endif
unsigned graphics_scene_number(){
#ifdef NFS4_INDEPENDENT_SIM
    if(pipeline::pending())return pipeline::displayed();
#endif
    for(const auto& t:targets)if(!video24&&t.valid&&t.wide&&same(t.rect,display))return t.scene;
    return 0;
}
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM) && defined(NFS4_DIRECT_DRAWS)
namespace {
bool car_pages_changed=false;
// Snapshot just the sampler information. The view and the group vectors
// remain writable by the producer. Ordinary page_image lookup handles
// misses, including a different window or a later palette change.
struct PreviewSample {
    direct::PreviewFace::Layer layer;
    direct::PreviewFace::Mode mode;
    bool semi,reflection;
};
std::array<PreviewSample,2048> samples;
unsigned sample_count=0,prepared_us=0,prepared_uploads=0;
std::atomic<unsigned> published_samples{0};
bool priming=false;
void prepare_car_pages(){
    const unsigned start=front_profile::mode?front_profile::now():0,uploads=material_uploads;
    // Never wait for another chunk. If the producer was interrupted,
    // ordinary material lookup will finish any remaining work.
    unsigned end=published_samples.load(std::memory_order_acquire);
    for(unsigned i=0;i<end;++i){
        const auto& s=samples[i];
        const auto a=nfs4::graphics::PreviewMaterial::resolve(s.layer,s.semi,s.reflection,mesh_available);
        const auto& m=s.mode;
        for(int pass=a.two?1:0;pass<=(a.two?2:0);++pass){
            Key key{a.page,a.clut,a.l,a.t,a.r,a.b,m.um,m.vm,m.uo,m.vo,pass,a.blend};
            page_image(key,nullptr,0,{},s.reflection,s.reflection);
        }
        if(i+1==end)end=published_samples.load(std::memory_order_acquire);
    }
    if(start){prepared_us=front_profile::now()-start;prepared_uploads=material_uploads-uploads;}
}
}
bool direct::begin_materials(){
    if(!car_pages_changed||Display_RaceActive||pipeline::pending())return false;
    sample_count=0;priming=false;return true;
}
void direct::collect_materials(const PreviewFace& face){
    if(sample_count+2>samples.size())return;
    samples[sample_count++]={face.paint,{},face.semi,false};
    if(face.reflect)samples[sample_count++]={face.glint,face.setup.window?face.setup:PreviewFace::Mode{},true,true};
    // Start with the first block of visible faces. The worker can unpack
    // the glint while the producer projects the rest of the same model.
    if(sample_count>=published_samples.load(std::memory_order_relaxed)+32||!priming){
        if(sample_count<64)return;
        published_samples.store(sample_count,std::memory_order_release);
        if(!priming)priming=pipeline::prepare_materials(prepare_car_pages);
    }
}
void direct::finish_materials(){
    published_samples.store(sample_count,std::memory_order_release);
    if(priming||(sample_count&&pipeline::prepare_materials(prepare_car_pages)))car_pages_changed=false;
}
bool graphics_texture_only(int x,int y,int w,int h){
    for(const auto& t:targets)if(t.stamp&&intersects({x,y,w,h},t.rect))return false;
    return true;
}
#endif
void graphics_vram_change(int x,int y,int w,int h){
    if(!gpu||w<=0||h<=0)return;
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM) && defined(NFS4_DIRECT_DRAWS)
    if(!Display_RaceActive&&x>=512&&x<640&&y<256&&h>1)car_pages_changed=true;
#endif
    ScopedPhase timing(Phase::Invalidate);
    Rect c{x,y,w,h};if(x<0||y<0||x+w>1024||y+h>512)c={0,0,1024,512};
#ifdef NFS4_DIRECT_GXM
    if(mesh_available)invalidate_page_regions(c.x,c.y,c.w,c.h);
#endif
    if(!Display_RaceActive&&c.x>=512)menu_changes.mark(c.x,c.y,c.w,c.h);
    else invalidate(c);
    for(auto& t:targets)if(intersects(c,t.rect)){t.valid=false;t.clear_colour=-1;}
}
void graphics_vram_fill(int x,int y,int w,int h,u16 colour){
    graphics_vram_change(x,y,w,h);
    for(auto& t:targets){
        const auto r=t.rect;
        if(t.stamp&&x>=0&&y>=0&&x+w<=1024&&y+h<=512&&x<=r.x&&y<=r.y&&
            x+w>=r.x+r.w&&y+h>=r.y+r.h)t.clear_colour=colour;
    }
}
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS) && defined(NFS4_DIRECT_GXM)
// The first triangle establishes the target and scissor through graphics_draw.
// A preview layer has no world depth, sprite, cutout or road transform.
// A changed view, HUD, mask or dynamic material uses the regular path.
bool graphics_preview(const Vertex* v,const Style& s,const direct::PreviewFace::Layer& layer){
    const auto* t=recent_target.target;
    if(!t||!mesh_available||Display_RaceActive||t->wide||!t->valid||!t->dirty||
       recent_target.stamp!=stamp||t->scene!=scene||!bound||bound!=t->image||
       camera_start||t->layout!=2||drawing_hud()||s.fade||s.set||s.check||
       s.horizon_left||s.horizon_right||race_scene_effect_packet(0))return false;
    const Rect requested{s.l,s.t,s.r-s.l+1,s.b-s.t+1};
    if(!same(recent_target.clip,requested)||!same(t->guest_clip,requested))return false;
    ScopedPhase timing(Phase::Geometry);
    ++submitted;
    if(t->native_clip.w<=0||t->native_clip.h<=0)return true;
    const bool reflection=s.preview_reflection;
    const auto a=nfs4::graphics::PreviewMaterial::resolve(layer,s.semi,reflection,true);
    const bool point=(a.blend==1||a.blend==3)&&
#ifdef NFS4_INDEPENDENT_SIM
        pipeline::model_frame();
#else
        Display_MenuModelFrame;
#endif
    for(int pass=a.two?1:0;pass<=(a.two?2:0);++pass){
        Key key{a.page,a.clut,a.l,a.t,a.r,a.b,s.um,s.vm,s.uo,s.vo,pass,a.blend};
        const auto material=page_image(key,nullptr,0,{},reflection,reflection);
        if(!material.visible)continue;
        auto mode=pass==2?SDL_BLENDMODE_ADD:SDL_BLENDMODE_BLEND;
        if(pass==2&&a.blend==2)mode=static_cast<SDL_BlendMode>(mesh::subtract_blend);
        if(!s.semi&&material.opaque)mode=SDL_BLENDMODE_NONE;
        ScopedPhase packing(Phase::Vertices);
        preparation.emplace([&](MeshPacket& p){
            std::copy_n(v,3,p.points);
            p.state={material.texture,mode,t->native_clip,0,0,true,false,false};
            p.state.page=material.page;p.state.sampling=scene_filter(point);
            p.view=t->rect;p.region=material.region;p.uv={a.l,a.t,a.r-a.l+1,a.b-a.t+1};
            p.fit=1.f;p.offset=0.f;p.xscale=t->xscale;p.yscale=t->yscale;
            p.texture_scale=atlas_uv;p.n=3;p.textured=true;p.raw=p.sprite=p.local=false;p.alpha=255;
        });
    }
    return true;
}
// A prepared strip has a fixed four-corner layout, byte UVs and no owner.
// Only reuse a live camera target. Changes to the clip, texture window or
// depth convention must go through graphics_draw before another fast draw.
bool graphics_tyre(const Vertex (&v)[4],const Style& s){
    const auto* t=recent_target.target;
    if(!t||!mesh_available||recent_target.stamp!=stamp||t->scene!=scene||!t->valid||
       !t->wide||!t->dirty||!bound||bound!=t->image||camera_start||t->layout!=2||
       drawing_hud()||s.fade||s.set||s.check||s.um||s.vm||s.uo||s.vo||
       s.horizon_left||s.horizon_right||race_scene_effect_packet(0))return false;
    const Rect request{s.l,s.t,s.r-s.l+1,s.b-s.t+1};
    if(!same(recent_target.clip,request)||!same(t->guest_clip,request))return false;
    int l=255,r=0,top=255,b=0;
    for(const auto& a:v){
        if(!a.decal||!(a.inv_depth>0))return false;
        l=std::min(l,int(a.u));r=std::max(r,int(a.u));
        top=std::min(top,int(a.v));b=std::max(b,int(a.v));
    }
    ++submitted;
    if(t->native_clip.w<=0||t->native_clip.h<=0)return true;
    l&=~15;top&=~15;r|=15;b|=15;
    const int blend=(s.page>>5)&3;
    const unsigned palette=((s.page>>7)&3)>=2?0u:s.clut&0x7fffu;
    for(int pass=blend?1:0;pass<=(blend?2:0);++pass){
        const auto m=page_image({s.page&0x19f,palette,l,top,r,b,0,0,0,0,pass,blend},
                                nullptr,0,{},true,false);
        if(!m.visible)continue;
        auto mode=pass==2?SDL_BLENDMODE_ADD:SDL_BLENDMODE_BLEND;
        if(pass==2&&blend==2)mode=static_cast<SDL_BlendMode>(mesh::subtract_blend);
        preparation.emplace([&](MeshPacket& p){
            std::copy_n(v,4,p.points);
            p.state={m.texture,mode,t->native_clip,0,0,true,true,false,0,true,false};
            p.state.page=m.page;p.state.sampling=scene_filter(false);
            p.view=t->rect;p.region=m.region;p.uv={l,top,r-l+1,b-top+1};
            p.fit=1.f;p.offset=0.f;p.xscale=t->xscale;p.yscale=t->yscale;
            p.texture_scale=atlas_uv;p.n=4;p.textured=p.local=true;p.raw=p.sprite=false;p.alpha=255;
        });
    }
    return true;
}
// Untextured light fans and rain lines share a live camera clip. Only
// accept a draw that needs no target, atlas, stencil or viewport update.
// The worker sees immutable inputs only. It can prepare this primitive
// in exactly the same queue position as a regular graphics_draw.
bool graphics_light(const Vertex* v,unsigned n,const Style& s){
    const auto* t=recent_target.target;
    if(!t||!mesh_available||recent_target.stamp!=stamp||t->scene!=scene||!t->valid||
       !t->wide||!t->dirty||!bound||bound!=t->image||camera_start||t->layout!=2||
       s.r<s.l||s.b<s.t||n<2||n>4||drawing_hud()||race_scene_effect_packet(0))return false;
    const Rect requested{s.l,s.t,s.r-s.l+1,s.b-s.t+1};
    if(!same(recent_target.clip,requested)||!same(t->guest_clip,requested))return false;
    const unsigned blend=(s.page>>5)&3;
    if(n==2&&blend==1&&v[0].x+s.ox==v[1].x+s.ox&&v[0].y+s.oy==v[1].y+s.oy&&
       v[0].r==0&&v[0].g==0&&v[0].b==0)return true;
    if(n>=3)for(unsigned i=0;i<n;++i)if(v[i].owner||v[i].decal)return false;
    ++submitted;
    if(t->native_clip.w<=0||t->native_clip.h<=0)return true;
    const auto mode=blend==2?static_cast<SDL_BlendMode>(mesh::subtract_blend):
                    blend?SDL_BLENDMODE_ADD:SDL_BLENDMODE_BLEND;
    preparation.emplace([&](MeshPacket& p){
        std::copy_n(v,n,p.points);
        const bool depth=std::all_of(v,v+n,[](const Vertex& p){return p.inv_depth>0;});
        p.state={solid_white,mode,t->native_clip,0,0,true,depth,false};
        p.view=t->rect;
        // Untextured packets use the two unused UV origins for the offset.
        p.uv={s.ox,s.oy,0,0};
        p.fit=1.f;p.offset=0.f;p.xscale=t->xscale;p.yscale=t->yscale;
        p.n=n;p.textured=p.raw=p.sprite=false;p.local=true;
        p.alpha=blend==0?128:blend==3?64:255;
    });
    return true;
}
#endif
bool graphics_draw(const Vertex *v,int count,const Style& s,u32 command,bool sprite){
    ScopedPhase timing(Phase::Geometry);
#ifndef NFS4_DIRECT_DRAWS
    if(video24)return false;
#endif
    if(!gpu||s.r<s.l||s.b<s.t)return false;
    // Draw the gauge around the gear sprite, not through it. A bilinear
    // sampler otherwise mixes the hole with a translucent background on
    // both sides, leaving a one-pixel outline. The four disjoint regions
    // use the same pixel boundaries as the digit and their own clamp UVs.
    const bool gauge=!s.ui_atlas&&sprite&&count==4&&hud_inset.address&&
                     (command&0x1ffffc)==hud_inset.address;
    if(gauge&&v[0].u<hud_inset.l&&v[0].v<hud_inset.t&&
       v[3].u>hud_inset.r&&v[3].v>hud_inset.b&&
       v[3].x-v[0].x==v[3].u-v[0].u&&v[3].y-v[0].y==v[3].v-v[0].v){
        const auto& a=hud_inset;
        const auto region=[&](float l,float t,float r,float b){
            Vertex part[4];
            for(int i=0;i<4;++i){
                part[i]=v[i];
                part[i].u=(i&1)?r:l;
                part[i].v=(i&2)?b:t;
                part[i].x=v[0].x+(part[i].u-v[0].u);
                part[i].y=v[0].y+(part[i].v-v[0].v);
            }
            return graphics_draw(part,4,s,command,true);
        };
        return region(v[0].u,v[0].v,v[3].u,a.t)&&region(v[0].u,a.b,v[3].u,v[3].v)&&
               region(v[0].u,a.t,a.l,a.b)&&region(a.r,a.t,v[3].u,a.b);
    }
    // A particle reset has identical integer endpoints. Expanding the
    // gradient to a capped GXM strip would flash a bright one-pixel dot.
    if(count==2&&s.semi&&((s.page>>5)&3)==1&&v[0].x==v[1].x&&v[0].y==v[1].y&&
       v[0].r==0&&v[0].g==0&&v[0].b==0)return true;
    Rect requested{s.l,s.t,s.r-s.l+1,s.b-s.t+1};
    Target *best=nullptr;
#ifdef NFS4_DIRECT_DRAWS
    // Consecutive weather particles, lights and tyre segments usually draw
    // into one clip. Every target selection or reassignment bumps stamp.
    // Only cache the lookup. Depth, validity, layout and camera remain live.
    if(recent_target.stamp==stamp && same(requested,recent_target.clip))best=recent_target.target;
    if(!best)
#endif
    for(auto& t:targets){if(!t.stamp)continue;auto a=t.rect;
        bool inside=s.l>=a.x&&s.t>=a.y&&s.r<a.x+a.w&&s.b<a.y+a.h;
        bool covers=s.l<=a.x&&s.t<=a.y&&s.r>=a.x+a.w-1&&s.b>=a.y+a.h-1&&s.r-s.l+1-a.w<=64&&s.b-s.t+1-a.h<=32;
        if((inside||covers)&&(!best||t.stamp>best->stamp))best=&t;
    }
    if(!best){++guest_count;return false;}
#ifdef NFS4_DIRECT_DRAWS
    recent_target={best,stamp,requested};
#endif
    auto vp=best->rect;
    // Rasterize a 4:3 menu once at its final horizontal pixel pitch.
    const int content_width=Display_RaceActive?W:menu_width;
    if(best->wide!=Display_RaceActive){
        best->valid=false;best->layout=-10;
    }
    best->xscale=float(content_width)/vp.w;
    ensure_surface(*best,Display_RaceActive);
    target(best->image);
    if(!best->valid||best->scene!=scene||camera_start){
        // All depth consumers of the previous camera have been submitted.
        // Retain colour (including the other half of a split-screen frame).
        submit_geometry();
        best->fresh_depth=true;
        camera_start=false;
    }
    if(!best->valid){
        submit_geometry();clip({0,0,W,H});
        if(best->clear_colour>=0){
            const u32 rgba=rgb(u16(best->clear_colour));
            SDL_SetRenderDrawColor(gpu,u8(rgba),u8(rgba>>8),u8(rgba>>16),255);
            check(SDL_RenderClear(gpu)==0,"GXM framebuffer fill");
        }else guest_blit(vp,false,{0,0,Display_RaceActive?best->width:content_width,H});
        best->valid=true;
    }
    best->dirty=true;best->wide=Display_RaceActive;best->scene=scene;
    const bool hud=s.ui_atlas||drawing_hud();
#if defined(__vita__) && defined(NFS4_DIRECT_GXM)
    if(mesh_available&&!hud&&!s.fade&&race_scene_effect_packet(command)){
        auto& effect=race_effects.emplace_back();
        std::copy_n(v,count,effect.points);
        effect.style=s;
        effect.command=command;
        effect.count=count;
        effect.sprite=sprite;
        return true;
    }
#endif
    ++submitted;
    int layout=best->wide&&hud?(s.anchor==2?hud_side(command):s.anchor):2;
    if(layout!=2&&!prefs.wide_hud)layout=0;
    constexpr float fitted=(4.f/3)/(float(W)/H);
    const float fit=layout==2?1.f:fitted;
    float offset=layout==2?0.f:(1-fit)*vp.w*.5f*(1+layout);
    auto xx=[&](float x){return ((x-vp.x)*fit+offset)*best->xscale;};
    auto yy=[&](float y){return (y-vp.y)*best->yscale;};
    if(layout!=best->layout||!same(requested,best->guest_clip)){
        int left=std::max(0,int(std::floor(xx(s.l)))),top=std::max(0,int(std::floor(yy(s.t))));
        int right=std::min(content_width,int(std::ceil(xx(s.r+1)))),bottom=std::min(H,int(std::ceil(yy(s.b+1))));
        best->native_clip={left,top,right-left,bottom-top};
        best->layout=layout;best->guest_clip=requested;
    }
    Rect scissor=best->native_clip;
    if(scissor.w<=0||scissor.h<=0)return true;
#ifdef NFS4_DIRECT_GXM
    if(mesh_available&&best->wide){
        // All vertices lie in the same positive-W half space. An entire
        // primitive beyond one clip edge cannot affect colour, depth or stencil.
        // Keep a two-pixel guard for line caps and rasterisation rounding.
        const float left=scissor.x-2.f,right=scissor.x+scissor.w+2.f;
        const float top=scissor.y-2.f,bottom=scissor.y+scissor.h+2.f;
        unsigned outside=15;
        for(int i=0;outside&&i<count;++i){
            const float x=xx(v[i].x),y=yy(v[i].y);
            outside&=unsigned(x<left)|(unsigned(x>right)<<1)|(unsigned(y<top)<<2)|(unsigned(y>bottom)<<3);
        }
        if(outside)return true;
    }
#endif
#ifdef NFS4_DIRECT_DRAWS
    if(s.ui_atlas){
        const int size=direct::ui::atlas_size(s.ui_atlas);
        if(!size||count!=4)return false;
        SDL_Texture* image=s.ui_atlas==1?ui_texture<1>():ui_texture<2>();
        const float inv=1.f/size;
#ifdef NFS4_DIRECT_GXM
        if(mesh_available){
            preparation.emplace([&](MeshPacket& packet){
                std::copy_n(v,4,packet.points);
                packet.state={image,SDL_BLENDMODE_BLEND,scissor,0,0,true};
                packet.view=vp;packet.uv={0,0,size,size};
                // prepare_vertices adds one texel for guest-page gutters.
                // UI vertices already address the interior of their cell.
                packet.region={-1,-1,size,size};
                packet.fit=fit;packet.offset=offset;packet.xscale=best->xscale;packet.yscale=best->yscale;
                packet.texture_scale=inv;
                packet.n=4;packet.textured=true;packet.raw=s.raw;
                packet.sprite=true;packet.local=false;packet.alpha=255;
            });
            return true;
        }
        preparation.drain();
#endif
        const auto first=vertices.size();
        auto tint=[&](float c){return u8(s.raw?255.f:std::clamp(c*255.f/128,0.f,255.f));};
        for(int i:{0,1,2,2,1,3}){
            const auto& p=v[i];
            vertices.push_back({{xx(p.x),yy(p.y)},{tint(p.r),tint(p.g),tint(p.b),255},
                                {p.u*inv,p.v*inv}});
        }
        append_batch({image,SDL_BLENDMODE_BLEND,scissor,first,6});
        return true;
    }
#endif
    float u0=v[0].u,u1=u0,v0=v[0].v,v1=v0;
    // Untextured GXM primitives always sample solid_white at white_uv.
    if(s.tex)for(int i=1;i<count;++i){u0=std::min(u0,v[i].u);u1=std::max(u1,v[i].u);v0=std::min(v0,v[i].v);v1=std::max(v1,v[i].v);}
    // Clamp the bilinear footprint inside the tile, excluding the
    // half-texel endpoints of menu and HUD tiles, including flipped UVs.
    if(s.tex&&!sprite&&(!best->wide||hud)&&count==4){
        if(u1>u0){u0=std::ceil(u0);u1=std::floor(u1);}
        if(v1>v0){v0=std::ceil(v0);v1=std::floor(v1);}
    }
    int l=int(u0),t=int(v0),r=std::max(l,int(u1)-(sprite?1:0)),b=std::max(t,int(v1)-(sprite?1:0)),tw=r-l+1,th=b-t+1;
    if(tw>512||th>512)return false;
    Cutout cut=gauge&&l<hud_inset.r&&t<hud_inset.b&&r>=hud_inset.l&&b>=hud_inset.t
        ?hud_inset:Cutout{};
    // Polygon UVs hit texel centres at both bounds. A resident page can be shared
    // across mesh triangles. Edge-addressed sprites retain their clamped images.
    Material horizon{};
#ifdef NFS4_DIRECT_GXM
    // Indexed horizon panels use the live sky palette. The raw PSH atlas
    // predates the palette selected for this weather and time of day.
    if(mesh_available&&s.tex&&((s.page>>7)&3)==2&&best->wide&&!hud&&!s.semi&&!sprite&&!s.fade&&!cut.address&&
       !s.um&&!s.vm&&(s.horizon||race_scene_horizon_packet(command)))
        horizon=scene_horizon_material(s.page,l,t,r,b);
#endif
    // The preview reflection UVs move every frame. Decoding the bounding
    // rectangle of each triangle exhausts the atlas. Reuse aligned tiles of
    // the same live page, palette, window and pass. Keep the original UVs,
    // filtering, alpha and glint order, including at texture-window seams.
    const bool reflection=!best->wide && s.preview_reflection;
    const bool share=s.tex&&!s.horizon_left&&!s.horizon_right&&!horizon.texture&&(best->wide||reflection)&&!hud&&!sprite&&!s.fade&&!cut.address&&
                     l>=0&&r<256&&t>=0&&b<256;
    if(share){
        const int mask=reflection?63:15;
        l&=~mask;t&=~mask;r|=mask;b|=mask;tw=r-l+1;th=b-t+1;
    }
    const int blend=s.semi?int((s.page>>5)&3):-1;
    const bool preview=!best->wide&&!hud&&s.tex&&!sprite&&count==3&&
#ifdef NFS4_INDEPENDENT_SIM
        pipeline::model_frame();
#else
        Display_MenuModelFrame;
#endif
    const bool world=(best->wide&&!hud)||preview;
    const auto sampling=world?scene_filter(preview&&(blend==1||blend==3)):
                              prefs.smooth_ui?Sampling::Default:Sampling::Point;
    bool use_mesh=false;
#ifdef NFS4_DIRECT_GXM
#ifdef NFS4_DIRECT_DRAWS
    use_mesh=mesh_available;
#else
    use_mesh=mesh_available&&best->wide;
#endif
#endif
    const float uv_scale_x=use_mesh?1.f:1.f/tw,uv_scale_y=use_mesh?1.f:1.f/th;
    PerspectiveVertex pts[4]{};
    if(!use_mesh)for(int i=0;i<count;++i){
        auto& p=pts[i];p.v.position={xx(v[i].x),yy(v[i].y)};p.q=v[i].q;
        auto c=[&](float val){return u8(std::clamp(s.tex?(s.raw?255.f:val*255.f/128):val,0.f,255.f));};
        p.v.color={c(v[i].r),c(v[i].g),c(v[i].b),u8(!s.tex&&blend==0?128:!s.tex&&blend==3?64:255)};
        p.v.tex_coord={(v[i].u-l+(sprite?0.f:.5f))*uv_scale_x,(v[i].v-t+(sprite?0.f:.5f))*uv_scale_y};
    }
    if(count==2&&!use_mesh){
        submit_geometry();clip(scissor);
        SDL_SetRenderDrawBlendMode(gpu,s.semi?SDL_BLENDMODE_BLEND:SDL_BLENDMODE_NONE);auto c=pts[0].v.color;
        SDL_SetRenderDrawColor(gpu,c.r,c.g,c.b,c.a);SDL_RenderDrawLineF(gpu,pts[0].v.position.x,pts[0].v.position.y,pts[1].v.position.x,pts[1].v.position.y);return true;
    }
    bool direct=false,depth=false,write_depth=false,decal=false,cutout_depth=false;
    unsigned owner=0;
#ifdef NFS4_DIRECT_GXM
    direct=use_mesh;
    depth=direct&&count>=2&&!hud&&!sprite&&!s.fade&&!cut.address&&
          std::all_of(v,v+count,[](const Vertex& p){return p.inv_depth>0;});
    if(depth){
        if(std::all_of(v,v+count,[&](const Vertex& p){return p.owner==v[0].owner;}))owner=stencil_id(v[0].owner);
        decal=std::all_of(v,v+count,[](const Vertex& p){return p.decal;});
    }
    write_depth=depth&&count>=3&&!s.semi&&!s.check&&!s.set;
#endif
    if(!direct){
        sdl_polygon.clear();emit(pts[0],pts[1],pts[2],tw,th,s.tex?7:0);
        if(count==4)emit(pts[2],pts[1],pts[3],tw,th,s.tex?7:0);
    }
    bool subtractive=false;
#ifdef NFS4_DIRECT_GXM
    subtractive=direct&&blend==2;
#endif
    bool two=s.tex&&(blend==1||blend==3||subtractive);
    for(int pass=two?1:0;pass<=(two?2:0);++pass){
        auto mode=(pass==2||(!s.tex&&(blend==1||blend==3)))?SDL_BLENDMODE_ADD:SDL_BLENDMODE_BLEND;
#ifdef NFS4_DIRECT_GXM
        if(subtractive&&(pass==2||!s.tex))mode=static_cast<SDL_BlendMode>(mesh::subtract_blend);
#endif
        Material material=horizon;
        if(s.tex&&!material.texture)material=page_image({s.page&0x19f,((s.page>>7)&3)>=2?0u:s.clut&0x7fffu,
            l,t,r,b,s.um,s.vm,s.uo,s.vo,pass,blend,s.horizon_left,s.horizon_right},s.fade,s.weight,cut,share,reflection);
        else if(!s.semi)mode=SDL_BLENDMODE_NONE;
        if(!material.visible)continue;
        size_t start=0,amount=0;
#ifdef NFS4_DIRECT_GXM
        cutout_depth=write_depth&&s.tex&&!material.opaque&&(s.um||s.vm||
              !opaque_page_region(s.page,s.clut,int(u0),int(v0),int(u1),int(v1)));
        if(direct){
            ScopedPhase packing(Phase::Vertices);
            if(!s.semi&&s.tex&&material.opaque)mode=SDL_BLENDMODE_NONE;
            if(!s.tex)material.texture=solid_white;
            preparation.emplace([&](MeshPacket& packet){
                std::copy_n(v,count,packet.points);
                packet.state={material.texture,mode,scissor,0,0,true,depth,write_depth,owner,decal,cutout_depth};
                packet.state.page=material.page;
                if(s.tex&&!s.fade)packet.state.sampling=sampling;
                if(mesh::road_available()&&depth&&s.tex&&!owner&&!decal){
                    packet.grid={};
                    const auto* basis=road_mesh_lookup(command,v,count,s.ox,s.oy,packet.grid);
                    const bool full=scissor.x==0&&scissor.y==0&&scissor.w==W&&scissor.h==H;
                    const RoadProjection* projection=basis;
                    if(!projection&&count==4)
                        projection=direct_road_lookup(command,v,s.ox,s.oy,packet.grid,packet.camera);
                    if(projection&&(full||std::all_of(v,v+count,[&](const Vertex& p){
                        const float x=xx(p.x),y=yy(p.y);
                        return x>=scissor.x&&x<=scissor.x+scissor.w&&y>=scissor.y&&y<=scissor.y+scissor.h;
                    }))){
                        const float ax=2.f/W*best->xscale*fit,ay=-2.f/H*best->yscale;
                        packet.state.road_basis=road_uniform(*projection,ax,2.f/W*xx(float(s.ox))-1,
                                                              ay,1.f-2.f/H*yy(float(s.oy)));
                        if(basis){for(int i=0;i<count;++i)packet.camera[i]=basis->camera[packet.grid[i]];}
                        else ++direct_road_draws;
                        ++road_draws;
                    }
                }
                packet.view=vp;packet.uv={l,t,tw,th};packet.region=material.region;
                packet.fit=fit;packet.offset=offset;packet.xscale=best->xscale;packet.yscale=best->yscale;
                packet.texture_scale=horizon.texture?1.f/atlas_size:atlas_uv;
                packet.n=count;packet.textured=s.tex;packet.raw=s.raw;packet.sprite=sprite;packet.local=false;
                packet.alpha=!s.tex&&blend==0?128:!s.tex&&blend==3?64:255;
            });
            continue;
        }else
#endif
        {
#ifdef NFS4_DIRECT_GXM
            preparation.drain();
#endif
            start=vertices.size();amount=sdl_polygon.size();
            vertices.insert(vertices.end(),sdl_polygon.begin(),sdl_polygon.end());
            if(material.texture){
                const auto& rect=material.region;
                for(size_t i=start;i<vertices.size();++i){
                    auto& uv=vertices[i].tex_coord;
                    uv.x=(rect.x+1+std::clamp(uv.x,0.f,1.f)*tw)*atlas_uv;
                    uv.y=(rect.y+1+std::clamp(uv.y,0.f,1.f)*th)*atlas_uv;
                }
            }
        }
        Batch batch{material.texture,mode,scissor,start,amount,direct,depth,write_depth,owner,decal,cutout_depth};
        if(s.tex&&!s.fade)batch.sampling=sampling;
        append_batch(batch);
    }
    return true;
}
static void display_surface(Target* t,u32* capture){
    target(nullptr);clip({0,0,W,H});
#if defined(__vita__) && defined(NFS4_DIRECT_GXM) && !defined(NFS4_DIRECT_DRAWS)
    if(profile_gpu){
        log_line("GXM completion scene %u, mesh passes %u, end through finish %.3f ms",t->scene,gpu_probe_passes,gpu_probe_us/1000.);
        profile_gpu=false;
    }
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    if(Display_RaceActive&&t&&t->wide&&t->scene!=last_scene&&full_race_test()&&!complete_race.sealed)
        frame_probe::screen(t->scene);
#endif
    const bool wide=t&&t->wide;
    const int w=prefs.use_full_width(wide,video24)?W:menu_width;
    SDL_Rect dest{(W-w)/2,0,w,H},source{0,0,wide?t->width:menu_width,H};
    if(w<W){SDL_SetRenderDrawColor(gpu,0,0,0,255);SDL_RenderClear(gpu);}
    if(t){
        SDL_SetTextureScaleMode(t->image,wide||prefs.smooth_ui?SDL_ScaleModeLinear:SDL_ScaleModeNearest);
        SDL_SetTextureBlendMode(t->image,SDL_BLENDMODE_NONE);
        SDL_RenderCopy(gpu,t->image,&source,&dest);
    }
    else guest_blit(display,video24,dest);
#ifndef __vita__
    if(capture)check(SDL_RenderReadPixels(gpu,nullptr,SDL_PIXELFORMAT_ABGR8888,capture,W*4)==0,"SDL scene readback");
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    if(front_profile::mode&&!Display_RaceActive){
        static unsigned calls=0,uploads=0,texels=0;
        const unsigned frame=direct_frame_number();
        if(front_profile::model_us && (frame%12==0 || front_profile::view_us>15000))
            log_line("Preview %u model %u view %u submit %u draws %u uploads %u pixels %u",
                     frame,front_profile::model_us,front_profile::view_us,front_profile::submit_us,
                     mesh_calls-calls,material_uploads-uploads,material_pixels-texels);
#ifdef NFS4_INDEPENDENT_SIM
        if(prepared_us){
            log_line("Materials %u time %u uploads %u",frame,prepared_us,prepared_uploads);
            prepared_us=0;
        }
#endif
        calls=mesh_calls;uploads=material_uploads;texels=material_pixels;
        front_profile::model_us=front_profile::view_us=front_profile::submit_us=0;
        frame_probe::front_begin(frame,video24?24:t?1:0);
    }
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    issues::overlay(gpu,t?t->scene:0,t&&t->wide,video24);
#endif
    SDL_RenderPresent(gpu);
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    if(front_profile::mode)frame_probe::front_done();
    issues::presented(gpu,t?t->scene:0,t&&t->wide,video24);
#endif
#ifdef __vita__
    if(capture){
        sceGxmDisplayQueueFinish();sceDisplayWaitVblankStart();SceDisplayFrameBuf fb{};fb.size=sizeof(fb);
        check(sceDisplayGetFrameBuf(&fb,SCE_DISPLAY_SETBUF_IMMEDIATE)>=0&&fb.base&&fb.width==W&&fb.height==H,"GXM display readback");
        for(int y=0;y<H;++y)std::memcpy(capture+y*W,static_cast<u32*>(fb.base)+y*fb.pitch,W*4);
        log_line("Captured scene %u, source %s, destination %d x %d",t?t->scene:0,
                 t&&t->wide?"native world":"4:3 content",dest.w,dest.h);
    }
    #endif
#ifdef __vita__
    if(!Display_RaceActive && race_timings.last)race_timings={};
#endif
    if(Display_RaceActive){
        ++presented;
        const bool distinct=t&&t->wide&&t->scene!=last_scene;
        if(distinct){++rendered;last_scene=t->scene;}
        #ifdef __vita__
        uint64_t now=sceKernelGetProcessTimeWide();
        if(distinct&&full_race_test()&&!complete_race.sealed){
            const unsigned tick=sceDisplayGetVcount();
            complete_race.observe(now,tick,t->scene);
#ifdef NFS4_DIRECT_DRAWS
            frame_probe::complete(u32(now),tick);
            if(complete_race.sealed)frame_probe::finish(t->scene);
#endif
        }
        if(distinct&&t->scene>=470&&race_test_enabled()&&!complete_race.sealed){
#ifdef NFS4_DIRECT_GXM
            measure_cpu();
#endif
            race_timings.observe(now,sceDisplayGetVcount());
        }
#else
        uint64_t now=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
        if(!interval)interval=now;
        if(now-interval>=5000000){
            log_line("Race %.3f s: %u distinct native scenes, %u presents, %u GXM / %u guest primitives",double(now-interval)/1000000,rendered,presented,submitted,guest_count);
#ifdef __vita__
            // A system profile can change during play. Pair the observed
            // clocks with each race window instead of assuming boot values.
            log_line("Race clocks MHz: CPU %d GPU %d bus %d crossbar %d scene %u",
                     scePowerGetArmClockFrequency(),scePowerGetGpuClockFrequency(),
                     scePowerGetBusClockFrequency(),scePowerGetGpuXbarClockFrequency(),last_scene);
#endif
#ifdef NFS4_DIRECT_GXM
            log_line("Weighted road draws %u",road_draws);
            log_line("Direct road quads %u",direct_road_draws);
            log_line("Indexed road: %u references, %u GPU vertices",road_indices,road_vertices);
            road_draws=direct_road_draws=road_indices=road_vertices=0;
            if(race_test_resident_indices()){
                resident_road_indices.report("road");
                resident_car_indices.report("cars");
            }
#endif
            log_line("Resident material subregions %u",subimage_hits);subimage_hits=0;
            log_line("Material uploads %u, texels %u, retained %u, atlas releases %u",material_uploads,material_pixels,reused,evictions);reused=evictions=0;
            log_line("Geometry passes %u, mesh batches %u, SDL batches %u",mesh_passes,mesh_calls,sdl_calls);
            mesh_passes=mesh_calls=sdl_calls=0;
            report_race_profile();
            interval=now;rendered=presented=submitted=guest_count=material_uploads=material_pixels=0;
        }
    }
}
bool graphics_present(u32 *capture){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    if(!gpu)return false;
    ScopedPhase timing(Phase::Present);
    Target *t=nullptr;
    for(auto& e:targets)if(!video24&&e.valid&&same(e.rect,display))t=&e;
    static Target *shown=nullptr;
    if(Display_RaceActive&&t&&t==shown&&!t->dirty&&!capture)return true;
    shown=t;if(t)t->dirty=false;
#if defined(__vita__) && defined(NFS4_DIRECT_GXM) && !defined(NFS4_DIRECT_DRAWS)
    // Isolate the last mesh submission in sparse moving frames, before the
    // cadence windows. Do not count the SDL display or its vblank wait.
    profile_gpu=Display_RaceActive&&t&&t->wide&&t->scene>=260&&t->scene<380&&t->scene%10==0&&race_test_enabled()&&!full_race_test();
    if(profile_gpu){gpu_probe_us=0;gpu_probe_passes=0;}
#endif
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    // The first swap precedes mesh submission and cold material uploads.
    // Leave the loading image up until the next surface is ready. Keep a
    // private copy because the game may reuse either draw target meanwhile.
    // VSync and PutDispEnv can submit the same scene twice (first the
    // overlay, then its camera). Keep the most complete version until a
    // distinct race scene is available, even if the displayed rect changes.
    if(opening.valid&&Display_RaceActive&&!capture&&(!t||!t->wide||!t->scene))return true;
    if(Display_RaceActive&&!capture&&t&&t->wide&&t->scene&&
       (prime_display||(opening.valid&&opening.scene==t->scene))){
        prime_display=false;
        if(!opening.image)opening.image=SDL_CreateTexture(gpu,SDL_PIXELFORMAT_ABGR8888,
                                                          SDL_TEXTUREACCESS_TARGET,W,H);
        if(opening.image){
            target(opening.image);clip({0,0,W,H});
            SDL_SetTextureBlendMode(t->image,SDL_BLENDMODE_NONE);
            check(SDL_RenderCopy(gpu,t->image,nullptr,nullptr)==0,"GXM opening surface");
            target(nullptr);
            opening.valid=opening.wide=true;opening.scene=t->scene;
            frame_probe::stage(t->scene);
            return true;
        }
    }
    if(opening.valid){
        display_surface(&opening,nullptr);
        opening.valid=false;
    }
#endif
    display_surface(t,capture);
    return true;
}
}
#endif
