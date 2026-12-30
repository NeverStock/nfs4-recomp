// Included in renderer.cpp's private namespace. VRAM must stay nearest for
// indexed draws. Filter 15-bit display pages after resolving their bounds,
// so a logo never picks up colours from the adjacent page or palette.
GLuint show_page;
constexpr char page_fs[]=R"GLSL(#version 100
precision highp float;
varying vec2 vUv;
uniform sampler2D uVram;
uniform vec2 uOrigin;
uniform vec2 uSize;
uniform vec2 uTexSize;
void main() {
    vec2 origin = uOrigin + min(uSize, vec2(0.0));
    vec2 last = origin + abs(uSize) - 1.0;
    vec2 pos = clamp(uOrigin + vUv * uSize - 0.5, origin, last);
    vec2 lo = floor(pos), hi = min(lo + 1.0, last), f = fract(pos);
    vec2 a = fract((lo + 0.5) / uTexSize);
    vec2 b = fract((hi + 0.5) / uTexSize);
    vec3 top = mix(texture2D(uVram, a).rgb, texture2D(uVram, vec2(b.x, a.y)).rgb, f.x);
    vec3 bottom = mix(texture2D(uVram, vec2(a.x, b.y)).rgb, texture2D(uVram, b).rgb, f.x);
    gl_FragColor = vec4(mix(top, bottom, f.y), 1.0);
}
)GLSL";

void set_filter(bool linear){
    const auto mode=linear?GL_LINEAR:GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,mode);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,mode);
}

// Keep a list of scene atlases only. A change must also reach textures
// retained across races, without changing the sampler for packed VRAM.
struct AtlasFilters {
    std::vector<GLuint> images;
    bool linear=true;
    void add(GLuint image){
        images.push_back(image);
        // Newly allocated atlases are bound and initially linear.
        if(!linear)set_filter(false);
    }
    void remove(GLuint image){
        const auto it=std::find(images.begin(),images.end(),image);
        if(it!=images.end())images.erase(it);
    }
    void apply(){
        if(linear==nfs4::graphics::display.linear_3d)return;
        linear=nfs4::graphics::display.linear_3d;
        for(auto image:images){
            bind(0,image);
            set_filter(linear);
        }
    }
} atlas_filters;

// Movie pixels are RGB byte triples crossing 16-bit words. Unpack rows
// once at source resolution and let the GPU scale a complete RGB texture.
// Each row wraps within 2048 bytes and starts on a 16-bit word.
GLuint upload_movie(Rect src){
    static GLuint image=0;
    static bool linear=false;
    static int w=0,h=0;
    static std::vector<u8> rows;
    const int bytes=src.w*3,pitch=(bytes+3)&~3; // GL_UNPACK_ALIGNMENT = 4
    rows.resize(size_t(pitch)*src.h);
    for(int y=0;y<src.h;++y){
        const auto* row=reinterpret_cast<const u8*>(vram[(src.y+y)&511]);
        auto* dst=rows.data()+size_t(y)*pitch;
        int offset=(src.x&1023)*2;
        for(int left=bytes;left>0;){
            const int n=std::min(left,2048-offset);
            std::memcpy(dst,row+offset,n);
            dst+=n;left-=n;offset=0;
        }
    }
    const bool first=!image;
    if(first){
        glGenTextures(1,&image);
        bind(0,image);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    }else bind(0,image);
    if(first||linear!=nfs4::graphics::display.smooth_movies){
        linear=nfs4::graphics::display.smooth_movies;
        set_filter(linear);
    }
    if(w!=src.w||h!=src.h){
        w=src.w;h=src.h;
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,w,h,0,GL_RGB,GL_UNSIGNED_BYTE,rows.data());
    }else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,GL_RGB,GL_UNSIGNED_BYTE,rows.data());
    return image;
}
