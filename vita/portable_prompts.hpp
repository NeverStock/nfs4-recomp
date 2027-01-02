#pragma once
#include "driving_controls.hpp"
#include "portable_ui.hpp"
#include "../shared/graphics/display_options.hpp"

namespace nfs4vita::direct {
namespace prompts {
// The prompt atlas follows the active-low serial bit positions written by
// poll_vita_pad and poll_switch_pad. Its artwork supplies the physical names.
enum Key { Select,LS,RS,Start,Up,Right,Down,Left,ZL,ZR,L,R,TriangleB,CircleX,CrossA,SquareY,None };
#ifdef __SWITCH__
constexpr bool on_switch=true;
#else
constexpr bool on_switch=false;
#endif
constexpr u32 help_shapes=0x80052ef4,guide_lines=0x80052594,layouts=0x80052b74;
constexpr u32 presets=0x80115c1a;
constexpr u32 front_levels=0x80115c11,race_levels=0x8011454c,race_presets=0x80114504;

void Restore(Memory& m){
    const auto& levels=nfs4::graphics::driving.vibration;
    for(unsigned i=0;i<4;++i)
        if(unsigned(levels[i])<=127)m.WriteU8(front_levels+i,u8(levels[i]));
}
static void save_level(unsigned slot,u32 value){
    auto& level=nfs4::graphics::driving.vibration[slot];
    if(value>127||level==int(value))return;
    level=int(value);
    nfs4::graphics::save_driving();
}
u32 FrontSlider(Memory& m,u32 item){
    const u32 iterator=m.ReadU32(item+0x1c),slot=m.ReadU32(iterator+4)-front_levels;
    if(slot!=0&&slot!=2)return ~0u;
    const u32 port=m.ReadU8(m.ReadU32(iterator+0x10));
    return port>1?~0u:((slot+port)<<8)|m.ReadU8(front_levels+slot+port);
}
void FrontChanged(Memory& m,u32 previous){
    const unsigned slot=previous>>8;
    if(slot>=4)return;
    const u8 value=m.ReadU8(front_levels+slot);
    if(value!=(previous&255))save_level(slot,value);
}
void RaceChanged(Memory& m,u32 address){
    const u32 offset=address-race_levels;
    if(offset<16&&offset%4==0)save_level(offset/4,m.ReadU32(address));
}
void PauseChoice(Memory& m,u32 item,u32 scratch){
    m.WriteU16(scratch,m.ReadU32(item+4)==21&&nfs4::graphics::driving.modern?'M':0);
}
bool Step(Memory& m,u32 iterator,bool forward){
    if(m.ReadU32(iterator+4)!=race_presets)return false;
    const u32 port=m.ReadU8(m.ReadU32(iterator+12));
    if(port>1)return false;
    auto& modern=nfs4::graphics::driving.modern;
    const u32 slot=race_presets+4*port;
    if(modern)m.WriteU32(slot,forward?0:2);
    else if(m.ReadU32(slot)!=(forward?2u:0u))return false;
    modern=!modern;
    nfs4::graphics::save_driving();
    return true;
}

bool enabled(){return nfs4::graphics::display.modern_ui;}
bool driving_guide(){return enabled()&&nfs4::graphics::driving.modern;}
bool modern_guide(Memory& m,u32 screen){
    if(!enabled())return false;
    const unsigned type=m.ReadU8(screen+0x6e);
    return type>=3&&type<=5;
}

// M is independent of the memory card's three-entry preset table. Entering M
// leaves the saved preset intact. Leaving M selects A or C in the guest.
bool step_preset(Memory& m,u32 iterator,bool forward){
    if(!enabled()||m.ReadU32(iterator+4)!=presets)return false;
    const u32 port=m.ReadU8(m.ReadU32(iterator+0x10));
    if(port>1)return false;
    auto& modern=nfs4::graphics::driving.modern;
    if(modern)m.WriteU8(presets+port,forward?0:2);
    else if(m.ReadU8(presets+port)!=(forward?2:0))return false;
    modern=!modern;
    nfs4::graphics::save_driving();
    return true;
}

constexpr bool face(Key k){return k>=TriangleB&&k<=SquareY;}
constexpr int width(Key k,int height){
    // 512 x 240 menu coordinates have a 1.6:1 pixel aspect correction.
    const int ratio=face(k)||(k>=Up&&k<=Left)?100:
        !on_switch&&k==Start?290:!on_switch&&k==Select?195:
        k==LS||k==RS||(on_switch&&(k==ZL||k==ZR))?155:108;
    return (height*16*ratio+500)/1000;
}
inline void button(Draw& draw,Key k){
    if(face(k)){
        // Help text is tinted cyan or yellow. Keep the original fade without
        // suppressing red and blue on the face buttons.
        for(auto& v:draw.v)v.r=v.g=v.b=std::min(128.f,std::max({v.r,v.g,v.b}));
    }
    ui::tile(draw,ui::Atlas::Prompt,int(k));
}

inline void put(Memory& m,Key k,int x,int y,int w,int h,u32 tint,bool hud=false){
    auto d=rectangle(x,y,x+w,y+h,tint);
    texture(d,0,0);
    // Synthetic sprites have no PS1 page. Changing the current page here
    // would corrupt later text in the same help or replay string.
    d.sprite=true;
    d.state.raw=(tint&0x01000000)!=0;
    if(hud&&anchor)d.side=anchor;
    button(d,k);
    queue(m,d);
}

constexpr Key menu_key(unsigned id){
    switch(id){
    case 12:return CrossA;
    case 13:case 53:return CircleX;
    case 14:case 55:return SquareY;
    case 15:return TriangleB;
    case 16:return Start;
    case 22:return L;
    case 23:return ZL;
    case 24:return R;
    case 25:return ZR;
    case 26:return Up;
    case 27:return Down;
    case 28:return Left;
    case 29:return Right;
    default:return None;
    }
}

// Shape coordinates are reused on other screens. Restrict substitution to
// descriptors in the currently loaded help table, including the two footers.
inline bool menu(Memory& m,Draw& draw,u32 shape){
    if(!shape||!enabled())return false;
    const u32 base=m.ReadU32(help_shapes),offset=shape-base;
    if(!base||offset>=59*32||offset%32)return false;
    const u32 id=offset/32;
    const auto key=menu_key(id);
    if(key==None)return false;
    auto* v=draw.v;
    int x=int(v[0].x),y=int(v[0].y),w=int(v[1].x)-x,h=int(v[2].y)-y;
    if(w<=0||h<=0)return false;
    if(id>=26&&id<=29){
        x-=id==26?14:id==27?0:id==28?10:5;
        y+=id==26?1:id==27?-5:0;
        w=14;h=9;
    }else{
        const int height=id==16?10:std::min(h,11);
        const int limit=id==53?25:id==55?13:id>=22&&id<=25?w:35;
        const int span=std::min(width(key,height),limit);
        x+=span>w?w-span:(w-span)/2;y+=(h-height)/2;
        w=span;h=height;
    }
    v[0].x=v[2].x=x;v[1].x=v[3].x=x+w;
    v[0].y=v[1].y=y;v[2].y=v[3].y=y+h;
    button(draw,key);
    return true;
}

// Match the live string, including embedded NULs at wrapped line breaks.
// Unrelated uses of X, START, or the shoulder names must stay ordinary text.
template<unsigned N>
inline bool at(Memory& m,u32 address,const char (&text)[N]){
    const u8* p=m.mapped_span(address,N-1,false);
    if(!p)return false;
    for(unsigned i=0;i<N-1;++i){
        int ch=p[i];
        if(ch>='a'&&ch<='z')ch-='a'-'A';
        if(ch!=text[i])return false;
    }
    return true;
}
struct Hint {Key key=None;int span=0;};
inline Hint hint(Memory& m,u32 pos,u32 ch){
    const auto lower=ch|32;
    if(lower=='x'){
        if(at(m,pos-6,"PRESS X TO ")||at(m,pos-6,"PRESS X OR I TO SELECT"))
            return {CrossA,ch=='x'?11:12};
        return {};
    }
    if(lower=='1'||lower=='l'||lower=='r'){
        const u32 first=lower=='1'?pos-1:pos;
        if(at(m,first-2,"[+L1]")||at(m,first-2,"(+L1)"))
            return {driving_guide()?SquareY:L,lower=='1'?0:ch=='l'?19:20};
        if(at(m,first-6,"PRESS R1 WHEN FINISHED"))
            return {R,lower=='1'?0:ch=='r'?20:21};
    }
    const int i=lower=='s'?0:lower=='t'?(at(m,pos-1,"S")?1:4):lower=='a'?2:lower=='r'?3:-1;
    if(i<0)return {};
    const u32 start=pos-i;
    if(at(m,start,"START")&&(at(m,start-6,"PRESS START BUTTON")||
       at(m,start-6,"PRESS START\0")||at(m,start-1,"\0START BUTTON")))
        return {Start,i?0:ch=='s'?49:56};
    return {};
}
inline bool inline_hint(Cpu& c,Memory& m){
    if(!enabled()||c.RA!=0x800cc8a4)return false;
    const auto token=hint(m,c.S4-1,c.S3);
    if(token.key==None)return false;
    const u32 tint=m.ReadU32(c.GP+0x1308);
    // Draw only once per token. Let the game advance the pen for every letter.
    if(token.span){
        const int h=m.ReadU8(m.ReadU32(c.SP+20)+3)+2;
        const int w=std::min(token.span+2,width(token.key,h));
        put(m,token.key,c.S2+(token.span-w)/2,c.A1-1,w,h,tint,true);
    }
    c.V0=(tint>>24)|2;
    return true;
}

inline bool race(Memory& m,unsigned id,int x,int y,int w,int h,u32 tint){
    if(!enabled()||((id<168||id>170)&&id!=174))return false;
    // Backup and replay help share a sprite. Only the police overlay switches
    // those three commands to the modern driving layout.
    const bool radio=driving_guide()&&m.ReadU32(0x8013e510)==1&&m.ReadU32(DrivingControls::map+45*4)!=0;
    const auto key=id==168?(radio&&on_switch?CircleX:TriangleB):
                   id==169?(radio?(on_switch?TriangleB:CrossA):CircleX):
                   id==170?(radio?(on_switch?L:Down):SquareY):
                   !on_switch&&radio?CircleX:Up;
    if(w==9&&h==6){++x;w=7;}
    put(m,key,x,y,w,h,tint,true);
    return true;
}

struct Row {int x=0,y=0;Key key=None;};
// Each controller description selects one of the guest's three caption lists.
// Use list A for modern driving, swapping the icons instead of the text IDs.
constexpr Row row(u32 line,unsigned preset,bool modern){
    if(line==31||line==32)return {42,162,LS};
    if(line==33)return {292,148,RS};
    if(line==28)line=13;
    if(line==29||line==30)line-=21;
    if(line>=14&&line<=27)line-=14;
    switch(line){
    case 0:return {292,162,modern?SquareY:L};
    case 1:return {292,134,modern?(on_switch?CrossA:CircleX):ZL};
    case 2:return {292,176,modern&&!on_switch?Up:R};
    case 3:return {292,148,modern?(on_switch?L:Down):ZR};
    case 4:return {292,190,Up};
    case 5:return {42,162,Left};
    case 7:return {42,176,Right};
    case 8:return {292,204,Select};
    case 9:return {292,218,Start};
    case 10:return {42,204,modern&&on_switch?CircleX:TriangleB};
    case 11:return {42,190,modern?(on_switch?TriangleB:CrossA):CircleX};
    case 12:return {42,148,modern?(on_switch?ZL:L):preset==1?CrossA:SquareY};
    case 13:return {42,134,modern?(on_switch?ZR:R):preset==1?SquareY:CrossA};
    default:return {};
    }
}

// A caption may contain several words. The game reports its measured pen
// position, including any spaces it inserts between successive descriptors.
static u32 next_x;
void caption_end(u32 x,u32 w){next_x=x+w+2;}
void caption(Memory& m,u32 item,u32 screen,u32 index){
    if(index>=16||!modern_guide(m,screen))return;
    const unsigned preset=driving_guide()?0:m.ReadU8(screen+0x6d);
    if(preset>2)return;
    const unsigned layout=3*(m.ReadU8(screen+0x6e)-1)+preset;
    u32 entry=layouts+32*layout+2*index+1;
    unsigned part=0;
    while(index&&m.ReadU8(entry)==255){++part;--index;entry-=2;}
    const unsigned line=m.ReadU8(entry);
    const auto r=row(line,preset,driving_guide());
    if(r.key==None)return;
    const bool stack=layout==13&&line==31;
    m.WriteU16(item,part&&!stack?next_x:r.x+24);
    m.WriteU16(item+2,r.y-3+(stack?(int(part)-1)*12:0));
    m.WriteU16(item+6,0);
}
}

bool ControllerHeader(Cpu& c,Memory& m){
    if(!prompts::enabled()||c.S0!=m.ReadU32(0x80051ee0)+0x2b6c)return false;
    const char* name=prompts::on_switch?
        (prompts::driving_guide()?"NINTENDO MODERN":"NINTENDO"):
        (prompts::driving_guide()?"PS VITA MODERN":"PS VITA");
    int x=20;
    for(;*name;++name){
        if(*name==' '){x+=8;continue;}
        const int w=*name=='I'?4:10;
        auto d=rectangle(x,15,x+w,22,0xc6b10c);
        texture(d,0,0);
        d.sprite=true;
        ui::tile(d,ui::Atlas::Labels,*name-'A');
        queue(m,d);
        x+=w+2;
    }
    return true;
}

bool ControllerDiagram(Cpu& c,Memory& m){
    if(!prompts::enabled())return false;
    if(m.ReadU16(c.A0+0x96)){
        auto d=rectangle(233,17,469,115,0x808080);
        texture(d,0,0);
        d.sprite=true;
        ui::tile(d,ui::Atlas::Controller,0);
        queue(m,d);
    }
    return true;
}

bool ControllerKey(Cpu& c,Memory& m){
    using namespace prompts;
    if(!modern_guide(m,c.A0))return false;
    const u32 offset=c.A1-guide_lines;
    if(offset%12)return false;
    const u32 line=offset/12;
    const auto r=row(line,m.ReadU8(c.A0+0x6d),driving_guide());
    if(r.key==None)return false;
    const u32 light=std::max(0,128-int(m.ReadU16(c.A0+0xa8)))*0x010101;
    if(!on_switch&&driving_guide()&&(line==4||line==18)){
        // The Vita horn is a chord. Show both buttons in its normal row.
        put(m,SquareY,r.x-21,r.y-5,16,10,light);
        queue(m,rectangle(r.x-4,r.y,r.x+4,r.y+1,light));
        queue(m,rectangle(r.x-1,r.y-2,r.x+1,r.y+3,light));
        put(m,CircleX,r.x+5,r.y-5,16,10,light);
    }else{
        const int w=std::min(width(r.key,11),40);
        put(m,r.key,r.x-w/2,r.y-5,w,11,light);
    }
    return true;
}
}
