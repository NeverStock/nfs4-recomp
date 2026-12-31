"""Exercise the Switch's three spatial GLSL passes on a host EGL pbuffer."""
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
    vs = extract((base/'GlShaders.cs').read_text(encoding='utf-8-sig'))['FullscreenVs120']
    # Use the same ES 2 surface, linear textures and quad as the Switch tests.
    setup = gl.code[gl.code.index('int test(){'):gl.code.index('    {\n        glViewport(0,0,0,0);')]
    teardown = gl.code[gl.code.index('    eglMakeCurrent(device,EGL_NO_SURFACE'):gl.code.index('    puts("PASS Switch')]
    return (
        '#include <vector>\n' + gl.code[:gl.code.index('void finish_lights();')] +
        'constexpr int width=1280,height=720;\n' +
        gl.region('const float quad[]', 'unsigned scene_draws=') +
        gl.region('GLuint compile(', 'void upload(') +
        (gl.ROOT/'switch/upscale_shaders.inc').read_text(encoding='utf-8') +
        'constexpr char vs[]=R"GLSL(' + vs + ')GLSL";\n' + setup
    ) + r'''
    glDisable(GL_DITHER);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,quad);
    auto easu=program(vs,upscale_easu_fs),rcas=program(vs,upscale_rcas_fs);
    auto cubic=program(vs,upscale_bicubic_fs);
    using Pixel=std::array<unsigned char,4>;
    using Image=std::vector<Pixel>;
    auto run=[](GLuint prog,const Image& pixels,int w,int h,int ow,int oh){
        GLuint tex=texture(0,w,h,true);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        glViewport(0,0,ow,oh);
        glUseProgram(prog);
        auto unit=glGetUniformLocation(prog,"uInput");
        auto size=glGetUniformLocation(prog,"uInputSize");
        assert(unit>=0&&size>=0);
        glUniform1i(unit,0);
        glUniform2f(size,float(w),float(h));
        glDrawArrays(GL_TRIANGLE_STRIP,0,4);
        Image out(ow*oh);
        glReadPixels(0,0,ow,oh,GL_RGBA,GL_UNSIGNED_BYTE,out.data());
        glDeleteTextures(1,&tex);
        assert(glGetError()==GL_NO_ERROR);
        return out;
    };
    for(Pixel rgb:{Pixel{0,0,0,255},Pixel{255,255,255,255},Pixel{17,128,238,255}}){
        Image in(17*11,rgb);
        auto first=run(easu,in,17,11,31,21);
        for(const auto& out:{first,run(rcas,first,31,21,31,21),run(cubic,in,17,11,31,21)})
            for(auto pixel:out)assert(pixel==rgb);
    }
    puts("Uniform black, white and RGB preserved");
    // Compare against 16 nearest samples including corners. A vertical flip,
    // wraparound or half-texel shift also fails this test on the RGB ramps.
    constexpr int w=43,h=27,ow=79,oh=51;
    Image src(w*h);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x)
        src[y*w+x]={uint8_t(x*5),uint8_t(y*9),uint8_t((67*x+117*y)&255),255};
    auto sample=[&](int x,int y,int c){
        return int(src[std::clamp(y,0,h-1)*w+std::clamp(x,0,w-1)][c]);
    };
    auto kernel=[](double d){
        d=std::abs(d);
        return d>1?2+d*(-4+d*(2.5-.5*d)):1+d*d*(-2.5+1.5*d);
    };
    const auto out=run(cubic,src,w,h,ow,oh);
    const auto first=run(easu,src,w,h,ow,oh);
    int peak=0;
    for(int y=0;y<oh;++y)for(int x=0;x<ow;++x){
        const double u=(x+.5)*w/ow-.5,v=(y+.5)*h/oh-.5;
        const int i=int(std::floor(u)),j=int(std::floor(v));
        for(int c=0;c<3;++c){
            double ref=0;
            for(int dy=-1;dy<=2;++dy)for(int dx=-1;dx<=2;++dx)
                ref+=sample(i+dx,j+dy,c)*kernel(u-i-dx)*kernel(v-j-dy);
            const int goal=std::clamp(int(std::round(ref)),0,255);
            peak=std::max(peak,std::abs(goal-int(out[y*ow+x][c])));
            const auto range=std::minmax({sample(i,j,c),sample(i+1,j,c),sample(i,j+1,c),sample(i+1,j+1,c)});
            const int p=first[y*ow+x][c];
            assert(p>=range.first-1 && p<=range.second+1);
        }
    }
    printf("Bicubic peak channel error %d, EASU local bounds passed\n",peak);
    assert(peak<=2);
    // Evaluate RCAS independently in byte space. Each RGB channel limits
    // sharpening of the same five-texel cross, even at the image borders.
    const auto enhanced=run(rcas,first,ow,oh,ow,oh);
    peak=0;
    for(int y=0;y<oh;++y)for(int x=0;x<ow;++x){
        const int i=y*ow+x;
        double gain=0.1875;
        int delta[3]={};
        for(int c=0;c<3;++c){
            int lo=255,hi=0;
            delta[c]=4*first[i][c];
            for(int j:{x?i-1:i,x+1<ow?i+1:i,y?i-ow:i,y+1<oh?i+ow:i}){
                int v=first[j][c];
                lo=std::min(lo,v);
                hi=std::max(hi,v);
                delta[c]-=v;
            }
            gain=std::min(gain,std::min(lo,int(first[i][c]))/std::max(0.000255,4.0*hi));
            gain=std::min(gain,(255-std::max(hi,int(first[i][c])))/std::max(0.000255,4.0*(255-lo)));
        }
        gain*=0.5;
        for(int c=0;c<3;++c){
            int expected=std::clamp(int(std::round(first[i][c]+delta[c]*gain/(1-4*gain))),0,255);
            peak=std::max(peak,std::abs(int(enhanced[i][c])-expected));
        }
    }
    printf("RCAS peak channel error %d\n",peak);
    assert(peak<=1);
    // Exercise the actual 2x race target. Check both axes and verify
    // sharpening changes nonconstant content without modifying a flat sky.
    Image half(640*360);
    for(int y=0;y<360;++y)for(int x=0;x<640;++x)
        half[y*640+x]={uint8_t(x/3),uint8_t(y/2),uint8_t(x<320?72:180),255};
    const auto full=run(easu,half,640,360,width,height);
    const auto sharp=run(rcas,full,width,height,width,height);
    const auto bicubic=run(cubic,half,640,360,width,height);
    for(const auto* img:{&full,&sharp,&bicubic}){
        assert(img->front()==half.front() && img->back()==half.back());
        assert((*img)[1280*240+500][2]==72 && (*img)[1280*240+800][2]==180);
    }
    assert(sharp!=full);
    for(auto p:{easu,rcas,cubic})glDeleteProgram(p);
    puts("PASS Switch spatial shaders 640x360 to 1280x720");
''' + teardown + '    return 0;\n}\n}\nint main(){return nfs4vita::test();}\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', type=Path, default=Path('clang++'))
    parser.add_argument('--angle', type=Path, required=os.name=='nt')
    parser.add_argument('--headers', type=Path)
    gl.code = test_source()
    with tempfile.TemporaryDirectory(prefix='nfs4-switch-upscale-') as folder:
        gl.test(parser.parse_args(), Path(folder))
