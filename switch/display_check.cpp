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

int main(){
    namespace fs=std::filesystem;
    using namespace nfs4::graphics;
    const auto nonce=std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir=fs::temp_directory_path()/("nfs4-display-"+std::to_string(nonce));
    assert(fs::create_directory(dir));
    const auto path=(dir/"graphics.cfg").string();
    char rows[12][32]{};
    auto check=[&](bool defaults){
        assert(graphics_options(-1,0,rows,7)==6);
        const char* values[]={
            defaults?"SMOOTH UI|ON":"SMOOTH UI|OFF",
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
    check(false);
    // A restart between the two SD renames still recovers all settings.
    fs::rename(path,path+".bak");
    load_graphics(path.c_str());
    check(false);
    for(int i=5;i>=0;--i)assert(graphics_options(i,-1,rows,7)==6);
    load_graphics(path.c_str());
    check(true);
    std::ofstream(path,std::ios::binary)<<"unknown=0\nsmooth_ui=01\nwide_hud=0\r\n";
    load_graphics(path.c_str());
    assert(display.smooth_ui&&!display.wide_hud);
    assert(graphics_options(-1,0,rows,11)==10);
    assert(!std::strcmp(rows[6],"ANTI-ALIASING|OFF"));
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
    assert(!std::strcmp(rows[8],"ANTI-ALIASING|OFF"));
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
    assert(!std::strcmp(rows[6],"ANTI-ALIASING|FXAA"));
#else
    assert(!std::strcmp(rows[6],"ANTI-ALIASING|SSAA 2X"));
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
    assert(!display.smooth_ui&&nfs4vita::last.find("session only")!=std::string::npos);
    std::puts("PASS handheld live settings, persistence, backup and missing storage");
}
