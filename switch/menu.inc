// Direct menu pass. Every non-subtractive primitive uses premultiplied
// source colour and the destination coefficient (1 - output alpha).
// Interpolate both quantities across colour-key and STP boundaries.
namespace frontend {
constexpr char vs[]=R"GLSL(#version 100
precision highp float;
attribute vec2 inPos;
attribute float inW;
attribute float inInvDepth;
attribute vec3 inColorF;
attribute float inClutF;
attribute float inTexpageF;
attribute vec4 inUvBounds;
attribute vec2 inUV;
uniform vec2 uFbInv;
uniform float uEffect;
varying vec2 uv;
varying vec4 bounds;
varying vec4 bases;
varying vec3 modes;
varying vec3 color;
void main(){
    float z=uEffect>0.5?1.0-2.0*min(inInvDepth,1.0):0.0;
    gl_Position=vec4((inPos*uFbInv-1.0)*inW,z*inW,inW);
    uv=inUV;
    bounds=inUvBounds;
    float p=inTexpageF;
    bases=vec4(mod(p,16.0)*64.0,mod(floor(p/16.0),2.0)*256.0,
               mod(inClutF,64.0)*16.0,mod(floor(inClutF/64.0),512.0));
    modes=vec3(floor(p/128.0),mod(inInvDepth,8.0),floor(inInvDepth/8.0));
    if(uEffect>0.5)modes.yz=vec2(uEffect-1.0,0.0);
    color=inColorF/255.0;
}
)GLSL";
constexpr char fs[]=R"GLSL(#version 100
#extension GL_OES_standard_derivatives : require
precision highp float;
varying vec2 uv;
varying vec4 bounds;
varying vec4 bases;
varying vec3 modes;
varying vec3 color;
uniform sampler2D uVram;
uniform int uSubtractPass;
vec4 word(vec2 pos){
    return texture2D(uVram,fract((pos+0.5)/vec2(1024.0,512.0)));
}
// Mode 0 replaces, 1 averages, 2 adds, 3 subtracts, 4 adds a quarter.
// The hardware blend unit applies the final destination contribution.
vec4 source(vec3 rgb,float mode){
    if(mode<0.5)return vec4(rgb,1.0);
    if(mode<1.5)return vec4(rgb*0.5,0.5);
    return vec4(mode>3.5?rgb*0.25:rgb,0.0);
}
vec4 texel(vec2 xy){
    // Even constant bounds are perspective-interpolated on GLES 2. A
    // high tap of 4-epsilon must address lane 0 in the next packed word.
    vec2 v=mod(floor(xy+0.5),256.0);
#ifdef EXPANDED_PAGE
    vec4 t=texture2D(uVram,(v+0.5)/256.0);
#else
    vec4 t;
    if(modes.x<1.5){
        float lanes=modes.x<0.5?4.0:2.0;
        vec4 packedColor=word(bases.xy+vec2(floor(v.x/lanes),v.y));
        float value=dot(floor(packedColor.rgb*31.0+0.5),vec3(1.0,32.0,1024.0))
                    +packedColor.a*32768.0;
        float lane=mod(v.x,lanes);
        float divisor=lanes==2.0?(lane==0.0?1.0:256.0):
            (lane<2.0?(lane==0.0?1.0:16.0):(lane==2.0?256.0:4096.0));
        float index=mod(floor(value/divisor),lanes==2.0?256.0:16.0);
        t=word(bases.zw+vec2(index,0.0));
    }else t=word(bases.xy+v);
#endif
    if(all(equal(t,vec4(0.0))))return vec4(0.0);
    vec3 rgb=clamp(t.rgb*color*(255.0/128.0),0.0,1.0);
    // In a subtractive texture the high bit applies per texel. Preserve
    // opaque paint, keyed holes and the subtracted portion independently.
    if(uSubtractPass==1)return t.a>0.5?vec4(rgb,0.0):vec4(0.0,0.0,0.0,1.0);
    if(uSubtractPass==2)return t.a>0.5?vec4(0.0):vec4(rgb,0.0);
    return source(rgb,t.a*modes.y);
}
vec4 bilinear(vec2 p){
    p=clamp(p,bounds.xy,bounds.zw);
    vec2 lo=floor(p),hi=min(lo+1.0,bounds.zw),f=fract(p);
    return mix(mix(texel(lo),texel(vec2(hi.x,lo.y)),f.x),
               mix(texel(vec2(lo.x,hi.y)),texel(hi),f.x),f.y);
}
void main(){
    vec2 dx=dFdx(uv),dy=dFdy(uv);
    if(modes.x>3.5){
        gl_FragColor=source(floor(color*255.0)/255.0,modes.y);
        return;
    }
    if(modes.z>1.5){
        gl_FragColor=texel(floor(clamp(uv,bounds.xy,bounds.zw)+0.5));
        return;
    }
    float area=max(dot(dx,dx),dot(dy,dy));
    if(area>1.0){
        dx*=0.25*min(1.0,16.0/max(length(dx),1.0));
        dy*=0.25*min(1.0,16.0/max(length(dy),1.0));
        gl_FragColor=0.25*(bilinear(uv-dx-dy)+bilinear(uv+dx-dy)
                        +bilinear(uv-dx+dy)+bilinear(uv+dx+dy));
    }else if(modes.z>0.5){
        vec2 centre=floor(uv+0.5),delta=uv-centre;
        float width=mix(0.5,1.0,smoothstep(0.25,1.0,area));
        gl_FragColor=bilinear(centre+sign(delta)*max(vec2(0.0),(abs(delta)-0.5)/width+0.5));
    }else gl_FragColor=bilinear(uv);
}
)GLSL";
GLuint id=0;
GLint scale=-1,effect=-1,subtract_pass=-1;
GLuint expanded=0;
GLint page_scale=-1,page_effect=-1,page_subtract=-1;
struct PageSlot {
    nfs4switch::EffectPage key{};
    GLuint image=0;
    bool valid=false;
    int l,t,r,b;
};
constexpr unsigned capacity=8;
PageSlot pages[capacity];
unsigned next_page=0,decoded=0,cached_triangles=0;
bool changing=false;
void invalidate(int x,int y,int w,int h){
    for(auto& slot:pages)if(slot.valid&&slot.key.changed(x,y,w,h))slot.valid=false;
}
GLuint page_texture(const GpuVertex* vertices,int count){
    unsigned page=unsigned(vertices->page),clut=unsigned(vertices->clut);
    if(!expanded||page>=256||changing)return 0;
    page&=0x9f;
    clut&=0x7fff;
    // Animated palettes often touch only a small sprite. Include a gutter
    // for interpolation error and round outward to packed-word boundaries.
    int l=256,t=256,r=0,b=0;
    for(int i=0;i<count;i+=3){
        const auto* uv=vertices[i].bounds;
        if(!(uv[0]>=0&&uv[1]>=0&&uv[2]<=255&&uv[3]<=255))return 0;
        l=std::min(l,std::max(0,int(uv[0])-1)&~15);
        t=std::min(t,std::max(0,int(uv[1])-1)&~15);
        r=std::max(r,std::min(256,(int(uv[2])+18)&~15));
        b=std::max(b,std::min(256,(int(uv[3])+18)&~15));
    }
    for(auto& slot:pages)
        if(slot.valid&&slot.key.page==page&&slot.key.clut==clut&&
           slot.l<=l&&slot.t<=t&&slot.r>=r&&slot.b>=b)return slot.image;
    auto& slot=pages[next_page++%capacity];
    if(!slot.image)slot.image=texture(0,256,256);
    else bind(0,slot.image);
    static u32 pixels[256*256];
    slot.key={page,clut};
    slot.l=l;slot.t=t;slot.r=r;slot.b=b;
    slot.key.decode(vram,pixels,expand_word,l,t,r,b);
    glTexSubImage2D(GL_TEXTURE_2D,0,l,t,r-l,b-t,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    slot.valid=true;
    ++decoded;
    return slot.image;
}
void init(){
    std::string decoded_fs(fs);
    decoded_fs.insert(decoded_fs.find('\n')+1,"#define EXPANDED_PAGE 1\n");
    expanded=program(vs,decoded_fs.c_str(),true,true);
    if(expanded){
        glUseProgram(expanded);
        glUniform1i(glGetUniformLocation(expanded,"uVram"),0);
        page_scale=glGetUniformLocation(expanded,"uFbInv");
        page_effect=glGetUniformLocation(expanded,"uEffect");
        page_subtract=glGetUniformLocation(expanded,"uSubtractPass");
    }
    id=program(vs,fs,true);
    scale=glGetUniformLocation(id,"uFbInv");
    effect=glGetUniformLocation(id,"uEffect");
    subtract_pass=glGetUniformLocation(id,"uSubtractPass");
    glUseProgram(id);
    glUniform1i(glGetUniformLocation(id,"uVram"),0);
}
// With only keyed and STP entries the additive paint pass is exactly zero,
// including bilinear footprints across a keyed edge. Inspect the live
// palette, since both the menu and the game can reuse CLUT addresses.
bool subtract_only(unsigned page,unsigned clut){
    const unsigned fmt=(page>>7)&3;
    if(fmt>=2)return false;
    const auto* row=vram[(clut>>6)&511];
    const unsigned base=(clut&63)*16;
    for(unsigned i=0;i<(fmt?256u:16u);++i){
        const unsigned word=row[(base+i)&1023];
        if(word&&!(word&0x8000))return false;
    }
    return true;
}
// Draw a depth-tested billboard or road decal without sampling a copy of
// the framebuffer. Keep the caller's stencil test for vehicle silhouettes.
void draw_effect(const GpuVertex* v,int count,Rect clip,Rect view,unsigned op,bool depth,bool triangles=false){
    glEnable(GL_SCISSOR_TEST);glScissor(clip.x,clip.y,clip.w,clip.h);
    if(depth)glEnable(GL_DEPTH_TEST);else glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
    vertex_attributes(v);
    const GLenum mode=triangles?GL_TRIANGLES:GL_TRIANGLE_STRIP;
    // Large groups of overlapping smoke particles share one CLUT. Decode
    // it once rather than fetching packed words and palettes per filter tap.
    // Preserve the original triangle order, coverage and four-tap minification.
    for(int first=0;first<count;){
        int end=count;
        if(triangles){
            end=first+3;
            while(end<count&&v[end].page==v[first].page&&v[end].clut==v[first].clut)end+=3;
        }
        const GLuint image=end-first>=12?page_texture(v+first,end-first):0;
        if(image)cached_triangles+=unsigned(end-first)/3;
        const auto pass=image?page_subtract:subtract_pass;
        glUseProgram(image?expanded:id);
        glUniform2f(image?page_scale:scale,2.f/view.w,2.f/view.h);
        glUniform1f(image?page_effect:effect,float(op+1));
        bind(0,image?image:vram_tex);
        if(op==3){
            glUniform1i(pass,1);
            glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
            glDrawArrays(mode,first,end-first);
            if(!triangles)glUniform1i(pass,2);
        }
        glBlendEquation(GL_FUNC_ADD);
        if(op!=3||!triangles)glDrawArrays(mode,first,end-first);
        if(op==3)glUniform1i(pass,0);
        glUniform1f(image?page_effect:effect,0);
        first=end;
    }
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_STENCIL_TEST);
}
void draw(){
    const auto& clip=batch.clip;
    const auto& view=batch.target->view;
    glDisable(GL_DEPTH_TEST);glDepthMask(GL_FALSE);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_SCISSOR_TEST);glScissor(clip.x,clip.y,clip.w,clip.h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(id);
    glUniform2f(scale,2.f/view.w,2.f/view.h);
    bind(0,vram_tex);
    // Adjacent lines, triangles and subtractive passes can share an upload
    // without reordering a single pixel. Keep small, single draws on the
    // client-array path. All spans have the same clip and render target.
    const bool stream=!batch.spans.empty();
    if(stream){
        static GLuint buffer=0;
        if(!buffer)glGenBuffers(1,&buffer);
        glBindBuffer(GL_ARRAY_BUFFER,buffer);
        glBufferData(GL_ARRAY_BUFFER,batch.vertices.size()*sizeof(GpuVertex),
                     batch.vertices.data(),GL_STREAM_DRAW);
        if(const auto error=glGetError())unavailable("Switch UI stream upload",error);
        vertex_attributes(nullptr);
    }else vertex_attributes(batch.vertices.data());
    int first=0;
    bool prev_sub=false;
    auto span=[&](int end,bool sub,bool lines){
        if(!first||prev_sub!=sub)
            glBlendEquation(sub?GL_FUNC_REVERSE_SUBTRACT:GL_FUNC_ADD);
        glDrawArrays(lines?GL_LINES:GL_TRIANGLES,first,end-first);
        first=end;prev_sub=sub;
    };
    for(const auto& s:batch.spans)span(s.end,s.subtract,s.lines);
    span(int(batch.vertices.size()),batch.subtract,batch.lines);
    batch.spans.clear();
    if(stream)glBindBuffer(GL_ARRAY_BUFFER,0);
    glDisable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
}
}
