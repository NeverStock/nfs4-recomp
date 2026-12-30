// Included once in launch.cpp. Keep display preferences separate from
// the two memory cards, including during an isolated automatic race.
#include "display_options.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

namespace nfs4switch {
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
std::string config_path;

void load_graphics(const char* path){
    config_path=path;
    display={};
    auto* f=std::fopen(path,"rb");
    if(!f&&errno==ENOENT)f=std::fopen((config_path+".bak").c_str(),"rb");
    if(!f)return;
    char line[96];
    while(std::fgets(line,sizeof(line),f)){
        line[std::strcspn(line,"\r\n")]=0;
        auto* v=std::strchr(line,'=');
        if(!v)continue;
        *v++=0;
        if((*v!='1'&&*v!='0')||v[1])continue;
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

unsigned graphics_options(int index,int delta,char (*rows)[32],unsigned capacity){
    if(!rows)return 0;
    const unsigned n=capacity<option_count?capacity:option_count;
    if(unsigned(index)<n&&(delta==-1||delta==1)){
        auto& value=display.*options[index].value;
        value=!value;
        const bool saved=save_graphics();
        char line[96];
        std::snprintf(line,sizeof(line),"Graphics %s=%d %s",options[index].key,int(value),
                      saved?"saved":"session only, graphics.cfg write failed");
        nfs4vita::switch_log_line(line);
    }
    for(unsigned i=0;i<n;++i){
        const auto& item=options[i];
        std::snprintf(rows[i],32,"%s|%s",item.label,display.*item.value?item.on:item.off);
    }
    return n;
}
}
