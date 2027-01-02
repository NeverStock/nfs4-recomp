#include "game.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#endif
#ifdef NFS4_DIRECT_DRAWS
#include "direct_commands.hpp"
#include "frontend_profile.hpp"
#include "draw_sort.hpp"
#include "platform.hpp"
#include "race_scene.hpp"
#include "ground_effects.hpp"
#include <vector>
#ifdef __SWITCH__
#include <chrono>
#endif

namespace nfs4vita {
void graphics_target(int,int,int,int);
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
bool stage_race_camera(int view,Memory&,unsigned effects,unsigned triangles);
void finish_race_camera(bool complete);
#endif
#if defined(__vita__) || defined(__SWITCH__)
void graphics_finish_camera_draws();
#endif
#ifdef __SWITCH__
void switch_record_effects(double ms);
#endif
#ifdef __vita__
bool graphics_light(const Vertex*,unsigned,const Style&);
bool graphics_tyre(const Vertex (&)[4],const Style&);
bool graphics_preview(const Vertex*,const Style&,const direct::PreviewFace::Layer&);
#endif
namespace direct {
bool Capturing=false,horizon=false;
int anchor=0;
u32 watch_first=~0u,watch_limit=0;
namespace {
constexpr u32 mask=0x1ffffc;
constexpr u32 face_key=1u<<31;
constexpr u32 tyre_key=1u<<30;
struct Pass {
    u32 base=0,count=0;
    unsigned effects_in_view=0,triangles=0;
    bool owned=false,ready=false;
    Style env{};
    std::vector<Draw> draws;
    std::vector<PreviewFace> faces;
    std::vector<TyreQuad> tyres;
    std::vector<Key> keys;
    void reset(u32 start=0,u32 length=0){
        base=start&mask;count=length;owned=ready=false;
        draws.clear();faces.clear();tyres.clear();keys.clear();effects_in_view=triangles=0;
    }
    void add(u32 z,const Draw& d,bool after,bool sky){
        keys.push_back({z,(u32(draws.size())<<1)|u32(after)});
        draws.push_back(d);
        auto& copy=draws.back();
        copy.after=after;copy.state.horizon=sky;
        if(after&&copy.kind==Kind::Geometry){
            ++effects_in_view;
            if(copy.v[0].owner&&copy.count>=3)triangles+=copy.count-2;
        }
    }
    void add(u32 z,const Draw& d){add(z,d,d.after,d.state.horizon);}
    PreviewFace& add_face(u32 z){
        keys.push_back({z,face_key|(u32(faces.size())<<1)});
        return faces.emplace_back();
    }
    void add_tyre(u32 z,const TyreQuad& q){
        keys.push_back({z,tyre_key|(u32(tyres.size())<<1)|1});
        tyres.push_back(q);
        ++effects_in_view;
    }
    void sort(bool group=false){
        // In a mixed pass the storage indices no longer encode tie order.
        // The large-pass radix sort is already stable.
        if((!faces.empty()||!tyres.empty())&&keys.size()<96){
            for(size_t i=1;i<keys.size();++i){
                const auto k=keys[i];
                size_t j=i;
                while(j&&keys[j-1].depth>k.depth){keys[j]=keys[j-1];--j;}
                keys[j]=k;
            }
            return;
        }
        // The next model's subpasses can sort on the producer while the
        // renderer consumes the previous sealed view. Never share workspace.
        static std::vector<Key> scratch[2];
        sort_draws(keys,scratch[group]);
    }
    bool contains(u32 address)const{return ((address-base)>>2)<count;}
};
std::array<Pass,64> views;
#ifdef NFS4_INDEPENDENT_SIM
std::array<Pass,64> sealed_views;
#endif
std::vector<Pass> groups;
Pass* capture=nullptr;
Style current{},viewport{};
u32 arena=0,limit=0,frames=0,submitted=0,offscreen=0,packets=0,orders=0,clears=0,arena_writes=0,order_writes=0;
u32 menu=0,hud=0,effects=0,maps=0,tachs=0,preview=0;
struct Region {u32 start,end;};
std::vector<Region> ranges;
void watch(u32 first,u32 last){
    if(last<=first)return;
    watch_first=std::min(watch_first,first);watch_limit=std::max(watch_limit,last);
}
void watch_pass(u32 base,u32 count){
    if(!count)return;
    base&=mask;
    ranges.push_back({base,base+4*count});
    watch(base,base+4*count);
}
Pass& view(u32 id){
    if(id>=views.size())unavailable("native view id",id);
    return views[id];
}
Style environment(Memory& m,u32 a){
    auto s=[&](int offset){return int(int16_t(m.ReadU16(a+offset)));};
    Style env{};
    env.l=s(0);env.t=s(2);env.r=env.l+s(4)-1;env.b=env.t+s(6)-1;
    env.ox=s(8);env.oy=s(10);
    env.um=(-s(16))&248;env.vm=(-s(18))&248;
    env.uo=s(12)&env.um;env.vo=s(14)&env.vm;
    env.page=(s(20)&0x9ff)|(m.ReadU8(a+22)?512:0);
    env.set=m.ReadU8(a+24)!=0;
    env.clut=m.ReadU32(a+25)&0xffffff;
    return env;
}
Style read_view(Cpu& c,Memory& m,u32 id){
    return environment(m,0x8011ff44+id*0xc8+8+92*m.ReadU32(c.GP+0x1260));
}
void submit(const Draw& d){
    const auto& mat=d.state;
    switch(d.kind){
    case Kind::View:{
        viewport=current=mat;current.set=false;current.clut=0;
        // The game draws the first back buffer before it becomes a display
        // buffer. Register both sizes independently of scan-out.
        const int w=mat.r-mat.l+1,h=mat.b-mat.t+1;
        if((w==320||w==512)&&h==240)graphics_target(mat.l,mat.t,w,h);
        if(mat.set)submit(rectangle(mat.l-mat.ox,mat.t-mat.oy,mat.r+1-mat.ox,mat.b+1-mat.oy,mat.clut));
        return;
    }
    case Kind::Mask:current.set=mat.set;current.check=mat.check;return;
    case Kind::Clip:
        current.l=std::max(viewport.l,mat.l);current.t=std::max(viewport.t,mat.t);
        current.r=std::min(viewport.r,mat.r);current.b=std::min(viewport.b,mat.b);return;
    case Kind::Window:
        current.um=mat.um;current.vm=mat.vm;current.uo=mat.uo;current.vo=mat.vo;
        [[fallthrough]];
    case Kind::Page:current.page=mat.page;return;
    case Kind::Geometry:break;
    }
#ifdef __vita__
    // These draws leave the current texture page unchanged. The worker
    // owns its copy of the vertices before this pass can be reset.
    if(!d.additive&&d.after&&mat.semi&&!mat.tex&&!d.sprite&&!d.identity&&
       Display_RaceActive&&graphics_light(d.v,d.count,current)){
        ++submitted;++effects;
        return;
    }
#endif
    if(mat.tex&&!d.sprite)current.page=(current.page&~511u)|(mat.page&511);
    auto s=current;
    // The lens pass can follow a textured car or a different blend mode.
    // Black edge vertices must contribute zero light, never darken the scene.
    if(d.additive)s.page=(s.page&~0x60u)|0x20u;
    s.tex=mat.tex;s.raw=mat.raw;s.clut=mat.clut;s.semi=mat.semi;
    s.ui_atlas=mat.ui_atlas;
    s.horizon=mat.horizon;s.anchor=d.side;
    s.horizon_left=mat.horizon_left;s.horizon_right=mat.horizon_right;
    s.preview_reflection=mat.preview_reflection;
    Vertex pts[4];
    bool affine=false;
    for(int i=0;i<d.count;++i){
        pts[i]=d.v[i];pts[i].x+=s.ox;pts[i].y+=s.oy;
        affine|=pts[i].q==1;
    }
    // Use the same slope correction as the packet path, before losing q
    // on affine draws. A line has no triangle from which to derive a slope.
    if(d.count>=3&&pts[0].decal)adjust_ground_depth(pts,d.count);
    if(affine)for(int i=0;i<d.count;++i)pts[i].q=1;
    if(s.l>s.r||s.t>s.b)return;
    if(!graphics_draw(pts,d.count,s,d.identity,d.sprite)){
        ++offscreen;report();
        log_line("Unavailable native target %d,%d..%d,%d",s.l,s.t,s.r,s.b);
        unavailable("native render target",d.identity);
    }
    ++submitted;
    if(!Display_RaceActive)++menu;
    if(d.after)++effects;
}
void submit_tyre(const TyreQuad& q,bool hud_view){
    // The page change is observable by subsequent sprites even when the
    // segment is clipped. Keep the exact order of the original state change.
    current.page=(current.page&~511u)|(q.page&511);
    if(current.l>current.r||current.t>current.b)return;
    auto s=current;
    s.tex=s.semi=true;s.raw=false;s.clut=q.clut;s.anchor=2;
    ++submitted;++effects;
    if(!Display_RaceActive)++menu;
    if(!hud_view&&Display_RaceActive&&outside_ground(q.point,s))return;
    Vertex pts[4];
    bool affine=false;
    for(unsigned i=0;i<4;++i){
        auto& v=pts[i];
        v=q.point[i].make();v.x+=s.ox;v.y+=s.oy;
        SetColor(v,q.color[i/2]);
        v.u=u8(q.uv[i]);v.v=u8(q.uv[i]>>8);
        affine|=v.q==1;
    }
#ifdef __vita__
    if(!hud_view&&Display_RaceActive&&!affine&&graphics_tyre(pts,s))return;
#endif
    adjust_ground_depth(pts,4);
    if(affine)for(auto& v:pts)v.q=1;
    if(!graphics_draw(pts,4,s,0,false)){
        ++offscreen;report();unavailable("native tyre target");
    }
}
void start(Cpu& c,Memory& m,u32 id){
    auto& p=view(id);
    p.draws.clear();p.faces.clear();p.tyres.clear();p.keys.clear();
    p.env=read_view(c,m,id);
    capture=&p;Capturing=true;
}
}
void report(){
    log_line("Direct frames=%u draws=%u menu=%u hud=%u map=%u tach=%u preview=%u effects=%u offscreen=%u packets=%u OT=%u clears=%u arenaWrites=%u orderWrites=%u",
             frames,submitted,menu,hud,maps,tachs,preview,effects,offscreen,packets,orders,clears,arena_writes,order_writes);
}
[[noreturn]] void legacy(const char* what,u32 a){
    if(*what=='O')++orders;else ++packets;
    report();unavailable(what,a);
}
void check_write(u32 off,unsigned bytes){
    if(off<limit&&off+bytes>arena){
        log_line("Native arena %08x..%08x bytes %u",arena,limit,bytes);
        ++arena_writes;report();unavailable("native draw arena write",off);
    }
    for(auto r:ranges)if(off<r.end&&off+bytes>r.start){
        ++order_writes;report();unavailable("native order write",off);
    }
}
void watch_arena(u32 start,u32 end){
    arena=start&mask;limit=arena+(end-start);
    watch(arena,limit);
}
void watch_order(u32 base,u32 count){watch_pass(base,count);}
void end_frame(){
    const bool sample=frames==1||frames%120==0;
#ifdef NFS4_INDEPENDENT_SIM
    // Read completed counters at the same retirement boundary as finish_views.
    // Waiting after publication would serialize the new render every 120 frames.
    const bool reported=sample&&(Display_MenuModelFrame||Display_RaceActive);
    if(reported){pipeline::acquire();report();}
    pipeline::finish_views();
#elif defined(__vita__) || defined(__SWITCH__)
    if(Display_RaceActive)graphics_finish_camera_draws();
#endif
    watch_first=~0u;watch_limit=0;arena=limit=0;ranges.clear();
    if(sample){
#ifdef NFS4_INDEPENDENT_SIM
        if(reported)return;
        pipeline::acquire();
#endif
        report();
    }
}
void DiscardNativeDraws(u32 base,u32){++clears;legacy("OT clear",base);}
void CheckFrameBackend(){
    if(capture)unavailable("incomplete native HUD view");
}
void BeginFrame(){anchor=0;horizon=false;}
#ifdef NFS4_INDEPENDENT_SIM
void seal_pass(unsigned id){
    if(id>=views.size())unavailable("Pass id",id);
    std::swap(views[id],sealed_views[id]);
}
#endif
void BeginNativeFrame(){
    ++frames;
    for(auto& p:views)p.reset();
    for(auto& p:groups)p.reset();
}
void PrepareNativePass(u32 id,u32 base,u32 count){
    view(id).reset(base,count);
}
void PrepareNativeSubpass(u32 base,u32 count){
    auto slot=std::find_if(groups.begin(),groups.end(),[&](const Pass& p){return p.base==(base&mask);});
    if(slot==groups.end())slot=std::find_if(groups.begin(),groups.end(),[](const Pass& p){return !p.count;});
    auto& group=slot==groups.end()?groups.emplace_back():*slot;
    group.reset(base,count);
}
static Pass& destination(u32 address){
    for(auto& p:groups)if(p.contains(address))return p;
    for(auto& p:views)if(p.contains(address))return p;
    report();unavailable("unregistered native depth",address);
}
static void insert(u32 address,const Draw& d,bool after,bool sky){
    address&=mask;
    auto& p=destination(address);
    p.add((address-p.base)/4,d,after,sky);
}
// Unowned translucent effects have no vehicle triangles to count. Keep
// the same sort key and horizon pass as queue(), without copying a Draw.
Draw& effect_command(Memory& m,u32 z,bool after){
    const u32 address=capture?0:(m.ReadU32(0x1f800000)+4*z)&mask;
    auto& p=capture?*capture:destination(address);
    if(capture)++hud;
    p.keys.push_back({capture?0u:(address-p.base)/4,(u32(p.draws.size())<<1)|u32(after)});
    auto& d=p.draws.emplace_back();
    d.after=after;d.state.horizon=horizon;d.state.semi=true;
    if(after)++p.effects_in_view;
    return d;
}
void queue_tyre(Memory& m,u32 depth,const TyreQuad& q){
    if(capture){capture->add_tyre(0,q);++hud;return;}
    const u32 address=(m.ReadU32(0x1f800000)+4*depth)&mask;
    auto& p=destination(address);
    p.add_tyre((address-p.base)/4,q);
}
void enqueue(u32 address,const Draw& d){insert(address,d,d.after,d.state.horizon);}
void queue(Memory& m,const Draw& d,u32 depth,bool after){
    if(capture){capture->add(0,d,after,horizon);++hud;}
    else insert(m.ReadU32(0x1f800000)+4*depth,d,after,horizon);
}
void merge_group(u32 base,u32 target){
    for(auto& p:groups)if(p.count&&p.base==(base&mask)){
        p.sort(true);p.count=0;
        if(!p.keys.empty()){
            target&=mask;
            auto& dst=destination(target);
            const u32 z=(target-dst.base)/4;
            for(auto k:p.keys){
                if(k.order&face_key)dst.add_face(z)=p.faces[(k.order^face_key)>>1];
                else if(k.order&tyre_key)dst.add_tyre(z,p.tyres[(k.order^tyre_key)>>1]);
                else dst.add(z,p.draws[k.index()]);
            }
        }
        p.reset();return;
    }
}
PreviewFace& preview_face(u32 base,u32 z,bool reflect){
    const u32 address=(base+4*z)&mask;
    auto& p=destination(address);
    auto& face=p.add_face((address-p.base)/4);
    face.reflect=reflect;
    preview+=reflect?4:1;
    return face;
}
static void submit_face(const PreviewFace& face){
    Vertex pts[3];
    const bool affine=face.points[0].q==1||face.points[1].q==1||face.points[2].q==1;
    for(unsigned i=0;i<3;++i){
        auto& v=pts[i];const auto& p=face.points[i];
        v.x=p.x+current.ox;v.y=p.y+current.oy;v.q=affine?1.f:p.q;
    }
    auto layer=[&](const PreviewFace::Layer& l,bool semi,bool reflection){
        current.page=(current.page&~511u)|(l.page&511);
        if(current.l>current.r||current.t>current.b)return;
        auto s=current;
        s.tex=true;s.raw=false;s.clut=l.palette;s.semi=semi;
        s.horizon=false;s.anchor=2;s.preview_reflection=reflection;
        for(unsigned i=0;i<3;++i){
            SetColor(pts[i],l.color);
            pts[i].u=l.uv[2*i];pts[i].v=l.uv[2*i+1];
        }
#ifdef __vita__
        const bool drawn=graphics_preview(pts,s,l)||graphics_draw(pts,3,s,0,false);
#else
        const bool drawn=graphics_draw(pts,3,s,0,false);
#endif
        if(!drawn){
            ++offscreen;report();unavailable("native preview target");
        }
        ++submitted;++menu;
    };
    auto mode=[](const PreviewFace::Mode& m){
        current.page=m.page;
        if(m.window){current.um=m.um;current.vm=m.vm;current.uo=m.uo;current.vo=m.vo;}
    };
    layer(face.paint,face.semi,false);
    if(face.reflect){
        mode(face.setup);
        layer(face.glint,true,true);
        mode(face.restore);
    }
}
void car_face(Memory& m,u32 base,u32 z,const Draw& source){
    auto d=source;
    d.after=true;
    for(auto& p:groups)if(p.base==(base&mask)&&z<p.count){p.add(z,d);return;}
    queue(m,d,std::min((Gte_Read(17)+Gte_Read(18)+Gte_Read(19))/24,m.ReadU32(0x8013ea98)-3),true);
}
void put_environment(Memory& m,u32 address){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::flush_views();
#endif
    Draw d;d.kind=Kind::View;d.state=environment(m,address);submit(d);
}
bool OwnsView(Memory& m,u32 id){
    if(!Display_RaceActive||!id)return false;
    for(u32 i=0;i<=std::min(1u,m.ReadU32(0x801139e8));++i)
        for(u32 base:{0x8013ec30u,0x8013ec38u,0x8013ec40u})if(id==m.ReadU32(base+i*4)){
            view(id).owned=true;return true;
        }
    return false;
}
void BeginHud(Cpu& c,Memory& m){
    if(view(c.T0).owned&&(c.T0==m.ReadU32(0x8013ec30)||c.T0==m.ReadU32(0x8013ec34)))start(c,m,c.T0);
}
void begin_hud(Cpu& c,Memory& m,u32 id){
    if(id==m.ReadU32(0x8013ec38)||id==m.ReadU32(0x8013ec3c))++maps;else ++tachs;
    start(c,m,id);
}
void finish_hud(){capture->ready=true;capture=nullptr;Capturing=false;}
void QueueViewSetup(Cpu& c,Memory& m){
    auto& p=view(c.A0);
    if(&p==capture){p.env=read_view(c,m,c.A0);finish_hud();return;}
    if(p.count){
        Draw d;d.kind=Kind::View;d.state=read_view(c,m,c.A0);
        p.add(p.count-1,d);
    }
}
void submit_view(u32 id,Memory& m,bool is_hud){
#ifdef __vita__
    front_profile::Timer front_timer(front_profile::view_us);
#endif
#if defined(NFS4_INDEPENDENT_SIM) && defined(__vita__)
    RaceWorkScope timing(RaceWork::CommandList,pipeline::pending());
#else
    RaceWorkScope timing(RaceWork::CommandList);
#endif
#ifdef NFS4_INDEPENDENT_SIM
    auto& p=pipeline::pending()?sealed_views[id]:view(id);
#else
    auto& p=view(id);
#endif
    if(p.owned){
        if(!p.ready)return;
        Draw d;d.kind=Kind::View;d.state=p.env;submit(d);
    }
    p.sort();
    auto draw=[&](bool after){
        for(auto it=p.keys.rbegin();it!=p.keys.rend();++it){
            if(!is_hud&&it->after()!=after)continue;
            if(it->order&face_key)submit_face(p.faces[(it->order^face_key)>>1]);
            else if(it->order&tyre_key)submit_tyre(p.tyres[(it->order^tyre_key)>>1],is_hud);
            else submit(p.draws[it->index()]);
        }
    };
    draw(false);
    if(!is_hud){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
        // Prepare the effects before opening a single-use depth surface.
        // The renderer still emits background, camera and effects in order.
        if(Display_RaceActive&&pipeline::pending()&&
           stage_race_camera(int(id),m,p.effects_in_view,p.triangles)){
            draw(true);
            finish_race_camera(true);
            return;
        }
#endif
        if(Display_RaceActive)submit_race_scene(int(id),m,p.effects_in_view,p.triangles);
#ifdef __SWITCH__
        const auto start=std::chrono::steady_clock::now();
#endif
        draw(true);
#ifdef __SWITCH__
        switch_record_effects(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
#endif
    }
}
void SetNativeAnchor(int side){anchor=side;}
void SetColor(Vertex& v,u32 color){v.r=u8(color);v.g=u8(color>>8);v.b=u8(color>>16);}
}
unsigned direct_frame_number(){return direct::frames;}
bool direct_preview_active(){return direct::preview!=0;}
}
#endif
