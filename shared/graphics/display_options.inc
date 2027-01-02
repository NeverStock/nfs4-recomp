// Included once by each handheld launcher. Keep port preferences separate from
// the two memory cards, including during an isolated automatic race.
#include "display_options.hpp"
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

namespace nfs4::graphics {
namespace {
// Match the compact desktop menu. Keep the order stable for graphics.cfg.
constexpr const char* ui_styles[]={"CLASSIC","CLASSIC SMOOTH","MODERN","MODERN SMOOTH","MODERN HD"};
constexpr unsigned ui_style_count=sizeof(ui_styles)/sizeof(ui_styles[0]);
unsigned ui_style(){
    if(!display.modern_ui)return unsigned(display.smooth_ui);
    return display.hd_ui?4:2+unsigned(display.smooth_ui);
}
void set_ui_style(unsigned style){
    display.modern_ui=style>=2;
    display.smooth_ui=style==1||style>=3;
    display.hd_ui=style==4;
}

struct Option {
    bool DisplayOptions::*value;
    const char *key,*label,*off,*on;
};
constexpr Option options[]={
    {&DisplayOptions::stretch_menu, "stretch_menu", "MENU SIZE",    "ORIGINAL","STRETCH"},
    {&DisplayOptions::wide_hud,     "wide_hud",     "HUD POSITION", "CENTER","WIDE"},
    {&DisplayOptions::smooth_movies,"smooth_movies","SMOOTH MOVIES","OFF","ON"},
    {&DisplayOptions::stretch_movies,"stretch_movies","MOVIE SIZE",  "ORIGINAL","STRETCH"},
    {&DisplayOptions::linear_3d,    "linear_3d",    "3D FILTER",    "POINT","LINEAR"}
};
constexpr unsigned option_count=1+sizeof(options)/sizeof(options[0]); // UI Style plus the toggles.
#ifdef __SWITCH__
struct UpscaleOption {
    unsigned DisplayOptions::*value;
    const char *key,*label;
    std::array<const char*,4> modes;
};
constexpr UpscaleOption upscale_options[]={
    {&DisplayOptions::upscaler,"upscaler","UPSCALER",{"OFF","BILINEAR","BICUBIC","FSR 1"}},
    {&DisplayOptions::upscale_quality,"upscale_quality","SCALE QUALITY",{"ULTRA","QUALITY","BALANCED","PERFORMANCE"}}
};
constexpr unsigned upscale_count=sizeof(upscale_options)/sizeof(upscale_options[0]);
#endif
constexpr const char* aa_modes[]={
#if defined(__SWITCH__)
    "OFF","FXAA FAST","FXAA"
#else
    "OFF","SSAA 2X"
#endif
};
constexpr unsigned aa_count=sizeof(aa_modes)/sizeof(aa_modes[0]);
constexpr std::array<unsigned,8> draw_distances={75,100,125,150,200,300,400,RaceOptions::unlimited};
constexpr std::array<unsigned,6> fog_distances={75,100,125,150,200,0};
constexpr const char* race_keys[]={"anti_aliasing","draw_distance","fog_distance","max_rivals"};
unsigned race_value(unsigned i){
    return i==0?display.aa:i==1?race_options.draw:i==2?race_options.fog:unsigned(race_options.max_rivals);
}
void set_race_value(unsigned i,unsigned value){
    if(!i){if(value<aa_count)display.aa=value;}
    else if(i==3){if(value<=1)race_options.max_rivals=value!=0;}
    else if(i==1){
        for(auto d:draw_distances)if(value==d)race_options.draw=value;
    }else for(auto d:fog_distances)if(value==d)race_options.fog=value;
}
template<std::size_t N>
unsigned cycle_distance(const std::array<unsigned,N>& values,unsigned value,int delta){
    for(unsigned pos=0;pos<N;++pos)
        if(values[pos]==value)return values[(pos+N+delta)%N];
    return 100;
}
std::string config_path;
constexpr const char* vibration_keys[]={"shock_effects_1","shock_effects_2","shock_impact_1","shock_impact_2"};

void load_graphics(const char* path){
    config_path=path;
    display={};
    race_options={};
    driving={};
    auto* f=std::fopen(path,"rb");
    if(!f&&errno==ENOENT)f=std::fopen((config_path+".bak").c_str(),"rb");
    if(!f)return;
    unsigned style=ui_style_count;
    char line[96];
    while(std::fgets(line,sizeof(line),f)){
        line[std::strcspn(line,"\r\n")]=0;
        auto* v=std::strchr(line,'=');
        if(!v)continue;
        *v++=0;
        if(*v&&std::strlen(v)<=3&&std::strspn(v,"0123456789")==std::strlen(v)){
            unsigned value=0;
            for(auto p=v;*p;++p)value=value*10+(*p-'0');
            if(!std::strcmp(line,"ui_style")&&!v[1]&&value<ui_style_count)style=value;
#ifdef __SWITCH__
            for(const auto& item:upscale_options)
                if(!std::strcmp(line,item.key)&&value<item.modes.size())display.*item.value=value;
#endif
            for(unsigned i=0;i<4;++i){
                if(!std::strcmp(line,race_keys[i]))set_race_value(i,value);
                if(value<=127&&!std::strcmp(line,vibration_keys[i]))driving.vibration[i]=int(value);
            }
        }
        if((*v!='1'&&*v!='0')||v[1])continue;
        // Old profiles only had the two classic filters. An explicit UI
        // style takes precedence regardless of the order of the keys.
        if(!std::strcmp(line,"smooth_ui"))set_ui_style(*v=='1');
        if(!std::strcmp(line,"modern_driving"))driving.modern=*v=='1';
        if(!std::strcmp(line,"start_chase_camera"))driving.chase=*v=='1';
        for(const auto& item:options)
            if(!std::strcmp(item.key,line))display.*item.value=*v=='1';
    }
    std::fclose(f);
    if(style<ui_style_count)set_ui_style(style);
}

bool save_graphics(){
    const auto temp=config_path+".tmp",backup=config_path+".bak";
    auto* f=std::fopen(temp.c_str(),"wb");
    if(!f)return false;
    // Keep the filter readable by earlier versions.
    bool ok=std::fprintf(f,"ui_style=%u\nsmooth_ui=%d\n",ui_style(),int(display.smooth_ui))>=0;
    for(const auto& item:options)
        if(std::fprintf(f,"%s=%d\n",item.key,int(display.*item.value))<0)ok=false;
#ifdef __SWITCH__
    for(const auto& item:upscale_options)
        if(std::fprintf(f,"%s=%u\n",item.key,display.*item.value)<0)ok=false;
#endif
    for(unsigned i=0;i<4;++i)
        if(std::fprintf(f,"%s=%u\n",race_keys[i],race_value(i))<0)ok=false;
    if(std::fprintf(f,"modern_driving=%d\nstart_chase_camera=%d\n",
                    int(driving.modern),int(driving.chase))<0)ok=false;
    for(unsigned i=0;i<4;++i)
        if(driving.vibration[i]>=0&&std::fprintf(f,"%s=%d\n",vibration_keys[i],driving.vibration[i])<0)ok=false;
    if(std::fclose(f)!=0||!ok){std::remove(temp.c_str());return false;}
    if(std::rename(temp.c_str(),config_path.c_str())==0)return true;
    // Some SD filesystems require a vacant destination. Preserve the last
    // complete file across the second rename, including power interruption.
    if(std::remove(backup.c_str())!=0&&errno!=ENOENT)return false;
    if(std::rename(config_path.c_str(),backup.c_str())!=0)return false;
    if(std::rename(temp.c_str(),config_path.c_str())==0){
        std::remove(backup.c_str());
        return true;
    }
    std::rename(backup.c_str(),config_path.c_str());
    return false;
}
}

void save_driving(){
    if(!save_graphics())
        nfs4vita::log_line("%s","Driving settings apply to this session only, graphics.cfg write failed");
}

unsigned graphics_options(int index,int delta,char (*rows)[32],unsigned capacity){
    if(!rows)return 0;
    // Never return half a set of race rows to a caller with a smaller buffer.
    unsigned aa_index=option_count;
#ifdef __SWITCH__
    if(capacity>=option_count+upscale_count+4)aa_index+=upscale_count;
#endif
    const unsigned n=capacity<option_count?capacity:capacity>=aa_index+4?aa_index+4:option_count;
    if(unsigned(index)<n&&(delta==-1||delta==1)){
        const char* key;
        unsigned value;
        if(index==0){
            value=(ui_style()+ui_style_count+delta)%ui_style_count;
            set_ui_style(value);
            key="ui_style";
        }else if(unsigned(index)<option_count){
            const auto& item=options[index-1];
            auto& flag=display.*item.value;
            flag=!flag;
            key=item.key;
            value=flag;
#ifdef __SWITCH__
        }else if(unsigned(index)<aa_index){
            const auto& item=upscale_options[index-option_count];
            auto& mode=display.*item.value;
            mode=(mode+item.modes.size()+delta)%item.modes.size();
            key=item.key;
            value=mode;
#endif
        }else{
            const unsigned i=index-aa_index;
            key=race_keys[i];
            value=race_value(i);
            if(i==0)value=(value+aa_count+delta)%aa_count;
            else if(i==3)value=!value;
            else if(i==1)value=cycle_distance(draw_distances,value,delta);
            else value=cycle_distance(fog_distances,value,delta);
            set_race_value(i,value);
        }
        const bool saved=save_graphics();
        char line[96];
        std::snprintf(line,sizeof(line),"Graphics %s=%u %s",key,value,
                      saved?"saved":"session only, graphics.cfg write failed");
        nfs4vita::log_line("%s",line);
    }
    if(n)std::snprintf(rows[0],32,"UI STYLE|%s",ui_styles[ui_style()]);
    for(unsigned i=1;i<n&&i<option_count;++i){
        const auto& item=options[i-1];
        std::snprintf(rows[i],32,"%s|%s",item.label,display.*item.value?item.on:item.off);
    }
    if(n>option_count){
#ifdef __SWITCH__
        for(unsigned i=option_count;i<aa_index;++i){
            const auto& item=upscale_options[i-option_count];
            std::snprintf(rows[i],32,"%s|%s",item.label,item.modes[display.*item.value]);
        }
#endif
        auto* extra=rows+aa_index;
        std::snprintf(extra[0],32,"ANTIALIASING|%s",aa_modes[display.aa]);
        if(race_options.draw==RaceOptions::unlimited)std::strcpy(extra[1],"DRAW DISTANCE|UNLIMITED");
        else std::snprintf(extra[1],32,"DRAW DISTANCE|%u%%",race_options.draw);
        if(race_options.fog)std::snprintf(extra[2],32,"FOG DISTANCE|%u%%",race_options.fog);
        else std::strcpy(extra[2],"FOG DISTANCE|OFF");
        std::snprintf(extra[3],32,"RIVAL MODELS|%s",race_options.max_rivals?"MAX":"AUTO");
    }
    return n;
}
}
