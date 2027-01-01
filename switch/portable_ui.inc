// Modern artwork uses straight-alpha RGBA8. Text uses a separate coverage mask.
// Reuse the command stream's target, scissor, and adjacent triangle batches.
namespace portable_ui {
constexpr char vs[]=R"GLSL(#version 100
precision highp float;
attribute vec2 inPos;
attribute vec3 inColorF;
attribute vec2 inUV;
attribute vec4 inUvBounds;
varying vec4 limits;
uniform vec2 uFbInv;
varying vec2 uv;
varying vec3 tint;
void main(){
    gl_Position=vec4(inPos*uFbInv-1.0,0.0,1.0);
    uv=inUV;
    limits=inUvBounds;
    tint=inColorF;
}
)GLSL";
constexpr char fs[]=R"GLSL(#version 100
precision highp float;
uniform sampler2D uAtlas;
varying vec2 uv;
varying vec3 tint;
void main(){
    gl_FragColor=texture2D(uAtlas,uv)*vec4(tint,1.0);
}
)GLSL";

constexpr char font_fs[]=R"GLSL(#version 100
#extension GL_OES_standard_derivatives : require
precision highp float;
uniform highp sampler2D uAtlas;
varying vec2 uv;
varying vec3 tint;
varying vec4 limits;
float mask(vec2 p){
    return texture2D(uAtlas,clamp(p,limits.xy,limits.zw)).a;
}
void main(){
    // Average coverage over the screen pixel, including reflected glyphs.
    vec2 dx=0.25*dFdx(uv),dy=0.25*dFdy(uv);
    float alpha=mask(uv-dx-dy)+mask(uv+dx-dy)+mask(uv-dx+dy)+mask(uv+dx+dy);
    gl_FragColor=vec4(tint,alpha*0.25);
}
)GLSL";

GLuint id=0,font_id=0,font_image=0;
GLint scale=-1,font_scale=-1;
struct Sheet {GLuint image=0;unsigned revision=0;};
Sheet sheets[2];

void init(){
    id=program(vs,fs,true);
    scale=glGetUniformLocation(id,"uFbInv");
    glUseProgram(id);
    glUniform1i(glGetUniformLocation(id,"uAtlas"),0);
    using namespace direct::ui;
    font_id=program(vs,font_fs,true);
    font_scale=glGetUniformLocation(font_id,"uFbInv");
    glUseProgram(font_id);
    glUniform1i(glGetUniformLocation(font_id,"uAtlas"),0);
    std::vector<u8> mask(font_width*font_height);
    if(!font_pixels(mask.data()))unavailable("Switch font mask");
    font_image=texture(0,font_width,font_height,true,GL_ALPHA,mask.data());
    if(const auto error=glGetError())unavailable("Switch font texture upload",error);
}

template<unsigned Atlas>
bool prepare(){
    return direct::ui::atlas_pixels(Atlas,sheets[Atlas-1].revision,[](const unsigned char* pixels,int size){
        // A second map can replace the first one within a frame.
        // Submit all uses of the previous revision before overwriting it.
        if(!batch.vertices.empty())flush_batch();
        auto& image=sheets[Atlas-1].image;
        if(!image)image=texture(0,size,size,true);
        else bind(0,image);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,size,size,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        if(const auto error=glGetError())unavailable("Switch UI texture upload",error);
    });
}

void append(Target& target,const Vertex* points,int count,const Style& s,float fit,float offset){
    using namespace direct::ui;
    const bool font=s.ui_atlas==font_atlas;
    const int size=atlas_size(s.ui_atlas);
    if((!size&&!font)||(count!=3&&count!=4))return;
    const Rect clip=batch_clip(target,s,fit,offset);
    if(clip.w<=0||clip.h<=0)return;
    if(batch.clip.x!=clip.x||batch.clip.y!=clip.y||batch.clip.w!=clip.w||
       batch.clip.h!=clip.h||batch.vertices.size()>8192)flush_batch();
    if(s.ui_atlas==2){
        if(!prepare<2>())return;
    }else if(!font&&batch.vertices.empty()&&!prepare<1>())return;
    if(batch.vertices.empty()){
        batch.target=&target;
        batch.clip=clip;
        batch.style=s;
        batch.depth=batch.point=false;
    }
    const float inv_w=1.f/(font?font_width:size),inv_h=1.f/(font?font_height:size);
    // Even a subpixel edge of a narrow glyph must stay in its own cell.
    const int left=font?int(points[0].u)/font_cell*font_cell:0;
    const int top=font?int(points[0].v)/font_cell*font_cell:0;
    auto tint=[&](float channel){return s.raw?1.f:std::clamp(channel/128.f,0.f,1.f);};
    GpuVertex v[4]{};
    for(int i=0;i<count;++i){
        const auto& p=points[i];
        auto& a=v[i];
        a.pos[0]=(p.x-target.view.x)*fit+offset;
        a.pos[1]=p.y-target.view.y;
        a.color[0]=tint(p.r);a.color[1]=tint(p.g);a.color[2]=tint(p.b);
        // The tile already includes its gutter and any flipped or cropped UVs.
        a.uv[0]=p.u*inv_w;a.uv[1]=p.v*inv_h;
        if(font){
            a.bounds[0]=(left+2.5f)*inv_w;a.bounds[1]=(top+2.5f)*inv_h;
            a.bounds[2]=(left+font_cell-2.5f)*inv_w;a.bounds[3]=(top+font_cell-2.5f)*inv_h;
        }
    }
    batch.vertices.insert(batch.vertices.end(),v,v+3);
    if(count==4)for(int i:{2,1,3})batch.vertices.push_back(v[i]);
}

void draw(){
    const auto& clip=batch.clip;
    const auto& view=batch.target->view;
    glDisable(GL_DEPTH_TEST);glDepthMask(GL_FALSE);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_SCISSOR_TEST);glScissor(clip.x,clip.y,clip.w,clip.h);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    // The destination alpha channel carries the original mask bit.
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
    const bool font=batch.style.ui_atlas==direct::ui::font_atlas;
    glUseProgram(font?font_id:id);
    glUniform2f(font?font_scale:scale,2.f/view.w,2.f/view.h);
    bind(0,font?font_image:sheets[batch.style.ui_atlas-1].image);
    vertex_attributes(batch.vertices.data());
    glDrawArrays(GL_TRIANGLES,0,int(batch.vertices.size()));
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glDisable(GL_BLEND);
}
}
