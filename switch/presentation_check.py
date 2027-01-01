"""Compare the Switch boot, movie and native blits with a pixel-centred reference."""
import argparse
import os
from pathlib import Path
import sys
import tempfile

import graphics_check as gl

sys.path.insert(0, str(gl.ROOT/'vita'))
from shaders import extract


def test_source():
    base = gl.ROOT/'external/RecompOne/RecompOne.Runtime/Gpu/Backends/Common'
    shader = extract((base/'GlShaders.cs').read_text(encoding='utf-8-sig'))
    # Exercise the same blit, shaders and EGL test surface as the light checks.
    source = (
        'GLuint show15,vram_tex,destination;\nu16 vram[512][1024];\n' +
        gl.region('const float quad[]', 'unsigned scene_draws=') +
        gl.region('GLuint texture(', 'void upload(') +
        (gl.ROOT/'switch/presentation.inc').read_text(encoding='utf-8') +
        '\n#define __SWITCH__\n' + gl.region('void blit(', 'bool create_surface(') +
        gl.region('bool active=false,rgb24=false;', 'EGLDisplay device;') +
        'unsigned scene_number=1;\n' +
        gl.region('bool create_surface(', 'bool overlaps(') +
        gl.region('static GLuint pause_image=', '#endif\nvoid blit(') +
        'namespace shader {constexpr char FullscreenVs120[]=R"GLSL(' + shader['FullscreenVs120'] + ')GLSL";\n' +
        'constexpr char SwitchSceneAA[]=R"GLSL(' + shader['SwitchSceneAA'] + ')GLSL";}\n' +
        (gl.ROOT/'switch/upscale.inc').read_text(encoding='utf-8').replace(
            '#include "upscale_shaders.inc"', '#include "../switch/upscale_shaders.inc"') + '\n' +
        gl.region('bool graphics_pause_copy(', '#endif\nvoid graphics_target(') +
        '\n#undef __SWITCH__\n' +
        'const char* vs=R"GLSL(' + shader['FullscreenVs120'] + ')GLSL";\n' +
        'const char* fs=R"GLSL(' + shader['PresentFs120'] + ')GLSL";\n'
    ) + r'''
void check_pages(){
    show15=program(vs,fs);
    show_page=program(vs,page_fs);
    vram_tex=texture(0,1024,512);
    glDisable(GL_DITHER);
    std::vector<u8> page(1024*512*4),frame(width*height*4);
    auto run=[&](Rect src,bool movie,bool flip,int seq,bool menu=false){
        const bool native=src.w==width;
        const int w=nfs4::graphics::display.use_full_width(native&&!menu,movie)?width:960;
        std::vector<u8> rgb(src.w*src.h*3);
        std::fill(page.begin(),page.end(),255);
        std::memset(vram,255,sizeof(vram));
        for(int y=0;y<src.h;++y)for(int x=0;x<src.w;++x)for(int c=0;c<3;++c){
            const u8 v=(x*127+y*87+seq*61+c*43)&255;
            rgb[(y*src.w+x)*3+c]=v;
            int row=(src.y+y)&511;
            if(movie){
                reinterpret_cast<u8*>(vram[row])[(2*src.x+3*x+c)&2047]=v;
            }else if(!native)page[(row*1024+((src.x+x)&1023))*4+c]=v;
        }
        GLuint tex=vram_tex;
        if(native){
            tex=texture(0,width,height,true);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,width,height,0,GL_RGB,GL_UNSIGNED_BYTE,rgb.data());
        }else if(!movie){
            bind(0,vram_tex);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,1024,512,GL_RGBA,GL_UNSIGNED_BYTE,page.data());
        }
        glViewport(0,0,w,height);
        blit(tex,src,native?width:1024,native?height:512,flip,movie);
        glReadPixels(0,0,w,height,GL_RGBA,GL_UNSIGNED_BYTE,frame.data());
        assert(!glGetError());
        int peak=0;
        for(int y=0;y<height;++y)for(int x=0;x<w;++x){
            double px=std::clamp((x+.5)*src.w/w-.5,0.,double(src.w-1));
            double py=std::clamp(((flip?height-1-y:y)+.5)*src.h/height-.5,0.,double(src.h-1));
            if(movie&&!nfs4::graphics::display.smooth_movies){
                px=std::round(px);py=std::round(py);
            }
            int i=int(px),j=int(py);
            for(int c=0;c<3;++c){
                auto row=[&](int y){
                    auto p=&rgb[(y*src.w+i)*3+c];
                    return p[0]+(p[i+1<src.w?3:0]-p[0])*(px-i);
                };
                double a=row(j),b=row(std::min(j+1,src.h-1));
                int expected=int(std::round(a+(b-a)*(py-j)));
                peak=std::max(peak,std::abs(expected-frame[(y*w+x)*4+c]));
            }
            assert(frame[(y*w+x)*4+3]==255);
        }
        printf("%s %dx%d flip %d peak RGB difference %d\n",native?"Native":movie?"Movie":"Page",src.w,src.h,flip,peak);
        assert(peak<=(native&&!menu?0:2));
        bind(0,vram_tex);
        GLint mag=0;glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,&mag);
        assert(mag==GL_NEAREST);
        if(native)glDeleteTextures(1,&tex);
    };
    run({320,256,320,240},false,true,1);
    run({1020,510,7,5},false,false,2);
    run({0,256,320,240},true,true,3);
    run({480,0,320,240},true,true,4); // same storage, different contents
    run({1023,511,7,5},true,true,5); // odd pitch, byte and vertical wrap
    run({0,0,width,height},false,true,6);
    run({0,0,width,height},false,true,7,true); // 1280 -> 960 column resolve
    nfs4::graphics::display.smooth_movies=false;
    run({0,256,320,240},true,true,8);
    nfs4::graphics::display.stretch_movies=true;
    run({0,256,320,240},true,true,9);
    nfs4::graphics::display.smooth_movies=true;
    run({0,256,320,240},true,true,10);
    nfs4::graphics::display.stretch_menu=true;
    run({0,0,width,height},false,true,11,true);
    nfs4::graphics::display={};
    // A sloping edge must be filtered only for a racing target. Flat areas
    // must remain unchanged and returning to the menu must reset the uniform.
    {
        GLuint tex=texture(0,width,height,true);
        std::vector<u8> rgba(width*height*4,255);
        for(int y=0;y<height;y++)for(int x=0;x<width;x++)
            if(2*x<y+400)std::fill_n(&rgba[4*(y*width+x)],3,0);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
        glViewport(0,0,width,height);
        for(int mode:{0,1,2,3,-1}){
            nfs4::graphics::display.aa=std::abs(mode);
            blit(tex,{0,0,width,height},width,height,false,false,mode>=0);
            glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,frame.data());
            assert(!glGetError());
            int mixed=0;
            for(int y=0;y<height;y++)for(int x=0;x<width;x++){
                auto i=4*(y*width+x);
                if(std::abs(2*x-y-400)>16||mode<=0)assert(frame[i]==rgba[i]);
                if(frame[i]>0&&frame[i]<255)++mixed;
            }
            assert(mode<=0?mixed==0:mixed>height/2);
            printf("AA %d: %d mixed pixels\n",mode,mixed);
        }
        nfs4::graphics::display.aa=0;
        glDeleteTextures(1,&tex);
    }
    // Change the sampler on retained, new and retired scene textures.
    auto verify_filter=[](GLuint image,GLint expected){
        bind(0,image);
        for(auto target:{GL_TEXTURE_MIN_FILTER,GL_TEXTURE_MAG_FILTER}){
            GLint actual=0;
            glGetTexParameteriv(GL_TEXTURE_2D,target,&actual);
            assert(actual==expected);
        }
    };
    auto atlas=texture(0,4,4,true);atlas_filters.add(atlas);
    verify_filter(atlas,GL_LINEAR);
    nfs4::graphics::display.linear_3d=false;atlas_filters.apply();
    verify_filter(atlas,GL_NEAREST);
    auto next=texture(0,4,4,true);atlas_filters.add(next);
    verify_filter(next,GL_NEAREST);
    atlas_filters.remove(atlas);
    nfs4::graphics::display.linear_3d=true;atlas_filters.apply();
    verify_filter(next,GL_LINEAR);
    verify_filter(atlas,GL_NEAREST);
    verify_filter(vram_tex,GL_NEAREST);
    atlas_filters.remove(next);
    glDeleteTextures(1,&atlas);glDeleteTextures(1,&next);
    puts("PASS Switch live movie filter, menu stretch and 3D sampler changes");
    // Pause overlays can alternate display pages and shrink to a subrect.
    // A second copy must still read the clean image with the same orientation.
    active=true;
    destination=texture(1,width,height);
    auto& a=targets[0];auto& b=targets[1];
    a.view={0,0,320,240};b.view={0,256,320,240};
    a.stamp=1;b.stamp=2;
    assert(!graphics_pause_copy(0,0,320,240,0,256));
    allocate(a);a.valid=a.wide=true;a.scene=1;
    a.aa_resolved=true;
    GLint filter=0;bind(0,a.color);
    glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,&filter);
    assert(filter==GL_LINEAR);
    glClearColor(1,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);glScissor(0,0,width,height/2);
    glClearColor(0,1,0,1);glClear(GL_COLOR_BUFFER_BIT);
    assert(!graphics_pause_copy(0,0,30,30,4,256));
    assert(graphics_pause_copy(0,0,320,240,0,256));
    assert(pause_image==destination);
    auto verify=[&](Target& dst){
        assert(dst.valid&&dst.wide&&dst.changed&&dst.scene==1&&dst.aa_resolved);
        glBindFramebuffer(GL_FRAMEBUFFER,dst.fbo);
        u8 px[4]{};
        glReadPixels(10,10,1,1,GL_RGBA,GL_UNSIGNED_BYTE,px);
        assert(px[0]==0&&px[1]==255&&px[2]==0);
        glReadPixels(10,height-10,1,1,GL_RGBA,GL_UNSIGNED_BYTE,px);
        assert(px[0]==255&&px[1]==0&&px[2]==0);
    };
    verify(b);
    glClearColor(0,0,1,1);glClear(GL_COLOR_BUFFER_BIT);
    const auto original=destination;
    reserve_blend_destination();
    assert(destination!=original && pause_image==original);
    b.aa_resolved=false; // A reused page must not change the frozen background.
    assert(graphics_pause_copy(16,272,180,140,16,16));
    verify(a);
    end_pause_copy();
    assert(!pause_scene && !pause_image && !glIsTexture(original));
    assert(glIsTexture(destination));
    for(int i=0;i<32;++i){
        a.scene=2+i;
        assert(graphics_pause_copy(0,0,320,240,0,256));
        assert(pause_image==destination && pause_scene==a.scene);
        end_pause_copy();
        assert(!pause_scene && !pause_image && glIsTexture(destination));
    }
    assert(!glGetError());
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    puts("Switch pause background preserved across alternating pages");
    // Reuse the real page, depth and post-processing code. A HUD transition
    // must resolve exactly once, without overwriting the other display page.
    auto& prefs=nfs4::graphics::display;
    race_scale.prepare();
    assert(!race_scale.mode&&!race_scale.scene.color&&!race_scale.intermediate.color);
    race_scale.release();
    // Simulate a driver refusing the extra depth surface. The race must
    // keep its native page, without retrying allocation every frame.
    prefs.upscaler=3;
    const auto supported_depth=target_depth_format;
    target_depth_format=0;
    race_scale.prepare();
    target_depth_format=supported_depth;
    assert(!race_scale.mode&&!race_scale.scene.color&&!race_scale.scene.depth);
    assert(!race_scale.scene.fbo&&!race_scale.intermediate.color);
    race_scale.prepare();
    assert(!race_scale.mode&&race_scale.select(&targets[0],true)==&targets[0]);
    assert(glIsTexture(targets[0].color)&&glGetError()==GL_NO_ERROR);
    race_scale.release();
    puts("PASS Switch native fallback on failed upscaler initialization");
    const int sizes[][2]={{992,558},{854,480},{752,423},{640,360}};
    for(unsigned mode=1;mode<=3;++mode)for(unsigned q=0;q<4;++q){
        prefs.upscaler=mode;
        prefs.upscale_quality=q;
        race_scale.prepare();
        assert(race_scale.mode==mode);
        const auto temp=race_scale.scene.color,extra=race_scale.intermediate.color;
        assert(temp&&!!extra==(mode==3));
        race_scale.prepare();
        assert(race_scale.scene.color==temp);
        for(unsigned i=0;i<3;++i){
            auto& page=targets[i%2];
            race_scale.awaiting_camera=true;
            auto* camera=race_scale.select(&page,true);
            assert(camera!=&page&&camera==race_scale.select(&page,true));
            assert(camera->pixel_w==sizes[q][0]&&camera->pixel_h==sizes[q][1]);
            assert(camera->depth&&camera->view.y==page.view.y);
            glBindFramebuffer(GL_FRAMEBUFFER,camera->fbo);
            glViewport(0,0,camera->pixel_w,camera->pixel_h);
            glDisable(GL_SCISSOR_TEST);
            glClearColor(1,0,i%2,1);
            glClear(GL_COLOR_BUFFER_BIT);
            glEnable(GL_SCISSOR_TEST);
            glScissor(0,0,camera->pixel_w,camera->pixel_h/2);
            glClearColor(0,1,i%2,1);
            glClear(GL_COLOR_BUFFER_BIT);
            camera->scene=100+i;
            assert(race_scale.select(&page,false)==&page);
            assert(!race_scale.page&&page.scene==100+i&&page.changed);
            GLint vp[4],fb;
            glGetIntegerv(GL_VIEWPORT,vp);
            glGetIntegerv(GL_FRAMEBUFFER_BINDING,&fb);
            assert(unsigned(fb)==page.fbo&&vp[2]==1280&&vp[3]==720);
            // A one-pixel HUD detail stays on the native page after presentation.
            glEnable(GL_SCISSOR_TEST);glScissor(4,4,1,1);
            glClearColor(1,1,1,1);glClear(GL_COLOR_BUFFER_BIT);
            glDisable(GL_SCISSOR_TEST);
            race_scale.finish();
            u8 rgb[8]{};
            glReadPixels(4,4,2,1,GL_RGBA,GL_UNSIGNED_BYTE,rgb);
            assert(rgb[0]==255&&rgb[1]==255&&rgb[2]==255);
            assert(rgb[4]==0&&rgb[5]==255&&rgb[6]==255*(i%2));
            glReadPixels(4,height-1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgb);
            assert(rgb[0]==255&&rgb[1]==0&&rgb[2]==255*(i%2));
            if(i){
                glBindFramebuffer(GL_FRAMEBUFFER,targets[1-i%2].fbo);
                glReadPixels(4,4,2,1,GL_RGBA,GL_UNSIGNED_BYTE,rgb);
                assert(rgb[6]==255*(1-i%2));
            }
            assert(!glGetError());
        }
        race_scale.release();
        assert(!glIsTexture(temp)&&(!extra||!glIsTexture(extra)));
    }
    prefs={};
    puts("PASS all 12 camera upscales, alternating pages, orientation and native HUD");
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    glViewport(0,0,width,height);
}
'''
    main = gl.code.replace('int test(){', source+'\nint test(){', 1)
    assert '    init_light_program();' in main
    return ('#include <cstring>\n#include <vector>\n#define __SWITCH__\n'
            '#include "../shared/graphics/display_options.hpp"\n#undef __SWITCH__\n' +
            main.replace('    init_light_program();', '    check_pages();\n    init_light_program();', 1))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', type=Path, default=Path('clang++'))
    parser.add_argument('--angle', type=Path, required=os.name=='nt')
    parser.add_argument('--headers', type=Path)
    gl.code = test_source()
    with tempfile.TemporaryDirectory(prefix='nfs4-switch-pages-') as folder:
        gl.test(parser.parse_args(), Path(folder))
