#pragma once
#include "runtime.hpp"
namespace nfs4vita {
struct TileFade;
enum class LightShape : u8 { None, Star, Ray };
struct Vertex {
    float x=0,y=0,q=1,r=0,g=0,b=0,u=0,v=0,inv_depth=0;
    u32 owner=0;
    bool decal=false;
    LightShape light=LightShape::None;
};
struct Style {
    int l,t,r,b,ox,oy,um,vm,uo,vo;
    unsigned page,clut=0;bool tex,semi,raw,set,check;
    const TileFade *fade=nullptr;
    float weight=0,min_u=0,min_v=0,du=1,dv=1;
    bool horizon=false,preview_reflection=false;
    // 0 is the original material, 1 the shared UI sheet, 2 the live track map, 3 the Switch font mask.
    u8 ui_atlas=0;
    int anchor=2;
    // Adjacent landscape page or tagged dome palette and the neighbouring
    // UV at the foot of the column. Zero means open.
    u32 horizon_left=0,horizon_right=0;
};
void graphics_init();
void graphics_begin_scene();
void graphics_begin_camera();
unsigned graphics_scene_number();
bool contact_capture_enabled();
bool curb_capture_enabled();
bool arch_sweep_enabled();
bool wheel_crop_enabled();
unsigned test_impact_scene();
#ifdef __vita__
bool graphics_results_ready();
bool motion_capture_enabled();
unsigned requested_capture_scene(unsigned index);
unsigned capture_progress(unsigned scene);
bool defect_capture_enabled();
bool arch_capture_enabled();
unsigned test_pause_draws();
bool pause_capture_ready();
unsigned wheel_test_field();
bool recent_field_wheel(unsigned scene);
bool recent_player_contact(unsigned scene);
bool recent_spark(unsigned scene);
bool traffic_capture_enabled();
bool truck_capture_enabled();
bool truck_approaching(unsigned frame);
bool recent_traffic_panel(unsigned scene);
bool graphics_traffic_visible(unsigned displayed);
#endif
void graphics_view(int x,int y,int w,int h,bool rgb24);
#if (defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)) || defined(__SWITCH__)
bool graphics_pause_copy(int x,int y,int w,int h,int dx,int dy);
#endif
void graphics_vram_change(int x,int y,int w,int h);
void graphics_vram_fill(int x,int y,int w,int h,u16 colour);
bool graphics_draw(const Vertex *points,int count,const Style& s,u32 command,bool sprite=false);
bool graphics_present(u32 *readback=nullptr);
}
