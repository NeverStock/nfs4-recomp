#include "game.hpp"
#include "hud.hpp"
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#include "platform.hpp"
#endif
#include "renderer.hpp"
#include "race_scene.hpp"
#include <vector>

namespace nfs4vita {
namespace {
constexpr u32 mask=0x1fffff;
struct Group {u32 start,end;int side;};
std::vector<Group> groups;
u32 group_start=0,sprites=0,flat=0,shaded=0;
bool hud=false,split=false,police=false,packets=false;
int anchor=0;
void select(Cpu& c,Memory& m,u32 view){
    split=m.ReadU32(0x8011486c)>1;
    for(unsigned player=0;player<(split?2u:1u);++player){
        u32 i=4*player;
        if(view==m.ReadU32(c.GP+0x13fc+i) || (split&&view==m.ReadU32(c.GP+0x1404+i))){anchor=1;return;}
        if(view!=m.ReadU32(c.GP+0x13f4+i))continue;
        sprites=m.ReadU32(c.GP+0x18d4+i)&mask;
        if(sprites){
            u32 gauge=sprites+20,digit=sprites+41*20;
            int x=int16_t(m.ReadU16(digit+8))-int16_t(m.ReadU16(gauge+8));
            int y=int16_t(m.ReadU16(digit+10))-int16_t(m.ReadU16(gauge+10));
            int w=m.ReadU16(digit+16),h=m.ReadU16(digit+18);
            if(w&&h&&x>=1&&y>=1 && x+w<m.ReadU16(gauge+16)&&y+h<m.ReadU16(gauge+18)){
                x+=m.ReadU8(gauge+12);y+=m.ReadU8(gauge+13);hud_inset={gauge+4,x,y,x+w,y+h};
            }
        }
        flat=0x13f758+player*7*24;shaded=0x13fa38+player*4*36;
        police=m.ReadU32(c.GP+0x13e0)!=0;packets=true;return;
    }
}
}
Cutout hud_inset{};
bool drawing_hud(){return hud;}
int hud_side(u32 addr){
    if(!packets)return anchor;
    u32 packet=(addr-4)&mask;
    int side=police?-1:split?0:1;
    if(packet-sprites<0x47*20){
        u32 id=(packet-sprites)/20;
        if(!id||(id>=4&&id<=9)||(id>=12&&id<=29))return -1;
        if(id==10||id==11||(id>=30&&id<=36))return side;
        if((id>=37&&id<=40)||(id>=63&&id<=70))return 1;
        if(id==1||(id>=41&&id<=50))return split?1:0;
        return 0;
    }
    if(packet-flat<4*24)return (packet-flat)/24==3?side:-1;
    if(packet-shaded<4*36)return (packet-shaded)/36==2?side:-1;
    for(auto g:groups)if(packet>=g.start&&packet<g.end)return g.side;
    return 0;
}
#ifdef NFS4_DIRECT_DRAWS
void RaceHud_BeginHud(){direct::SetNativeAnchor(0);}
void RaceHud_BeginGroup(Memory&){}
void RaceHud_EndGroup(Memory&,int){direct::SetNativeAnchor(0);}
#else
void RaceHud_BeginHud(){groups.clear();}
void RaceHud_BeginGroup(Memory& m){group_start=m.ReadU32(0x1f800004)&mask;}
void RaceHud_EndGroup(Memory& m,int side){u32 end=m.ReadU32(0x1f800004)&mask;if(group_start<end)groups.push_back({group_start,end,side});}
#endif
#ifdef NFS4_INDEPENDENT_SIM
#ifdef __vita__
void graphics_finish_camera_draws();
#endif
namespace {
struct HudState {
    bool is_hud,is_split,police_mode,anchored;
    int side;
    u32 gauge,first_flat,first_shaded;
    Cutout cut;
    void restore()const{
        hud=is_hud;split=is_split;police=police_mode;packets=anchored;anchor=side;
        sprites=gauge;flat=first_flat;shaded=first_shaded;hud_inset=cut;
    }
};
HudState current_view(){return {hud,split,police,packets,anchor,sprites,flat,shaded,hud_inset};}
struct View {u32 id;HudState state;};
View sealed[64];
unsigned count=0;
Memory* context=nullptr;
bool synchronous=false;
// The frontend resets Display_MenuModelFrame as soon as Draw_StopFrame
// returns. Snapshot the flag with the pass instead of reading it while
// the next frame is being built on the game thread.
bool sealed_model=false;
void consume_views(){
    const auto last=current_view();
    for(unsigned i=0;i<count;++i){
        const auto& v=sealed[i];
        v.state.restore();
        if(!hud)graphics_begin_camera();
        direct::submit_view(v.id,*context,hud);
    }
    last.restore();
    count=0;
    context=nullptr;
}
void render(){
    consume_views();
#ifdef __vita__
    graphics_finish_camera_draws();
#endif
}
}
namespace direct {void seal_pass(unsigned);}
bool pipeline::model_frame(){
    return pending()?sealed_model:Display_MenuModelFrame;
}
void pipeline::seal_passes(){
    sealed_model=Display_MenuModelFrame;
    uint64_t seen=0;
    for(unsigned i=0;i<count;++i){
        const auto id=sealed[i].id;
        if(id>=64)unavailable("Sealed view id",id);
        if(!(seen&(1ull<<id)))direct::seal_pass(id);
        seen|=1ull<<id;
    }
}
void pipeline::flush_views(){
    acquire();
    if(count)consume_views();
}
void pipeline::finish_views(){
    acquire();
    if(count)publish(render);
#ifdef __vita__
    else if(Display_RaceActive)graphics_finish_camera_draws();
#endif
    synchronous=false;
}
#endif
void Enhancements_DrawView(Cpu& c,Memory& m,bool pause){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    // Only the normal view loop increments S1. RPause_StopPauseMenu
    // instead loads its own view index, with S1 owned by the caller.
    const u32 view=pause?m.ReadU32(0x8013e6cc):c.S1-1;
#ifdef NFS4_DIRECT_DRAWS
    if(pause){
        void observe_pause_view(u32);
        observe_pause_view(view);
    }
#endif
    hud=pause || (view!=m.ReadU32(c.GP+0xe74) && view!=m.ReadU32(c.GP+0xe78));
    if(!pause&&hud)select(c,m,view);
#ifdef NFS4_INDEPENDENT_SIM
    // Uncapturable views stay on the live path, in submission order.
    const bool model=!Display_RaceActive&&Display_MenuModelFrame;
    if(!pause&&!synchronous&&count<64&&
       (model||(Display_RaceActive&&(hud||pipeline::freeze_camera(view,m))))){
        context=&m;
        sealed[count++]={view,current_view()};
        hud=packets=false;anchor=0;hud_inset={};
        return;
    }
    if(!pause)synchronous=true;
    pipeline::flush_views();
#endif
    if(!hud)graphics_begin_camera();
#ifdef NFS4_DIRECT_DRAWS
    direct::submit_view(view,m,hud);
#else
    nfs4_DrawOTag_nfs4(c,m);
    if(!hud)submit_race_scene(int(view),m);
#endif
    hud=packets=false;anchor=0;hud_inset={};
}
}
