// Switch ES 2.0 light pass, included inside renderer.cpp's private namespace.
// The fixed-function blend unit handles these untextured draws. This avoids
// a framebuffer copy per star or halo when sampling partial pixel coverage.
constexpr char light_vs[]=R"GLSL(#version 100
precision highp float;
attribute vec2 aPos;
attribute float aDepth;
attribute vec3 aRGB;
attribute vec2 aUV;
varying vec2 vUV;
varying vec3 vRGB;
void main() {
    gl_Position = vec4(aPos, 1.0 - 2.0*aDepth, 1.0);
    vUV = aUV;
    vRGB = aRGB;
}
)GLSL";
constexpr char light_fs[]=R"GLSL(#version 100
#extension GL_OES_standard_derivatives : require
precision highp float;
varying vec2 vUV;
varying vec3 vRGB;
uniform int uShape;
uniform float uAlpha;
void main() {
    vec2 span = max(fwidth(vUV),vec2(0.00001));
    vec2 cover = clamp((0.5 - abs(vUV))/span + 0.5, 0.0, 1.0);
    float weight = uShape == 1 ? cover.x*cover.y : uShape == 2 ? cover.y : 1.0;
    gl_FragColor = vec4(vRGB,weight*uAlpha);
}
)GLSL";
struct {
    GLuint id;
    GLint rgb,uv,depth,shape,alpha;
} light_program{};
void init_light_program(){
    const GLuint id=program(light_vs,light_fs);
    light_program={id,glGetAttribLocation(id,"aRGB"),glGetAttribLocation(id,"aUV"),
                   glGetAttribLocation(id,"aDepth"),glGetUniformLocation(id,"uShape"),
                   glGetUniformLocation(id,"uAlpha")};
}

struct LightVertex {float x,y,z,r,g,b,u,v;};
struct LightRun {
    std::array<LightVertex,6*256> vertices;
    unsigned used=0;
    GLuint target=0;
    int pixel_w=0,pixel_h=0;
    int left=0,top=0,right=0,bottom=0,blend=0,shape=0;
    bool depth=false;
} lights;
void finish_lights();
bool draw_light(const Target& rt,const Vertex* points,int count,const Style& s){
    const bool star=count==4&&points[0].light==LightShape::Star;
    const bool ray=count==2&&points[0].light==LightShape::Ray;
    const bool depth=std::all_of(points,points+count,[](const Vertex& v){return v.inv_depth>0;});
    // Leave regular polygons, decals and owner-specific draws on their own
    // path. Only a tagged star may use this pass without semitransparency.
    if(!star&&(!s.semi||(!ray&&(!depth||count<3))||
       std::any_of(points,points+count,[](const Vertex& v){return v.owner||v.decal||v.q!=1;})))return false;

    const auto& view=rt.view;
    const int width=rt.pixel_w,height=rt.pixel_h;
    const float sx=float(width)/view.w,sy=float(height)/view.h;
    const int left=std::max(0,int(std::floor((s.l-view.x)*sx)));
    const int top=std::max(0,int(std::floor((s.t-view.y)*sy)));
    const int right=std::min(width,int(std::ceil((s.r+1-view.x)*sx)));
    const int bottom=std::min(height,int(std::ceil((s.b+1-view.y)*sy)));
    if(left>=right||top>=bottom)return true;

    LightVertex v[4];
    float nx=0,ny=0;
    if(ray){
        const float dx=points[1].x-points[0].x,dy=points[1].y-points[0].y;
        const float length=std::sqrt(dx*dx+dy*dy);
        if(length<.01f)return false;
        nx=-dy/length;ny=dx/length;
        count=4;
    }
    for(int i=0;i<count;++i){
        const auto& p=points[ray?(i&1):star?0:i];
        const float u=(i&1)?1.f:-1.f,t=(i&2)?1.f:-1.f;
        float x=p.x-view.x,y=p.y-view.y;
        if(star){x+=.5f+u;y+=.5f+t;}
        if(ray){x+=nx*t;y+=ny*t;}
        v[i]={2*x/view.w-1,2*y/view.h-1,p.inv_depth,p.r/255,p.g/255,p.b/255,u,t};
    }
    // Only neighbouring draws with the same clip, blending, shape and
    // depth policy can share a submission. Keep the original strip winding.
    const int blend=s.semi?int((s.page>>5)&3):-1;
    const int shape=star?1:ray?2:0;
    if(!lights.used||lights.target!=rt.fbo||lights.left!=left||lights.top!=top||
       lights.right!=right||lights.bottom!=bottom||lights.blend!=blend||
       lights.shape!=shape||lights.depth!=depth||lights.used+6>lights.vertices.size()){
        flush_batch();
        lights.target=rt.fbo;
        lights.pixel_w=width;lights.pixel_h=height;
        lights.left=left;lights.top=top;lights.right=right;lights.bottom=bottom;
        lights.blend=blend;lights.shape=shape;lights.depth=depth;
    }
    for(int i:{0,1,2})lights.vertices[lights.used++]=v[i];
    if(count==4)for(int i:{2,1,3})lights.vertices[lights.used++]=v[i];
    return true;
}
void finish_lights(){
    if(!lights.used)return;
    const auto* v=lights.vertices.data();
    glBindFramebuffer(GL_FRAMEBUFFER,lights.target);
    glViewport(0,0,lights.pixel_w,lights.pixel_h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(lights.left,lights.top,lights.right-lights.left,lights.bottom-lights.top);
    if(lights.depth)glEnable(GL_DEPTH_TEST);else glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    const int blend=lights.blend;
    glEnable(GL_BLEND);
    glBlendEquation(blend==2?GL_FUNC_REVERSE_SUBTRACT:GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA,blend<=0?GL_ONE_MINUS_SRC_ALPHA:GL_ONE);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
    const auto& prog=light_program;
    glUseProgram(prog.id);
    glUniform1i(prog.shape,lights.shape);
    glUniform1f(prog.alpha,blend==0?.5f:blend==3?.25f:1.f);
    for(unsigned i=0;i<8;++i)glDisableVertexAttribArray(i);
    auto attribute=[&](GLuint loc,int size,const float* data){
        glEnableVertexAttribArray(loc);
        glVertexAttribPointer(loc,size,GL_FLOAT,GL_FALSE,sizeof(LightVertex),data);
    };
    attribute(0,2,&v[0].x);
    attribute(prog.depth,1,&v[0].z);
    attribute(prog.rgb,3,&v[0].r);
    attribute(prog.uv,2,&v[0].u);
    glDrawArrays(GL_TRIANGLES,0,lights.used);
    lights.used=0;
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glDisable(GL_BLEND);
}
