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
struct Option {
    bool DisplayOptions::*value;
    const char *key,*label,*off,*on;
};
constexpr Option options[]={
    {&DisplayOptions::smooth_ui,    "smooth_ui",    "SMOOTH UI",    "OFF","ON"},
    {&DisplayOptions::stretch_menu, "stretch_menu", "MENU SIZE",    "ORIGINAL","STRETCH"},
    {&DisplayOptions::wide_hud,     "wide_hud",     "HUD POSITION", "CENTER","WIDE"},
    {&DisplayOptions::smooth_movies,"smooth_movies","SMOOTH MOVIES","OFF","ON"},
    {&DisplayOptions::stretch_movies,"stretch_movies","MOVIE SIZE",  "ORIGINAL","STRETCH"},
    {&DisplayOptions::linear_3d,    "linear_3d",    "3D FILTER",    "POINT","LINEAR"}
};
constexpr unsigned option_count=sizeof(options)/sizeof(options[0]);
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

void load_graphics(const char* path){
    config_path=path;
    display={};
    race_options={};
    driving={};
    auto* f=std::fopen(path,"rb");
    if(!f&&errno==ENOENT)f=std::fopen((config_path+".bak").c_str(),"rb");
    if(!f)return;
    char line[96];
    while(std::fgets(line,sizeof(line),f)){
        line[std::strcspn(line,"\r\n")]=0;
        auto* v=std::strchr(line,'=');
        if(!v)continue;
        *v++=0;
        if(*v&&std::strlen(v)<=3&&std::strspn(v,"0123456789")==std::strlen(v)){
            unsigned value=0;
            for(auto p=v;*p;++p)value=value*10+(*p-'0');
#ifdef __SWITCH__
            for(const auto& item:upscale_options)
                if(!std::strcmp(line,item.key)&&value<item.modes.size())display.*item.value=value;
#endif
            for(unsigned i=0;i<4;++i)
                if(!std::strcmp(line,race_keys[i]))set_race_value(i,value);
        }
        if((*v!='1'&&*v!='0')||v[1])continue;
        if(!std::strcmp(line,"modern_driving"))driving.modern=*v=='1';
        if(!std::strcmp(line,"start_chase_camera"))driving.chase=*v=='1';
        for(const auto& item:options)
            if(!std::strcmp(item.key,line))display.*item.value=*v=='1';
    }
    std::fclose(f);
}

bool save_graphics(){
    const auto temp=config_path+".tmp",backup=config_path+".bak";
    auto* f=std::fopen(temp.c_str(),"wb");
    if(!f)return false;
    bool ok=true;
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
        if(unsigned(index)<option_count){
            auto& flag=display.*options[index].value;
            flag=!flag;
            key=options[index].key;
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
    for(unsigned i=0;i<n&&i<option_count;++i){
        const auto& item=options[i];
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
        std::snprintf(extra[0],32,"ANTI-ALIASING|%s",aa_modes[display.aa]);
        if(race_options.draw==RaceOptions::unlimited)std::strcpy(extra[1],"DRAW DISTANCE|UNLIMITED");
        else std::snprintf(extra[1],32,"DRAW DISTANCE|%u%%",race_options.draw);
        if(race_options.fog)std::snprintf(extra[2],32,"FOG DISTANCE|%u%%",race_options.fog);
        else std::strcpy(extra[2],"FOG DISTANCE|OFF");
        std::snprintf(extra[3],32,"RIVAL MODELS|%s",race_options.max_rivals?"MAX":"AUTO");
    }
    return n;
}
}
