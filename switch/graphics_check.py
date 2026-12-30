"""Check Switch window initialization and light rendering on a host EGL surface."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
renderer = (ROOT/'vita/renderer.cpp').read_text(encoding='utf-8')


def region(begin, end):
    start = renderer.index(begin)
    return renderer[start:renderer.index(end, start)]


# Exercise the Switch initialization branch with a native window of known size.
# On the console the EGL window can report 0 x 0 before the first swap.
window_start = '    frontend::init();\n#endif\n'
window_init = region(window_start, '    log_line("GLES surface')[len(window_start):]
code = r'''
#include <algorithm>
#include <array>
#include <cstdio>
#include <cmath>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include "renderer.hpp"
namespace nfs4vita{
#define log_line(...) std::printf(__VA_ARGS__)
void unavailable(const char* msg,unsigned value=0){std::puts(msg);std::abort();}
void finish_lights();
void flush_batch(){finish_lights();}
struct ProbeMemory {
    u16 words[64]{};
    u16 ReadU16(u32 offset){return words[offset/2];}
    void WriteU16(u32 offset,u16 value){words[offset/2]=value;}
};
''' + (
    region('constexpr int width=1280', '#else\nconstexpr int width=960') +
    region('struct GpuVertex', 'Rect display') +
    region('GLuint compile(', 'GLuint texture(') +
    (ROOT/'switch/graphics.inc').read_text(encoding='utf-8') + '\n' +
    region('static Target* shown=', '\n#endif').replace('Memory& m','ProbeMemory& m')
) + r'''
int test(){
    auto device=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    assert(eglInitialize(device,nullptr,nullptr));
    assert(eglBindAPI(EGL_OPENGL_ES_API));
    EGLConfig cfg{};EGLint n=0;
    const EGLint attrs[]={EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_DEPTH_SIZE,24,EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_NONE};
    const EGLint sz[]={EGL_WIDTH,width,EGL_HEIGHT,height,EGL_NONE};
    const EGLint version[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    assert(eglChooseConfig(device,attrs,&cfg,1,&n)&&n>0);
    const auto surface=eglCreatePbufferSurface(device,cfg,sz);
    auto ctx=eglCreateContext(device,cfg,EGL_NO_CONTEXT,version);
    assert(eglMakeCurrent(device,surface,surface,ctx));
    puts((const char*)glGetString(GL_RENDERER));
    {
        glViewport(0,0,0,0);
        struct Window { u32 w, h; } native{1280,720};
        auto* window=&native;
        auto nwindowGetDimensions=[](Window* win,u32* w,u32* h){
            *w=win->w; *h=win->h; return 0;
        };
        auto R_FAILED=[](int rc){return rc!=0;};
        auto eglQuerySurface=[](EGLDisplay,EGLSurface,EGLint,EGLint* out){*out=0;return EGL_TRUE;};
#define __SWITCH__
''' + window_init + r'''
#undef __SWITCH__
        GLint viewport[4]{};
        glGetIntegerv(GL_VIEWPORT,viewport);
        assert(viewport[0]==0&&viewport[1]==0&&viewport[2]==1280&&viewport[3]==720);
        puts("Switch window 1280 x 720 with initial EGL size 0 x 0 passed");
    }
    init_light_program();
    Target rt{};rt.view={320,256,320,240};
    Style s{};s.l=320;s.t=256;s.r=639;s.b=495;
    Vertex v[4]{};
    v[0].light=LightShape::Star;
    v[0].r=255;
    glDisable(GL_DITHER);
    glClearColor(0,0,0,1);
    float peak=0,delta=0;
    for(int i=0;i<256;++i){
        const float x=400+i/256.f,y=288+((17*i)%256)/256.f;
        v[0].x=x;v[0].y=y;
        glClear(GL_COLOR_BUFFER_BIT);
        assert(draw_light(rt,v,4,s));
        flush_batch();
        uint8_t pixels[16*16*4];
        glReadPixels(316,92,16,16,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        assert(!glGetError());
        float sum=0,cx=0,cy=0;
        for(int j=0;j<256;++j){
            float a=pixels[4*j]/255.f;
            sum+=a;cx+=a*(316.5f+j%16);cy+=a*(92.5f+j/16);
        }
        assert(sum>11.95f&&sum<12.05f);
        delta=std::max(delta,std::abs(sum-12));
        peak=std::max(peak,std::hypot((x+.5f-320)*4-cx/sum,(y+.5f-256)*3-cy/sum));
    }
    printf("256 stars, max centroid error %f, max area error %f\n",peak,delta);
    assert(peak<.02f);
    glClear(GL_COLOR_BUFFER_BIT);
    for(int i=0;i<257;++i){
        v[0].x=324+float(i);v[0].y=289;
        assert(draw_light(rt,v,4,s));
        assert(lights.used==6*((i%256)+1));
    }
    // The first run has been submitted, while the final star is pending.
    uint8_t sample[4]{};
    glReadPixels(18,100,1,1,GL_RGBA,GL_UNSIGNED_BYTE,sample);
    assert(sample[0]>240);
    flush_batch();
    glReadPixels(1042,100,1,1,GL_RGBA,GL_UNSIGNED_BYTE,sample);
    assert(sample[0]>240&&!lights.used);
    puts("257-star run crossed the batch boundary with both endpoints visible");
    s.semi=true;s.page=32;
    v[0].light=LightShape::Ray;v[0].x=400;v[0].y=288;
    v[1]=v[0];v[1].x+=30;v[1].r=0;
    for(int close=0;close<=1;++close){
        glClearDepthf(.5f);glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        v[0].inv_depth=v[1].inv_depth=close?.6f:.4f;
        assert(draw_light(rt,v,2,s));
        flush_batch();
        uint8_t center[4]{};
        glReadPixels(330,96,1,1,GL_RGBA,GL_UNSIGNED_BYTE,center);
        printf("ray at depth %d: %d\n",close,center[0]);assert(!glGetError());
        assert(close?center[0]>150:!center[0]);
    }
    // Mark the 25 centres only. This rejects a vertical flip, a wrong page
    // offset and integer rounding at the edges of the previous target.
    ProbeMemory memory;
    shown=&rt;rt.valid=rt.wide=true;
    for(int x:{0,120,319})for(int y:{0,70,239}){
        memory.WriteU16(8,x);memory.WriteU16(10,y);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0,0,0,0);glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glClearColor(1,1,1,1);
        for(int j=-2;j<=2;++j)for(int i=-2;i<=2;++i){
            glScissor(4*(x+i)+2,3*(y+j)+1,1,1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        for(bool modified:{false,true}){
            rt.changed=modified;
            graphics_sun_probe(memory,32,0);
            for(int j=-2;j<=2;++j)for(int i=-2;i<=2;++i){
                const bool lit=!modified&&unsigned(x+i)<320&&unsigned(y+j)<240;
                assert(memory.ReadU16(32+2*((j+2)*5+i+2))==(lit?0x7fff:0));
            }
        }
    }
    assert(!glGetError());
    puts("450 sun visibility samples passed, including clipped and stale surfaces");
    eglMakeCurrent(device,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroyContext(device,ctx);
    eglDestroySurface(device,surface);
    eglTerminate(device);
    puts("PASS Switch light shaders on host GLES 2.0");
    return 0;
}
}
int main(){return nfs4vita::test();}
'''


def test(args, folder):
    source = folder/'lights.cpp'
    source.write_text(code, encoding='utf-8')
    options = ['-std=c++17', '-O2', '-I'+str(ROOT/'vita')]
    if args.headers:
        options.append('-I'+str(args.headers.resolve()))
    env = os.environ.copy()
    if os.name == 'nt':
        exe = folder/'lights.exe'
        options.append('-static')
        libs = []
        for dll, prefix in [('libEGL', 'egl'), ('libGLESv2', 'gl')]:
            names = sorted(set(re.findall(r'\b('+prefix+r'[A-Z]\w+)\(', code)))
            definition = folder/(dll+'.def')
            definition.write_text('LIBRARY '+dll+'.dll\nEXPORTS\n'+'\n'.join(names)+'\n')
            lib = folder/(dll+'.a')
            subprocess.run([args.compiler.with_name('llvm-dlltool.exe'), '-m', 'i386:x86-64',
                            '-d', definition, '-l', lib], check=True)
            libs.append(lib)
        env['PATH'] = os.pathsep.join([str(args.angle.resolve()), env['PATH']])
    else:
        exe = folder/'lights'
        libs = ['-lEGL', '-lGLESv2']
    subprocess.run([args.compiler, *options, source, *libs, '-o', exe], check=True)
    subprocess.run([exe], check=True, cwd=folder, env=env)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', type=Path, default=Path('clang++'),
                        help='C++ compiler, llvm-mingw clang++ on Windows')
    parser.add_argument('--angle', type=Path, required=os.name=='nt',
                        help='Directory containing libEGL.dll and libGLESv2.dll')
    parser.add_argument('--headers', type=Path, help='Directory containing EGL and GLES2 headers')
    with tempfile.TemporaryDirectory(prefix='nfs4-switch-gl-') as directory:
        test(parser.parse_args(), Path(directory))
