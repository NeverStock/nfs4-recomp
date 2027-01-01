"""Exercise the Switch menu shader, packed palettes and hardware blending on GLES."""
import argparse
import os
from pathlib import Path
import tempfile

import graphics_check as gl


def test_source():
    codec = (gl.ROOT/'vita/race_scene_render.hpp').read_text(encoding='utf-8')
    stream = (gl.ROOT/'switch/scene.inc').read_text(encoding='utf-8')
    finish = codec[codec.index('        static void finish('):codec.index('        static void extent(')]
    source = (
        'GLuint vram_tex;\nu16 vram[512][1024];\nRect dirty{0,0,1024,512};\n' +
        gl.region('GLuint texture(', '#ifdef __SWITCH__\n#include "../switch/presentation.inc"') +
        gl.region('void vertex_attributes(', 'void submit(') +
        '#define __SWITCH__\n' + gl.region('struct DrawBatch', '#ifdef __SWITCH__\n#include "../switch/menu.inc"') +
        gl.region('const char scene_vs[]', 'struct SceneProgram') + finish +
        stream[stream.index('static constexpr int cutout_light='):stream.index('struct ViewStream')] +
        '#undef __SWITCH__\n' + (gl.ROOT/'switch/menu.inc').read_text(encoding='utf-8')
    ) + r'''
void check_cutout(){
    // The midpoint of opaque red, half-covered blue and two empty
    // texels must receive no green from the transparent side of the edge.
    u32 tile[16]={};
    tile[5]=0xff0000ff;tile[6]=0x80ff0000;tile[9]=tile[10]=0x0000ff00;
    u32 panel[25]={};
    finish(tile,2,2,true,true,panel);
    assert(panel[12] == 0x60200040);
    finish(tile,2,2,true,true,nullptr);
    assert(tile[6]==0x80800000 && tile[9]==0);
    GLuint tex=texture(0,4,4,true),p=program(scene_vs,scene_fs);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,4,4,GL_RGBA,GL_UNSIGNED_BYTE,tile);
    glUseProgram(p);
    const float basis[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    glUniformMatrix4fv(glGetUniformLocation(p,"uBasis"),1,GL_FALSE,basis);
    glUniform1f(glGetUniformLocation(p,"uLightScale"),1);
    const GLfloat corners[]={-1,-1,3,-1,-1,3};
    for(GLuint i=0;i<8;i++)glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,corners);
    glVertexAttrib4f(glGetAttribLocation(p,"aColor"),1,1,1,1);
    glVertexAttrib2f(glGetAttribLocation(p,"aUV"),.5f,.5f);
    glViewport(0,0,1,1);
    glDisable(GL_DEPTH_TEST);glDisable(GL_SCISSOR_TEST);
    glClearColor(0,0,0,1);
    auto check=[&](bool blend,float cutoff,int red,int blue){
        glClear(GL_COLOR_BUFFER_BIT);
        glUniform1i(glGetUniformLocation(p,"uTranslucent"),blend);
        glUniform1f(glGetUniformLocation(p,"uCutoff"),cutoff);
        if(blend){glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);}
        else glDisable(GL_BLEND);
        glDrawArrays(GL_TRIANGLES,0,3);
        u8 out[4];glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,out);
        assert(!glGetError() && std::abs(out[0]-red)<=2 && out[1]==0 && std::abs(out[2]-blue)<=2);
    };
    check(true,0,64,32);
    check(false,.3f,170,85);
    check(false,.5f,0,0);
    // Frame and window share a bitmap on the Z3. The reflection between
    // the two passes must never shine through a partially faded seam.
    auto classify=[](u16 a,u16 b,int mode=0){
        return nfs4switch::car_blend(mode,7,2,8,2,[&](int x,int y){
            assert(y==2);return x==7?a:b;
        });
    };
    const int glass=classify(0x2108,0x8000);
    assert(glass==nfs4switch::masked_glass);
    assert(classify(0,0x8000)==0 && classify(0x8000,0x8010)==0);
    assert(classify(1,2)==0 && classify(1,0x8000,2)==2);
    u32 masks[4]={texture_colour(0x2108,1,-1),texture_colour(0x8000,1,-1),
                  texture_colour(0x2108,2,glass),texture_colour(0x8000,2,glass)};
    assert(masks[0]==0xff424242 && !masks[1] && !masks[2] && masks[3]==0xff000000);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,2,2,GL_RGBA,GL_UNSIGNED_BYTE,masks);
    glEnable(GL_DEPTH_TEST);
    glClearDepthf(1.f);
    for(int i=0;i<=128;i++){
        const float u=(.5f+i/128.f)/4;
        glClearColor(136.f/255,136.f/255,136.f/255,1);
        glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        for(int mode:{-1,glass}){
            scene_blend(mode);
            glDepthMask(mode<0?GL_TRUE:GL_FALSE);
            glUniform1i(glGetUniformLocation(p,"uTranslucent"),mode>=0);
            glUniform1f(glGetUniformLocation(p,"uCutoff"),scene_cutoff(mode,true));
            glVertexAttrib2f(glGetAttribLocation(p,"aUV"),u,(mode<0?.5f:1.5f)/4);
            glDrawArrays(GL_TRIANGLES,0,3);
        }
        u8 out[4];glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,out);
        assert(!glGetError());
        for(int c=0;c<3;c++){
            if(out[c]<64||out[c]>70)std::fprintf(stderr,"Car window sample %d channel %d: %u\n",i,c,unsigned(out[c]));
            assert(out[c]>=64&&out[c]<=70);
        }
    }
    puts("PASS Switch car glass and frame, 129 subpixel samples without light or dark seams");
    // Across a distance-palette transition the same leaf must have the same
    // silhouette as a single pass. Outside the mask even a bright upper
    // palette must leave the background untouched. Inside, keep both shares.
    const u32 leaves[]={0xff406020,0,0xff80c060,0};
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,2,2,GL_RGBA,GL_UNSIGNED_BYTE,leaves);
    glClearColor(17.f/255,42.f/255,78.f/255,1);
    int mismatches=0,largest=0;
    for(int level=0;level<4;++level)for(int step=1;step<4;++step){
        const float lo=depth_palette::levels[level],hi=depth_palette::levels[level+1];
        const depth_palette::Split split(lo+(hi-lo)*step*.25f);
        const float weight=split.weight/256.f;
        for(int i=0;i<=64;++i){
            glDepthMask(GL_TRUE);
            glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
            for(int layer=0;layer<2;++layer){
                const int mode=scene_layer_blend(-1,layer==0,true,true);
                scene_blend(mode);
                glDepthMask(layer==0?GL_TRUE:GL_FALSE);
                glUniform1i(glGetUniformLocation(p,"uTranslucent"),mode>=0);
                glUniform1f(glGetUniformLocation(p,"uCutoff"),scene_cutoff(mode,true));
                const float light=layer?weight:1-weight;
                glVertexAttrib4f(glGetAttribLocation(p,"aColor"),light,light,light,1);
                glVertexAttrib2f(glGetAttribLocation(p,"aUV"),(.5f+i/64.f)/4,(layer+.5f)/4);
                glDrawArrays(GL_TRIANGLES,0,3);
            }
            u8 out[4];glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,out);
            assert(!glGetError());
            const int bg[]={17,42,78};
            int outside=0,inside=0;
            for(int c=0;c<3;c++){
                const int lower=(leaves[0]>>(8*c))&255,upper=(leaves[2]>>(8*c))&255;
                const int expected=int(lower*(1-weight)+upper*weight+.5f);
                outside=std::max(outside,std::abs(int(out[c])-bg[c]));
                inside=std::max(inside,std::abs(int(out[c])-expected));
            }
            // The half-texel tie may round either way, but cannot leak light.
            const int error=i<32?inside:i>32?outside:std::min(inside,outside);
            mismatches+=error>2;
            largest=std::max(largest,error);
        }
    }
    std::fprintf(stderr,"Distance palette edges: %d/780 mismatches, max channel error %d\n",mismatches,largest);
    assert(mismatches==0);
    assert(scene_layer_blend(0,false,false,true)==1 && scene_layer_blend(2,false,false,true)==2);
    scene_blend(0);
    GLint func=0;
    glGetIntegerv(GL_DEPTH_FUNC,&func);
    assert(func==GL_LEQUAL);
    scene_blend(-1);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    puts("PASS Switch foliage cutouts across all four distance palette transitions");
    glDisableVertexAttribArray(0);
    glUseProgram(0);glDeleteProgram(p);glDeleteTextures(1,&tex);
    glViewport(0,0,width,height);
    puts("PASS Switch race cutout and translucent edges, including panel coverage");
}
void check_menu(){
    constexpr int W=7,H=13;
    Target rt{};rt.view={0,0,W,H};
    batch.target=&rt;batch.clip=rt.view;
    glViewport(0,0,W,H);
    glDisable(GL_DITHER);
    glClearColor(40.f/255,80.f/255,120.f/255,1);glClear(GL_COLOR_BUFFER_BIT);
    frontend::init();
    vram_tex=texture(0,1024,512);
    // Opaque red, STP green, transparent key and STP black. High indices
    // exercise the top bit of a packed word as well as both palette bases.
    const u16 words[]={0x001f,0x8200,0,0x8000};
    const int indices[]={11,6,3,15,143,241,99,202};
    for(int i=0;i<4;++i){
        vram[42][80+indices[i]]=vram[42][80+indices[i+4]]=words[i];
        vram[273][64]|=indices[i]<<(4*i);
        vram[273][128+i/2]|=indices[i+4]<<(8*(i%2));
        vram[273][192+i]=words[i];
    }
    upload();
    auto quad=[](int x,int y,int fmt,int op,float u){
        for(int i:{0,1,2,2,1,3}){
            GpuVertex v{{float(x+(i&1)),float(y+(i>>1))},1,float(op),{128,128,128},
                         42*64+5,float(fmt*128+17+fmt),{0,17,3,17},{u,17}};
            if(fmt<0){v.page=32768;v.color[0]=100;v.color[1]=4;v.color[2]=16;}
            batch.vertices.push_back(v);
        }
    };
    const int ops[]={0,1,2,4};
    for(int y=0;y<12;++y)for(int x=0;x<W;++x)quad(x,y,y/4,ops[y%4],x*.5f);
    for(int x=0;x<2;++x){quad(x,12,0,0,0);quad(x,12,1,1,1);quad(x,12,2,4,1);}
    // Cross a triangle/line boundary with an off-screen segment, then
    // subtract from an earlier quad without ending the stream.
    batch.menu=true;
    batch.menu_mode(false,true);
    auto a=batch.vertices.front();a.pos[0]=-2;
    batch.vertices.push_back(a);a.pos[1]+=1;batch.vertices.push_back(a);
    batch.menu_mode(true,false);
    quad(1,12,-1,3,0);
    assert(batch.spans.size()==2);
    frontend::draw();
    GLint bound=-1;glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&bound);
    assert(!bound&&batch.spans.empty());
    u8 pixels[H][W][4];
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    assert(!glGetError());
    int peak=0;
    auto check=[&](int x,int y,int c,float expected){
        int actual=pixels[y][x][c],delta=std::abs(actual-int(std::round(expected)));
        if(delta>1){fprintf(stderr,"Menu (%d,%d) channel %d: got %d expected %.2f\n",x,y,c,actual,expected);std::abort();}
        peak=std::max(peak,delta);
    };
    for(int c=0;c<3;++c){
        const float bg=40*(c+1),red=c==0?255:0,green=c==1?132:0;
        for(int y=0;y<12;++y){
            auto blend=[&](float src){
                switch(ops[y%4]){
                case 0:return src;case 1:return (src+bg)*.5f;case 2:return bg+src;default:return bg+src*.25f;
                }
            };
            float colors[]={red,blend(green),bg,blend(0)};
            for(int x=0;x<W;++x)check(x,y,c,(colors[x/2]+colors[(x+1)/2])*.5f);
        }
        float layered=.5f*red+.75f*green;
        check(0,12,c,layered);
        check(1,12,c,std::max(0.f,layered-(c==0?100:c==1?4:16)));
    }
    printf("PASS Switch menu 4/8/16 bpp, 86 RGB samples including key, STP, overlap and subtraction. Peak delta %d\n",peak);
    // Two adjacent glyphs with the same UV and different filtering share
    // one batch. The nearest sample must retain the original texel.
    batch.vertices.clear();
    batch.menu_mode(false,false);
    quad(0,0,0,16,.25f);
    quad(1,0,0,0,.25f);
    frontend::draw();
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    check(0,0,0,255);check(0,0,1,0);
    check(1,0,0,255*.75f);check(1,0,1,132*.25f);
    puts("PASS Switch nearest and smooth UI in one batch");
    // A constant upper UV bound can arrive a fraction below 4 at the
    // fragment. The bilinear tap must still use word 1, lane 0.
    vram[273][65]=indices[0];
    dirty={65,273,1,1};upload();
    batch.vertices.clear();
    batch.menu_mode(false,false);
    quad(2,0,0,0,4.f);
    for(auto& v:batch.vertices)v.bounds[2]=3.99999f;
    frontend::draw();
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    check(2,0,0,255);check(2,0,1,0);check(2,0,2,0);
    puts("PASS Switch packed palette edge at fractional UV bound");
    // The four texels alternate between paint, subtractive colour, a hole
    // and black STP. Move a clipped strip across both viewport boundaries.
    glClearColor(40.f/255,200.f/255,120.f/255,1);
    glClearDepthf(.5f);
    glDepthFunc(GL_LEQUAL);
    for(int x=-4;x<=W;++x){
        glDisable(GL_SCISSOR_TEST);glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        for(int row=0;row<3;++row){
            GpuVertex v[4];
            for(int j=0;j<4;++j){
                v[j]={{float(x+4*(j&1)),float(row+(j>>1))},1,.75f,{128,128,128},
                      42*64+5,float(row*128+17+row),{0,17,3,17},{(j&1)?3.5f:-.5f,17}};
            }
            frontend::draw_effect(v,4,rt.view,rt.view,3,true);
            for(auto& p:v){p.pos[1]+=4;p.depth=.25f;}
            frontend::draw_effect(v,4,rt.view,rt.view,3,true);
        }
        glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        for(int j=0;j<W;++j)for(int y=0;y<3;++y)for(int c=0;c<3;++c){
            const int bg=c==0?40:c==1?200:120;
            int value=bg;
            if(j==x)value=c==0?255:0;
            if(j==x+1&&c==1)value-=132;
            check(j,y,c,value);
            check(j,y+4,c,bg);
        }
        assert(!glGetError());
    }
    puts("PASS Switch depth-tested subtraction, keyed and opaque pixels at both screen edges");
    // A palette at the right edge wraps into the same VRAM row. A single
    // opaque entry, even if unused by this quad, must prevent the shortcut.
    constexpr unsigned clean=43*64+63,mixed=42*64+5;
    for(int i=0;i<8;++i)
        vram[43][(1008+indices[i])&1023]=words[i%4]?u16(words[i%4]|0x8000):0;
    assert(frontend::subtract_only(17,clean));
    assert(frontend::subtract_only(146,clean));
    assert(!frontend::subtract_only(275,clean));
    assert(!frontend::subtract_only(17,mixed));
    assert(!frontend::subtract_only(146,mixed));
    vram[43][239]=1; // index 255
    assert(frontend::subtract_only(17,clean));
    assert(!frontend::subtract_only(146,clean));
    vram[43][239]=0;
    dirty={0,43,1024,1};upload();
    // Compare the original ordered strips against a single triangle list.
    // Vary page, format, colour and depth inside each run. The last quad
    // should affect only the run with the depth test turned off.
    u8 reference[H][W][4];
    for(unsigned op:{1u,2u,3u,4u})for(bool depth:{false,true}){
        auto clear=[](){
            glDisable(GL_SCISSOR_TEST);glDepthMask(GL_TRUE);
            glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        };
        clear();
        std::vector<GpuVertex> tris;
        const Rect clip{1,1,W-2,H-2};
        for(int k=0;k<5;++k){
            const int fmt=k%(op==3?2:3);
            GpuVertex strip[4];
            for(int i=0;i<4;++i){
                strip[i]={{float(k-2+6*(i&1)),float(2*k+5*(i>>1))},1,k==4?.25f:.75f,
                          {float(16+8*k),float(64-8*k),96},float(op==3?clean:mixed),
                          float(fmt*128+17+fmt),{0,17,3,17},{(i&1)?3.5f:-.5f,17}};
            }
            frontend::draw_effect(strip,4,clip,rt.view,op,depth);
            for(int i:{0,1,2,2,1,3})tris.push_back(strip[i]);
        }
        glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,reference);
        clear();
        frontend::draw_effect(tris.data(),int(tris.size()),clip,rt.view,op,depth,true);
        glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        assert(!glGetError());
        for(int y=0;y<H;++y)for(int x=0;x<W;++x)for(int c=0;c<4;++c)
            check(x,y,c,reference[y][x][c]);
    }
    puts("PASS Switch effect batches vs overlapping strips, blend 1/2/3/4, depth and wrapped CLUT");
    glDisable(GL_DEPTH_TEST);glDisable(GL_SCISSOR_TEST);glDepthMask(GL_TRUE);glViewport(0,0,width,height);
}
'''
    main = gl.code.replace('int test(){', source + '\nint test(){', 1)
    assert '    init_light_program();' in main
    return '#include <vector>\n#include "texture_decode.hpp"\n#include "depth_palette.hpp"\n#include "../switch/car_glass.hpp"\n#include "../switch/effect_page.hpp"\n' + main.replace(
        '    init_light_program();', '    check_menu();\n    check_cutout();\n    init_light_program();', 1)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', type=Path, default=Path('clang++'))
    parser.add_argument('--angle', type=Path, required=os.name=='nt')
    parser.add_argument('--headers', type=Path)
    gl.code = test_source()
    with tempfile.TemporaryDirectory(prefix='nfs4-switch-menu-') as folder:
        gl.test(parser.parse_args(), Path(folder))
