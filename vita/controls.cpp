#include "controls.hpp"
#include "look_input.hpp"
#include "look_test.hpp"
#include "feedback.hpp"
#include "game.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include <cmath>
#include <cstdlib>
#ifdef __vita__
#include <psp2/ctrl.h>
#elif defined(__SWITCH__)
#include <switch.h>
#include <cstdio>
#include <cstring>
#endif

namespace nfs4vita {
static PadSample pads[2];
void set_pad_sample(unsigned player,PadSample pad){if(player<2)pads[player]=pad;}
PadSample pad_sample(unsigned player){return player<2?pads[player]:PadSample{};}

#if defined(__vita__) || defined(__SWITCH__)
namespace {
Rumble sent{};
bool connected_for_rumble=false;
u32 retry_field=0;
#ifdef __vita__
bool send_rumble(Rumble value){
    // Port 0 is the built-in pad. Actuators are only available on a
    // paired controller (port 1 for the single local player).
    SceCtrlActuator state{};
    state.small=value.small;
    state.large=value.large;
    return sceCtrlSetActuator(1,&state)>=0;
}
#else
HidVibrationDeviceHandle handles[2]{};
bool ready=false;
HidNpadIdType device=HidNpadIdType_No1;
HidNpadStyleTag style=HidNpadStyleTag_NpadFullKey;

bool send_rumble(Rumble value){
    if(!ready){
        if(!value.active())return true;
        if(R_FAILED(hidInitializeVibrationDevices(handles,2,device,style)))return false;
        ready=true;
    }
    // Both halves reproduce both frequency bands. Never change the
    // system vibration setting or begin a forced permission session.
    const HidVibrationValue wave{value.large/255.0f,160.0f,value.small/255.0f,320.0f};
    const HidVibrationValue pair[]={wave,wave};
    return R_SUCCEEDED(hidSendVibrationValues(handles,pair,2));
}

void select_rumble_device(const PadState& pad){
    const bool handheld=padIsHandheld(&pad);
    const auto id=handheld?HidNpadIdType_Handheld:HidNpadIdType_No1;
    const auto styles=padGetStyleSet(&pad);
    const auto next=handheld?HidNpadStyleTag_NpadHandheld:
        (styles&HidNpadStyleTag_NpadJoyDual)?HidNpadStyleTag_NpadJoyDual:HidNpadStyleTag_NpadFullKey;
    const bool present=padIsNpadActive(&pad,id)&&(styles&next)&&
        appletGetFocusState()==AppletFocusState_InFocus;
    if(id==device&&style==next&&connected_for_rumble==present)return;
    set_rumble({});
    device=id;
    style=next;
    ready=false;
    connected_for_rumble=present;
    retry_field=0;
}
#endif
}
void set_rumble(Rumble value){
    if(!connected_for_rumble)value={};
    if(value==sent)return;
    const auto now=vblank_count();
    if(value.active()&&retry_field&&int32_t(now-retry_field)<0)return;
    if(send_rumble(value)){
        sent=value;
        retry_field=0;
    }else{
        // Try to silence the old device before invalidating its handles.
        if(sent.active())send_rumble({});
#ifdef __SWITCH__
        ready=false;
#endif
        sent={};
        retry_field=now+60;
    }
}
#else
void set_rumble(Rumble){}
#endif

#ifdef __vita__
void poll_vita_pad() {
    static const bool cleanup=std::atexit([]{set_rumble({});})==0;
    static u32 checked=0;
    const auto now=vblank_count();
    if(cleanup&&(!checked||now-checked>=30)){
        SceCtrlPortInfo info{};
        connected_for_rumble=sceCtrlGetControllerPortInfo(&info)>=0&&
            (info.port[1]==SCE_CTRL_TYPE_DS3||info.port[1]==SCE_CTRL_TYPE_DS4);
        checked=now;
        if(!connected_for_rumble)set_rumble({});
    }
    static bool analog=false;
    if(!analog)analog=sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE)>=0;
    SceCtrlData data{};
    if(sceCtrlPeekBufferPositive(0,&data,1)<=0){pads[0]={};connected_for_rumble=false;set_rumble({});return;}
#ifdef NFS4_DIRECT_DRAWS
    data.buttons=issues::filter_buttons(data.buttons);
#endif
    const u32 bits[]={SCE_CTRL_SELECT,0,0,SCE_CTRL_START,SCE_CTRL_UP,SCE_CTRL_RIGHT,
        SCE_CTRL_DOWN,SCE_CTRL_LEFT,0,0,SCE_CTRL_LTRIGGER,SCE_CTRL_RTRIGGER,
        SCE_CTRL_TRIANGLE,SCE_CTRL_CIRCLE,SCE_CTRL_CROSS,SCE_CTRL_SQUARE};
    PadSample p{data.lx,data.ly,data.rx,data.ry,0xffff};
    for(unsigned i=0;i<16;++i)if(data.buttons&bits[i])p.buttons&=~(1u<<i);
    pads[0]=p;
}
#elif defined(__SWITCH__)
namespace {
bool exit_requested=false;

// libnx centres each stick on zero, with positive Y pointing up. The game
// keeps 128 as neutral and applies its own dead zones for steering and look.
constexpr u8 stick_axis(int axis){
    return axis<=-32768?0:axis>=32767?255:u8((axis+32768)>>8);
}

// Let the main loop unwind the game, audio and display in their normal order.
// Swallow the release of the chord too, so it cannot pause or select a menu.
u64 filter_exit(u64 buttons,u32 now){
    constexpr u64 chord=HidNpadButton_Plus|HidNpadButton_Minus;
    static bool holding=false,consumed=false;
    static u32 start=0,last=0;
    if((buttons&chord)==chord){
        if(!holding||now-last>10)start=now; // new hold after a suspension
        last=now;
        holding=consumed=true;
        if(now-start>=60)exit_requested=true;
    }else{
        holding=false;
        if(!(buttons&chord))consumed=false;
    }
    return consumed?buttons&~chord:buttons;
}
}
bool switch_exit_requested(){return exit_requested;}

static PadState& switch_pad(){
    static PadState pad=[](){
        PadState state{};
        // The bridge's virtual pad can be assigned to a second player.
        // Only merge controllers for an explicitly requested test launch.
        constexpr char config[]="sdmc:/switch/nfs4hs/bridge-pad.cfg";
        bool test=false;
        if(auto* file=std::fopen(config,"rb")){
            char line[48]{};
            if(std::fgets(line,sizeof(line),file)){
                line[std::strcspn(line,"\r\n")]=0;
                test=std::strcmp(line,"all_controllers=1")==0;
            }
            std::fclose(file);
            if(test)test=std::remove(config)==0;
        }
        padConfigureInput(test?8:1,HidNpadStyleSet_NpadFullCtrl);
        if(test){
            padInitializeAny(&state);
            log_line("Bridge test input enabled for this launch");
        }else padInitializeDefault(&state);
        return state;
    }();
    return pad;
}
void poll_switch_pad(bool menu){
    auto& pad=switch_pad();
    padUpdate(&pad);
    select_rumble_device(pad);
    const bool connected=padIsConnected(&pad);
    u64 buttons=filter_exit(connected?padGetButtons(&pad):0,vblank_count());
    if(!connected){pads[0]={};return;}
    const auto left=padGetStickPos(&pad,0),right=padGetStickPos(&pad,1);
    // Convert stick directions only for menu navigation. During a race the
    // left stick must not also send full-lock digital steering or LAN shortcuts.
    if(menu&&!(buttons&HidNpadButton_Minus)){
        if(buttons&HidNpadButton_StickLUp)buttons|=HidNpadButton_Up;
        if(buttons&HidNpadButton_StickLRight)buttons|=HidNpadButton_Right;
        if(buttons&HidNpadButton_StickLDown)buttons|=HidNpadButton_Down;
        if(buttons&HidNpadButton_StickLLeft)buttons|=HidNpadButton_Left;
    }
    // Active-low serial order. A confirms and accelerates, B goes back,
    // Y brakes and X operates the remaining face action.
    constexpr u64 bits[]={HidNpadButton_Minus,HidNpadButton_StickL,HidNpadButton_StickR,HidNpadButton_Plus,
        HidNpadButton_Up,HidNpadButton_Right,HidNpadButton_Down,HidNpadButton_Left,
        HidNpadButton_ZL,HidNpadButton_ZR,HidNpadButton_L,HidNpadButton_R,
        HidNpadButton_B,HidNpadButton_X,HidNpadButton_A,HidNpadButton_Y};
    PadSample p{stick_axis(left.x),stick_axis(-left.y),stick_axis(right.x),stick_axis(-right.y),0xffff};
    for(unsigned i=0;i<16;++i)if(buttons&bits[i])p.buttons&=~(1u<<i);
    pads[0]=p;
}
#endif

u32 Driving_Steering(u32 original,u32 player) {
    const int delta=int(pad_sample(player).lx)-128;
    const int magnitude=std::abs(delta)-15;
    if(magnitude<=0)return original;
    float axis=std::copysign(float(magnitude)/float(delta<0?113:112),float(delta));
    if(!player&&race_test_enabled()){
        static unsigned reported=0;
        unsigned scene=graphics_scene_number();
        unsigned leg=scene>=235&&scene<250?2:scene>=210&&scene<225?1:0;
        if(leg&&reported<leg){
            log_line("Live steering at scene %u, input %d, game steering %d",scene,delta,int(std::nearbyint(axis*127)));
            reported=leg;
        }
    }
    return static_cast<u8>(static_cast<int>(std::nearbyint(axis*127)));
}

// Input_Update can run several times between renders or skip a field.
// Read just the physical right stick at the camera boundary. Never feed
// this late sample back to the button, steering, replay or rumble paths.
static void sample_look(float& x,float& y){
#ifdef __SWITCH__
    auto current=switch_pad();
    padUpdate(&current);
    if(!padIsConnected(&current))return;
    const auto axis=padGetStickPos(&current,1);
    x=float(axis.x)/256.f;
    y=float(axis.y)/256.f;
#elif defined(__vita__)
    SceCtrlData current{};
    if(sceCtrlPeekBufferPositive(0,&current,1)<=0)return;
    x=float(current.rx)-128.f;
    y=128.f-float(current.ry);
#endif
}

static float yaw(Memory& m,u32 player,u32 owner,u16 mode,u32 view,float offset=0) {
    if(player>=2)return 0;
    auto& stick=look::input[player];
    auto& rotation=look::pending[player];
    rotation={};
    if(m.ReadU32(0x8013e508+4*player)){
        stick={};
        return 0;
    }
    const bool mirror=m.ReadU32(0x801144d0)!=0;
    if(!look::frameNumber||stick.last!=look::frameNumber||stick.owner!=owner||
       stick.mode!=mode||stick.mirror!=mirror){
        auto pad=pad_sample(player);
        const bool scripted=race_test_enabled();
        if(!player&&scripted&&look_test::enabled)look_test::sample(look::frameNumber,pad);
        float x=int(pad.rx)-128,y=128-int(pad.ry);
        if(!player&&(!scripted||look_test::physical(look::frameNumber)))sample_look(x,y);
        stick.update(look::frameNumber,owner,mode,mirror,x,y,offset);
    }
    rotation.view=view;rotation.mode=mode;rotation.owner=owner;
    if(stick.angle!=0){
        rotation.s=std::sin(stick.angle);
        rotation.c=std::cos(stick.angle);
    }
    return std::remainder(stick.angle+stick.correction,look::turn);
}
static float coord(Memory& m,u32 address){return float(static_cast<int32_t>(m.ReadU32(address)));}
static void coord(Memory& m,u32 address,float value){m.WriteU32(address,static_cast<int32_t>(std::nearbyint(value)));}

void Driving_Orbit(Memory& m,u32 player,u32 camera,u32 view) {
    const u16 mode=m.ReadU16(camera+0x70);
    const u32 car=m.ReadU32(camera);
    if(mode<2 || mode>7 || !car)return;
    float cx=coord(m,car+0xa0),cz=coord(m,car+0xa8);
    if(!player&&race_test_enabled()){
        static unsigned previous=0;
        unsigned scene=graphics_scene_number();
        if(scene>=previous+100){
            auto p=pad_sample(0);
            log_line("Race scene %u, camera %u, car XZ %d %d, right stick %u %u",scene,mode,
                     int32_t(m.ReadU32(car+0xa0)),int32_t(m.ReadU32(car+0xa8)),p.rx,p.ry);
            previous=scene;
        }
    }
    float ax=coord(m,view)-cx,az=coord(m,view+8)-cz;
    float fx=coord(m,car+0x108),fz=coord(m,car+0x110);
    float angle=yaw(m,player,car,mode,view,std::atan2(ax*fz-az*fx,-ax*fx-az*fz));
    if(angle==0){
        if(player<2&&look::input[player].angle!=0){
            look::pending[player].requestedX=int32_t(m.ReadU32(view));
            look::pending[player].requestedZ=int32_t(m.ReadU32(view+8));
        }
        return;
    }
    float s=std::sin(angle),c=std::cos(angle);
    float dx=ax*c+az*s,dz=az*c-ax*s;
    coord(m,view,cx+dx);
    coord(m,view+8,cz+dz);
    look::pending[player].requestedX=int32_t(m.ReadU32(view));
    look::pending[player].requestedZ=int32_t(m.ReadU32(view+8));
    if(!player&&race_test_enabled()){
        static bool logged=false;
        if(!logged&&pad_sample(0).ry==255&&dx*fx+dz*fz>0){
            float dot=dx*fx+dz*fz;
            log_line("Right stick down at scene %u, camera %u, position %s the car",
                     graphics_scene_number(),mode,dot>0?"in front of":"behind");
            logged=true;
        }
    }
}
void Driving_LookFromCar(Memory& m,u32 player,u32 camera,u32 view) {
    const auto mode=m.ReadU16(camera+0x70);
    if(mode>1)return;
    float angle=yaw(m,player,m.ReadU32(camera),mode,view);
    if(angle==0)return;
    float s=std::sin(angle),c=std::cos(angle);
    for(unsigned i=0;i<12;i+=4) {
        float right=coord(m,view+12+i),forward=coord(m,view+36+i);
        coord(m,view+12+i,right*c-forward*s);
        coord(m,view+36+i,forward*c+right*s);
    }
}
}
