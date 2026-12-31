"""Check the Switch atlas draw path, batching and HUD coordinates on host GLES."""
import argparse
import os
from pathlib import Path
import sys
import tempfile

import graphics_check as gl

sys.path.insert(0, str(gl.ROOT/'vita'))
from shaders import extract


def test_source():
    headers = '''
#include <cstring>
#include "menu.hpp"
#include "hud.hpp"
#include "portable_atlas.hpp"
#define __SWITCH__
#include "../shared/graphics/display_options.hpp"
'''
    base = gl.ROOT/'external/RecompOne/RecompOne.Runtime/Gpu/Backends/Common'
    shaders = extract((base/'GlShaders.cs').read_text(encoding='utf-8-sig'))
    renderer = gl.region('GLuint texture(', '#include "../switch/frame_stats.inc"')
    for name in ('presentation', 'menu', 'portable_ui'):
        renderer = renderer.replace(f'#include "../switch/{name}.inc"',
                                    (gl.ROOT/f'switch/{name}.inc').read_text(encoding='utf-8'))
    source = (
        gl.region('Rect display{', 'GLuint compile(') +
        'u16 vram[512][1024]{};\n' + renderer + '#endif\n' +
        'namespace shader {constexpr char FullscreenVs120[]=R"GLSL(' + shaders['FullscreenVs120'] + ')GLSL";}\n' +
        'const char* present=R"GLSL(' + shaders['PresentFs120'] + ')GLSL";\n' +
        (gl.ROOT/'switch/upscale.inc').read_text(encoding='utf-8').replace(
            '#include "upscale_shaders.inc"', '#include "../switch/upscale_shaders.inc"')
    ) + r'''
struct {unsigned effects=0,runs=0;} scene_times;
bool camera_start=false,Display_RaceActive=false,Display_MenuModelFrame=false;
Cutout hud_inset{};
bool drawing_hud(){return false;}
int hud_side(u32){return 0;}
bool opaque_page_region(...){assert(false);return false;}
namespace direct::ui {
unsigned version[]={0,1,1},uploads[3]{};
bool atlas_pixels(unsigned index,unsigned& revision,Upload upload){
    if(revision!=version[index]){
        const int side=atlas_size(index);
        std::vector<u32> bytes(side*side);
        if(index==1){
            bytes[218*side+731]=0xff0000ff;
            bytes[218*side+732]=0x80ff0000;
        }else bytes[81*side+130]=revision?0xff00ffff:0xff00ff00;
        upload(reinterpret_cast<const u8*>(bytes.data()),side);
        revision=version[index];
        ++uploads[index];
    }
    return true;
}
}
''' + gl.region('void flush_batch(){', 'void check_egl(') + gl.region(
        'bool graphics_draw(', '#ifdef __SWITCH__\nstatic Target* shown=') + r'''
void check_ui(){
    portable_ui::init();frontend::init();
    active=true;dirty={};
    vram_tex=texture(0,1024,512);
    auto& rt=targets[0];rt.view={320,256,320,240};rt.valid=true;rt.stamp=1;
    allocate(rt);
    glDisable(GL_DITHER);glClearColor(0,0,0,0);glClear(GL_COLOR_BUFFER_BIT);
    Style s{};s.l=320;s.t=256;s.r=639;s.b=495;s.raw=true;s.tex=true;s.ui_atlas=1;
    auto draw=[&](int x,int y,float u=731.5f,float v=218.5f,int count=4){
        Vertex p[4]{};
        for(int i=0;i<count;++i){
            p[i].x=320+x+8*(i&1);p[i].y=256+y+4*(i&2);
            p[i].u=u;p[i].v=v;p[i].r=s.ui_atlas?64:0;p[i].g=255;
        }
        assert(graphics_draw(p,count,s,0,true));
    };
    auto pixel=[](int x,int y,int red,int green,int blue,int alpha=0){
        u8 rgba[4]{};
        glReadPixels(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
        assert(!glGetError());
        assert(std::abs(rgba[0]-red)<=2&&std::abs(rgba[1]-green)<=2&&
               std::abs(rgba[2]-blue)<=2&&rgba[3]==alpha);
    };
    // Raw red beneath half-alpha blue. A clipped, tinted triangle forces a
    // separate batch. The PS1 mask and depth must survive the overlay.
    draw(10,0);draw(10,0,732.5f);
    assert(batch.vertices.size()==12&&ui_batches==0);
    s.l=321;s.t=257;s.raw=false;draw(0,0,731.5f,218.5f,3);
    assert(batch.vertices.size()==3&&ui_batches==1);
    flush_batch();
    pixel(42,6,127,0,128);pixel(3,3,0,0,0);pixel(4,2,0,0,0);pixel(4,3,128,0,0);
    GLboolean write;glGetBooleanv(GL_DEPTH_WRITEMASK,&write);
    assert(!write&&!glIsEnabled(GL_DEPTH_TEST)&&!glIsEnabled(GL_BLEND));
    // An original green primitive between two modern quads retains its order.
    s.l=320;s.t=256;draw(0,10);
    s.ui_atlas=0;s.tex=false;draw(0,10);
    s.ui_atlas=1;s.tex=true;s.raw=true;draw(0,10,732.5f);
    flush_batch();pixel(4,32,0,127,128,255);
    // The controller art remains linear in Modern mode even if the game's
    // original bitmap sampler uses nearest filtering.
    nfs4::graphics::display.smooth_ui=nfs4::graphics::display.hd_ui=false;
    draw(10,10,732.f);flush_batch();pixel(44,32,96,0,96);
    // A map can change before earlier draws have reached the GPU.
    s.ui_atlas=2;draw(0,20,130.5f,81.5f);
    ++direct::ui::version[2];
    draw(10,20,130.5f,81.5f);draw(20,20,130.5f,81.5f);
    flush_batch();pixel(4,63,0,255,0);pixel(44,63,255,255,0);pixel(84,63,255,255,0);
    assert(direct::ui::uploads[2]==2);
    // Resolve a 360p camera before drawing a native, centered guide. No
    // explicit HUD pass is active, as with a guide over the pause screen.
    Display_RaceActive=rt.wide=true;
    show15=program(shader::FullscreenVs120,present);
    nfs4::graphics::display.upscaler=1;
    nfs4::graphics::display.upscale_quality=3;
    race_scale.prepare();race_scale.awaiting_camera=true;
    assert(race_scale.select(&rt,true)==&race_scale.scene);
    assert(race_scale.scene.pixel_h==360);
    glClearColor(0,0,1,1);glClear(GL_COLOR_BUFFER_BIT);
    s.ui_atlas=1;s.anchor=0;draw(0,30);flush_batch();
    assert(!race_scale.page);
    pixel(159,92,0,0,255,255);pixel(160,92,255,0,0,255);
    pixel(183,92,255,0,0,255);pixel(184,92,0,0,255,255);
    s.anchor=-1;draw(0,40);s.anchor=1;draw(312,40);flush_batch();
    pixel(0,122,255,0,0,255);pixel(1279,122,255,0,0,255);
    nfs4::graphics::display.wide_hud=false;
    draw(312,50);flush_batch();
    pixel(1119,152,255,0,0,255);pixel(1120,152,0,0,255,255);
    race_scale.release();
    assert(!dest_copies&&direct::ui::uploads[1]==1);
    puts("\nPASS Switch RGBA atlas, tint, blend, clip, batching, map updates and native HUD");
}
'''
    main = gl.code.replace('void flush_batch(){finish_lights();}', 'void flush_batch();')
    return (headers + main[:main.index('int test(){')] + source +
            main[main.index('int test(){'):main.index('    init_light_program();')] +
            '    check_ui();\n' + main[main.index('    eglMakeCurrent(device,EGL_NO_SURFACE'):
                                       main.index('    puts("PASS Switch')] +
            '    return 0;\n}\n}\nint main(){return nfs4vita::test();}\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', type=Path, default=Path('clang++'))
    parser.add_argument('--angle', type=Path, required=os.name=='nt')
    parser.add_argument('--headers', type=Path)
    gl.code = test_source()
    with tempfile.TemporaryDirectory(prefix='nfs4-switch-ui-') as folder:
        gl.test(parser.parse_args(), Path(folder))
