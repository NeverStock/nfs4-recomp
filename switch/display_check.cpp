// Standalone host test, c++ -std=c++17 switch/display_check.cpp
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
namespace nfs4vita {
std::string last;
void log_line(const char*,const char* line){last=line;}
}
#include "../shared/graphics/display_options.inc"
#include "../vita/driving_menu.hpp"

static void check_ui_styles(const std::string& path){
    using namespace nfs4::graphics;
    char rows[2][32]={"","guard"};
    auto check=[&](const char* label,bool modern,bool smooth,bool hd){
        assert(graphics_options(-1,0,rows,1)==1);
        assert(rows[0]==std::string("UI STYLE|")+label&&!std::strcmp(rows[1],"guard"));
        assert(std::strlen(label)<=15);
        assert(display.modern_ui==modern&&display.smooth_ui==smooth&&display.hd_ui==hd);
    };
    load_graphics(path.c_str());
    check("MODERN HD",true,true,true);
    auto step=[&](int delta){
        assert(graphics_options(0,delta,rows,1)==1);
        std::ifstream config(path);
        std::string line;
        while(std::getline(config,line)&&line.find("smooth_ui=")!=0){}
        assert(line==(display.smooth_ui?"smooth_ui=1":"smooth_ui=0"));
        load_graphics(path.c_str());
    };
    step(1);check("CLASSIC",false,false,false);
    step(1);check("CLASSIC SMOOTH",false,true,false);
    step(1);check("MODERN",true,false,false);
    step(1);check("MODERN SMOOTH",true,true,false);
    step(1);check("MODERN HD",true,true,true);
    step(-1);check("MODERN SMOOTH",true,true,false);
    step(-1);check("MODERN",true,false,false);
    step(-1);check("CLASSIC SMOOTH",false,true,false);
    step(-1);check("CLASSIC",false,false,false);
    step(-1);check("MODERN HD",true,true,true);
    assert(nfs4vita::last=="Graphics ui_style=4 saved");

    auto config=[&](const char* text){
        std::ofstream(path,std::ios::binary)<<text;
        load_graphics(path.c_str());
    };
    config("smooth_ui=0\r\nmodern_driving=1\r\n");
    check("CLASSIC",false,false,false);
    step(-1);
    assert(driving.modern&&!driving.chase);
    config("shock_effects_1=0\nshock_effects_2=127\nshock_impact_1=128\nshock_impact_2=-1\n");
    assert(driving.vibration[0]==0&&driving.vibration[1]==127);
    assert(driving.vibration[2]==-1&&driving.vibration[3]==-1);
    driving.vibration[2]=60;
    save_driving();
    load_graphics(path.c_str());
    assert(driving.vibration[0]==0&&driving.vibration[1]==127);
    assert(driving.vibration[2]==60&&driving.vibration[3]==-1);
    config("smooth_ui=1\n");
    check("CLASSIC SMOOTH",false,true,false);
    config("smooth_ui=1\nui_style=2\n");
    check("MODERN",true,false,false);
    config("ui_style=4\nsmooth_ui=0\n");
    check("MODERN HD",true,true,true);
    config("smooth_ui=0\nui_style=5\nui_style=-1\nui_style=04\nui_style=2x\nui_style=\n");
    check("CLASSIC",false,false,false);
    std::filesystem::remove(path);
}

static void check_driving(const char* path){
    using namespace nfs4::graphics;
    struct Memory {
        char bytes[512]{};
        unsigned ReadU32(unsigned p){unsigned v;std::memcpy(&v,bytes+p,4);return v;}
        void WriteU32(unsigned p,unsigned v){std::memcpy(bytes+p,&v,4);}
        void WriteU8(unsigned p,char v){bytes[p]=v;}
    } m;
    nfs4lan::DrivingMenu<Memory> page;
    constexpr unsigned screen=32,items=128,key=256,sp=320;
    constexpr unsigned ids[]={454,455,457,458,459,461};
    m.WriteU32(screen+4,94);
    assert(!page.match(m,screen));
    for(unsigned i=0;i<6;++i){
        m.WriteU32(screen+16+4*i,items+8*i);
        m.WriteU32(items+8*i+4,ids[i]);
    }
    assert(page.match(m,screen));
    auto press=[&](unsigned k){
        m.WriteU32(key,k);
        const auto sound=page.input(m,screen,key);
        assert(m.ReadU32(key)==(sound?1:k));
        return sound;
    };
    auto row=[&](unsigned index,const char* text,bool active=false,bool arrows=false){
        m.WriteU32(sp+0x38,0x12345678);
        assert(page.draw(m,screen,sp,index)==0x4c414eu);
        assert(!std::strcmp(m.bytes+sp+0x28,text)&&m.ReadU32(sp+0x38)==0x12345678);
        assert(m.ReadU32(sp+0x10)==(active?128:0)&&m.ReadU32(sp+0x14)==unsigned(arrows));
    };
    assert(!driving.modern&&!driving.chase);
    assert(page.range()==0x706&&!press(2)&&!press(0x400));
    assert(press(0x200)==3&&page.range()==0x10700);
    assert(page.draw(m,screen,sp,5)==461);
    row(6,"DRIVING",true);
    assert(press(0x200)&&m.ReadU32(screen+8)==5);
    assert(press(0x400)&&press(2)&&page.range()==0x30500);
    row(1,"CLASSIC",true,true);
    row(3,"ORIGINAL");
    assert(press(0x1000)==6&&page.range()==0x30700);
    row(1,"MODERN",true,true);
#ifdef __SWITCH__
    row(5,"ZR GAS");row(6,"ZL BRAKE/REV");
#else
    row(5,"R GAS");row(6,"L BRAKE/REV");
#endif
    load_graphics(path);
    assert(driving.modern&&!driving.chase);
    assert(press(0x400)&&press(0x800)==5);
    row(3,"CHASE",true,true);
    load_graphics(path);
    assert(driving.modern&&driving.chase);
    assert(press(0x200)&&press(2));
    load_graphics(path);
    assert(!driving.modern&&driving.chase);
    assert(press(0x200));
    row(4,"BACK",true);
    assert(press(2)&&page.range()==0x10700);
    assert(press(0x2000)&&press(0x10)&&press(0x400)&&m.ReadU32(screen+8)==0);
    assert(page.range()==0x706&&page.match(m,screen));
}

int main(){
    namespace fs=std::filesystem;
    using namespace nfs4::graphics;
    const auto nonce=std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir=fs::temp_directory_path()/("nfs4-display-"+std::to_string(nonce));
    assert(fs::create_directory(dir));
    const auto path=(dir/"graphics.cfg").string();
    check_ui_styles(path);
    char rows[12][32]{};
    auto check=[&](bool defaults){
        assert(graphics_options(-1,0,rows,7)==6);
        const char* values[]={
            defaults?"UI STYLE|MODERN HD":"UI STYLE|CLASSIC",
            defaults?"MENU SIZE|ORIGINAL":"MENU SIZE|STRETCH",
            defaults?"HUD POSITION|WIDE":"HUD POSITION|CENTER",
            defaults?"SMOOTH MOVIES|ON":"SMOOTH MOVIES|OFF",
            defaults?"MOVIE SIZE|ORIGINAL":"MOVIE SIZE|STRETCH",
            defaults?"3D FILTER|LINEAR":"3D FILTER|POINT"
        };
        for(unsigned i=0;i<6;++i)assert(std::strcmp(rows[i],values[i])==0);
        assert(display.use_full_width(true,false));
        assert(display.use_full_width(false,false)!=defaults);
        assert(display.use_full_width(false,true)!=defaults);
        assert(!rows[6][0]);
    };
    load_graphics(path.c_str());
    check(true);
    assert(!graphics_options(0,1,nullptr,6));
    assert(!graphics_options(0,1,rows,0));
    assert(graphics_options(3,1,rows,3)==3);
    assert(graphics_options(0,0,rows,7)==6);
    assert(graphics_options(8,-1,rows,7)==6);
    check(true);
    assert(!fs::exists(path));
    for(int i=0;i<6;++i)assert(graphics_options(i,1,rows,7)==6);
    check(false);
    assert(nfs4vita::last=="Graphics linear_3d=0 saved");
    load_graphics(path.c_str());
    check_driving(path.c_str());
    check(false);
    // A restart between the two SD renames still recovers all settings.
    fs::rename(path,path+".bak");
    load_graphics(path.c_str());
    assert(!driving.modern&&driving.chase);
    check(false);
    for(int i=5;i>=0;--i)assert(graphics_options(i,-1,rows,7)==6);
    load_graphics(path.c_str());
    check(true);
    assert(!driving.modern&&driving.chase);
    std::ofstream(path,std::ios::binary)<<"unknown=0\nsmooth_ui=01\nwide_hud=0\r\n"
                                        <<"modern_driving=01\nstart_chase_camera=2\n";
    load_graphics(path.c_str());
    assert(display.smooth_ui&&!display.wide_hud);
    assert(!driving.modern&&!driving.chase);
    assert(graphics_options(-1,0,rows,11)==10);
    assert(!std::strcmp(rows[6],"ANTIALIASING|OFF"));
    assert(!std::strcmp(rows[7],"DRAW DISTANCE|100%"));
    assert(!std::strcmp(rows[8],"FOG DISTANCE|100%"));
    assert(!std::strcmp(rows[9],"RIVAL MODELS|AUTO"));
#ifdef __SWITCH__
    // Older configs omit both scale settings. A caller with 10 or 11 rows
    // retains the original compact layout, while Race Graphics requests 12.
    assert(!rows[10][0]&&!rows[11][0]);
    assert(graphics_options(-1,0,rows,12)==12);
    assert(!std::strcmp(rows[6],"UPSCALER|OFF"));
    assert(!std::strcmp(rows[7],"SCALE QUALITY|QUALITY"));
    assert(!std::strcmp(rows[8],"ANTIALIASING|OFF"));
    assert(!std::strcmp(rows[9],"DRAW DISTANCE|100%"));
    assert(!std::strcmp(rows[10],"FOG DISTANCE|100%"));
    assert(!std::strcmp(rows[11],"RIVAL MODELS|AUTO"));
    for(auto mode:{"BILINEAR","BICUBIC","FSR 1","OFF"}){
        graphics_options(6,1,rows,12);
        assert(rows[6]==std::string("UPSCALER|")+mode);
        assert(!display.aa&&display.upscale_quality==1);
    }
    graphics_options(6,-1,rows,12);
    assert(nfs4vita::last=="Graphics upscaler=3 saved");
    for(auto quality:{"ULTRA","PERFORMANCE","BALANCED","QUALITY"}){
        graphics_options(7,-1,rows,12);
        assert(rows[7]==std::string("SCALE QUALITY|")+quality);
        assert(!std::strcmp(rows[6],"UPSCALER|FSR 1"));
    }
    graphics_options(7,1,rows,12);
    assert(nfs4vita::last=="Graphics upscale_quality=2 saved");
    for(int i=8;i<12;++i)graphics_options(i,1,rows,12);
    load_graphics(path.c_str());
    assert(display.upscaler==3&&display.upscale_quality==2);
    assert(display.aa==1&&race_options.draw==125&&race_options.fog==125&&race_options.max_rivals);
    for(int i=8;i<12;++i)graphics_options(i,-1,rows,12);
#else
    assert(graphics_options(-1,0,rows,12)==10);
#endif
    graphics_options(6,-1,rows,11);
#ifdef __SWITCH__
    assert(!std::strcmp(rows[6],"ANTIALIASING|FXAA"));
#else
    assert(!std::strcmp(rows[6],"ANTIALIASING|SSAA 2X"));
#endif
    graphics_options(7,1,rows,11);
    graphics_options(8,-1,rows,11);
    graphics_options(8,-1,rows,11);
    graphics_options(9,1,rows,11);
    load_graphics(path.c_str());
    assert(display.aa==aa_count-1&&race_options.draw==125&&!race_options.fog&&race_options.max_rivals);
    for(unsigned draw:{150u,200u,300u,400u,0u,75u,100u}){
        graphics_options(7,1,rows,11);
        const std::string label=draw?"DRAW DISTANCE|"+std::to_string(draw)+"%":"DRAW DISTANCE|UNLIMITED";
        assert(rows[7]==label&&!std::strcmp(rows[8],"FOG DISTANCE|OFF"));
        load_graphics(path.c_str());
        assert(race_options.draw==draw&&!race_options.fog);
    }
    graphics_options(7,-1,rows,11);
    graphics_options(7,-1,rows,11);
    assert(!std::strcmp(rows[7],"DRAW DISTANCE|UNLIMITED"));
    graphics_options(7,-1,rows,11);
    graphics_options(8,-1,rows,11);
    assert(race_options.draw==400&&race_options.fog==200);
    graphics_options(6,1,rows,11);
    assert(!display.aa);
    std::ofstream(path)<<"anti_aliasing=999\ndraw_distance=500\nfog_distance=300\nmax_rivals=2\n"
                         "upscaler=4\nupscale_quality=999\nupscaler=-1\nupscale_quality=2x\n";
    load_graphics(path.c_str());
    assert(!display.aa&&race_options.draw==100&&race_options.fog==100&&!race_options.max_rivals);
#ifdef __SWITCH__
    assert(display.upscaler==0&&display.upscale_quality==1);
#endif
    fs::remove(path);fs::remove(path+".bak");
    assert(fs::remove(dir));
    // A missing SD directory leaves the live setting in effect.
    load_graphics(path.c_str());
    assert(graphics_options(0,-1,rows,7)==6);
    assert(display.modern_ui&&display.smooth_ui&&!display.hd_ui);
    assert(nfs4vita::last.find("session only")!=std::string::npos);
    std::puts("PASS handheld live settings, persistence, backup and missing storage");
}
