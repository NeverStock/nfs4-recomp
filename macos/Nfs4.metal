#include <metal_stdlib>
using namespace metal;

constexpr sampler linearEdge(coord::normalized, address::clamp_to_edge, filter::linear);
struct Screen { float4 position [[position]]; float2 uv; };
vertex Screen screenVS(uint id [[vertex_id]]) {
    float2 p = float2((id << 1) & 2, id & 2);
    return {float4(p * float2(2,-2) + float2(-1,1), 1, 1), p};
}
fragment float4 fillFS(constant float4 &color [[buffer(0)]]) { return color; }

float4 unpackWord(uint v) {
    return float4(float3(uint3(v, v>>5, v>>10)&31)/31.0f, float(v>>15));
}
uint packWord(float4 v) {
    uint3 c = uint3(round(v.rgb * 31));
    return c.x | c.y<<5 | c.z<<10 | uint(v.a >= .5f)<<15;
}
float4 wordAt(texture2d<float> vram, int2 p, int scale) {
    return vram.read(uint2(p & int2(1023,511)) * uint(scale));
}
uint byteAt(texture2d<float> vram, int b, int scale) {
    uint v = packWord(wordAt(vram, int2(b >> 1, b >> 11), scale));
    return (v >> ((b & 1) * 8)) & 255;
}
float3 sampleRGB(texture2d<float> tex, float2 uv) { return tex.sample(linearEdge, uv, level(0)).rgb; }
float luma(float3 c) { return dot(c, float3(0.299f, 0.587f, 0.114f)); }
float3 resolveColor(texture2d<float> tex, float2 uv, float2 d, int quality) {
    float3 center = sampleRGB(tex, uv);
    float nw = luma(sampleRGB(tex, uv - d));
    float ne = luma(sampleRGB(tex, uv + float2(d.x, -d.y)));
    float sw = luma(sampleRGB(tex, uv + float2(-d.x, d.y)));
    float se = luma(sampleRGB(tex, uv + d));
    float mid = luma(center);
    float lowY = min(mid, min(min(nw, ne), min(sw, se)));
    float highY = max(mid, max(max(nw, ne), max(sw, se)));
    if (highY - lowY < max(0.03125f, highY * (quality == 3 ? 0.063f : 0.125f))) return center;
    float2 dir = float2(sw + se - nw - ne, nw + sw - ne - se);
    float bias = max(0.0078125f, (nw + ne + sw + se) * 0.03125f);
    float span = 8.0f;
    dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + bias), -span, span) * d;
    float3 a = (sampleRGB(tex, uv - dir / 6.0f) + sampleRGB(tex, uv + dir / 6.0f)) * 0.5f;
    float3 b = (sampleRGB(tex, uv - dir * 0.5f) + sampleRGB(tex, uv + dir * 0.5f)) * 0.25f + a * 0.5f;
    if (quality == 3) {
        float3 inner = sampleRGB(tex, uv - dir / 3.0f) + sampleRGB(tex, uv + dir / 3.0f);
        b = (2.0f * b + 0.5f * inner) / 3.0f;
    }
    float y = luma(b);
    return y < lowY || y > highY ? a : b;
}
// Display modes are 0 for a direct copy, 1 for a packed movie, 2/3 for FXAA.
struct Region { int2 origin, size; int scale, mode, keepMask, pad; };
fragment float4 displayFS(Screen in [[stage_in]], texture2d<float> tex [[texture(0)]],
                          constant Region &r [[buffer(0)]]) {
    float2 p = in.uv * float2(r.size);
    if (!r.mode) return float4(tex.read(uint2((p + float2(r.origin)) * r.scale)).rgb, 1);
    if (r.mode >= 2) {
        float2 d = 1.f / float2(tex.get_width(), tex.get_height());
        float2 pixel = (p + float2(r.origin)) * r.scale;
        float mask = r.keepMask ? tex.read(uint2(pixel)).a : 1.f;
        return float4(resolveColor(tex, pixel * d, d, r.mode), mask);
    }
    int b = ((int(p.y) + r.origin.y) * 1024 + r.origin.x) * 2 + int(p.x) * 3;
    return float4(float3(byteAt(tex,b,r.scale),byteAt(tex,b+1,r.scale),byteAt(tex,b+2,r.scale))/255.f,1);
}
kernel void writeWords(texture2d<float, access::write> dst [[texture(0)]], device const ushort *data [[buffer(0)]],
                       constant Region &r [[buffer(1)]], uint2 pos [[thread_position_in_grid]]) {
    uint2 cell = pos / uint(r.scale);
    uint2 pixel = (uint2(r.origin) * uint(r.scale) + pos) % uint2(dst.get_width(),dst.get_height());
    dst.write(unpackWord(data[cell.y * r.size.x + cell.x]), pixel);
}
kernel void readWords(texture2d<float> src [[texture(0)]], device ushort *data [[buffer(0)]],
                      constant Region &r [[buffer(1)]], uint2 pos [[thread_position_in_grid]]) {
    data[pos.y*r.size.x+pos.x] = ushort(packWord(wordAt(src,r.origin+int2(pos),r.scale)));
}

struct Resolve { int2 origin, palette; int kind, layer, scale, custom; };
float4 decodeWord(texture2d<float> vram, texture2d<float> palette, int2 st, int2 origin,
                  int2 clut, int kind, int scale, bool custom) {
    if (kind >= 2) return wordAt(vram,origin+st,scale);
    int shift = 2-kind, bits = 4<<kind;
    uint word = packWord(wordAt(vram, origin+int2(st.x>>shift,st.y), scale));
    int i = (word >> ((st.x & ((1<<shift)-1)) * bits)) & ((1<<bits)-1);
    return custom ? palette.read(uint2(i,0)) : wordAt(vram,clut+int2(i,0),scale);
}
kernel void resolvePage(texture2d<float> vram [[texture(0)]], texture2d<float> palette [[texture(1)]],
                        texture2d_array<float,access::write> pages [[texture(2)]],
                        constant Resolve &r [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {
    float4 t = decodeWord(vram,palette,int2(p),r.origin,r.palette,r.kind,r.scale,r.custom);
    bool covered = r.custom ? t.a >= .5f : any(t != 0);
    bool blend = r.custom ? t.a < .95f : t.a >= .5f;
    pages.write(float4(t.rgb,!covered ? 0.f : (blend ? 2.f/3 : 1.f/3)),p,r.layer);
}

struct Vertex {
    packed_float2 xy;
    packed_float3 color;
    float clut, page;
    packed_float2 uv;
    float w;
    packed_float4 bounds;
    float inverseZ, clip, layer;
};
static_assert(sizeof(Vertex) == 68, "GlVertex");
struct Prim {
    float2 bias, scale;
    float4 inset, replacement;
    int4 window;
    int factor, depth, blend, filter;
    int setMask, checkMask, rgb;
    float previous;
};
struct Fragment {
    float4 position [[position]];
    float3 color [[center_no_perspective]];
    float2 uv;
    float clip;
    float4 bounds [[flat]];
    int page [[flat]], clut [[flat]], layer [[flat]];
    int4 edges [[flat]];
};
vertex Fragment primVS(uint id [[vertex_id]], device const Vertex *vertices [[buffer(0)]],
                       constant Prim &u [[buffer(1)]], constant int4 *edges [[buffer(2)]],
                       constant float &slack [[buffer(3)]]) {
    Vertex v = vertices[id];
    float2 p = (float2(v.xy)+u.bias) * u.scale - 1;
    float z = u.depth ? 1-v.inverseZ/max(v.inverseZ,1-slack*v.inverseZ) : .5f;
    int i = int(v.layer);
    return {float4(p.x,-p.y,z,1)*v.w, float3(v.color)/255.f, v.uv, v.clip, v.bounds,
            int(v.page),int(v.clut),i<0 ? -1 : (i & 255),i>=256 ? edges[(i>>8)-1] : int4(0)};
}

// A tap carries weighted color and destination contribution. Coverage is
// separate so transparent palette entries never introduce black fringes.
struct Page {
    texture2d<float> vram, palette;
    texture2d_array<float> pages;
    Fragment f;
    Prim u;
    float2 factors;

    float4 decode(float2 p, thread float &coverage) const {
        int2 st = ((int2(p)&u.window.xy)|u.window.zw)&255;
        if (f.layer >= 0) {
            float4 t = pages.read(uint2(st),uint(f.layer));
            int col = p.x==f.bounds.x ? f.edges.x : p.x==f.bounds.z ? f.edges.y : 0;
            int row = p.y==f.bounds.y ? f.edges.z : p.y==f.bounds.w ? f.edges.w : 0;
            int edge = col ? col : abs(row);
            if (edge && t.a > 0) {
                int2 at(edge&255,(edge>>8)&255);
                if (col) at.y -= int(f.bounds.w-p.y);
                else at.x += (row<0 ? -1 : 1)*int(p.x-f.bounds.x);
                if (all(at>=0) && all(at<256)) {
                    float4 t2 = pages.read(uint2(at),(edge>>16)-1);
                    if (t2.a==t.a) t.rgb = (t.rgb+t2.rgb)*.5f;
                }
            }
            coverage = step(.25f,t.a);
            return float4(t.rgb,step(.5f,t.a));
        }
        int kind = (f.page>>7)&3;
        bool custom = (f.page & 4096) && kind<2;
        float4 t = decodeWord(vram,palette,st,int2((f.page&15)*64,((f.page>>4)&1)*256),
                              int2((f.clut&63)*16,f.clut>>6),kind,u.factor,custom);
        coverage = float(custom ? t.a>=.5f : any(t!=0));
        return float4(t.rgb,float(custom ? t.a<.95f : t.a>=.5f))*coverage;
    }
    float4 weighted(float2 p, thread float &coverage) const {
        float4 t = decode(p,coverage);
        float2 k = t.a>.5f ? factors : float2(1,0);
        return float4(saturate(t.rgb*f.color*(255.f/128.f))*k.x,k.y)*coverage;
    }
    float4 tap(float2 p, thread float &coverage, float detail = 0) const {
        p = clamp(p,f.bounds.xy,f.bounds.zw);
        float2 lo = floor(p), hi = min(lo+1,f.bounds.zw), d = fract(p);
        float a,b,c,e;
        float4 tl = weighted(lo,a), tr = weighted(float2(hi.x,lo.y),b);
        float4 bl = weighted(float2(lo.x,hi.y),c), br = weighted(hi,e);
        coverage = mix(mix(a,b,d.x),mix(c,e,d.x),d.y);
        float4 color = mix(mix(tl,tr,d.x),mix(bl,br,d.x),d.y);
        if (detail > 0) {
            // Prefer the side of the edge nearest to the bilinear estimate.
            // Use one set of weights for color, blend and key coverage.
            float4 alpha = float4(a,b,c,e);
            float4 diff = abs(alpha-coverage);
            diff = max(diff,abs(float4(tl.r,tr.r,bl.r,br.r)-color.r));
            diff = max(diff,abs(float4(tl.g,tr.g,bl.g,br.g)-color.g));
            diff = max(diff,abs(float4(tl.b,tr.b,bl.b,br.b)-color.b));
            float4 w = float4(1-d.x,d.x,1-d.x,d.x)*float4(1-d.y,1-d.y,d.y,d.y);
            w /= 1 + (6*detail)*diff*diff;
            w /= dot(w,float4(1));
            coverage = dot(alpha,w);
            color = tl*w.x+tr*w.y+bl*w.z+br*w.w;
        }
        return color;
    }
    // Blend Catmull-Rom with a cubic B-spline to round sample corners
    // without losing the one-texel strokes in the small font.
    float4 cubic(float t) const {
        float s = 1-t;
        float a = s*s*(s/12-t/4), b = t*t*(t/12-s/4);
        return float4(a,s-2*a+b,t-2*b+a,b);
    }
    // The original four-bit font stores a continuous mask. Some HUD
    // palettes collapse it to just transparent, half and full intensity.
    float glyphLevel(float2 p) const {
        int2 uv = ((int2(clamp(p,f.bounds.xy,f.bounds.zw))&u.window.xy)|u.window.zw)&255;
        int2 page = int2((f.page&15)*64,((f.page>>4)&1)*256);
        uint word = packWord(wordAt(vram,page+int2(uv.x>>2,uv.y),u.factor));
        return float((word >> (4*(uv.x&3)))&15)/15.f;
    }
    float glyphMask(float midpoint, float size) const {
        float2 uv = clamp(f.uv,f.bounds.xy,f.bounds.zw);
        float4 wx = cubic(fract(uv.x)), wy = cubic(fract(uv.y));
        float2 p = floor(uv)-1;
        float sum = 0;
        for (int j=0;j<4;++j) {
            float4 row = float4(glyphLevel(p), glyphLevel(p+float2(1,0)),
                                glyphLevel(p+float2(2,0)), glyphLevel(p+float2(3,0)));
            sum += wy[j]*dot(wx,row);
            p.y += 1;
        }
        float width = .13f+.36f*sqrt(size);
        return smoothstep(midpoint-width,midpoint+width,sum);
    }
    // Round one-texel steps on small icons while retaining the original
    // colors and transparency. Clamp every tap to the current sprite.
    float4 icon(float size, thread float &coverage) const {
        float2 p = clamp(f.uv,f.bounds.xy,f.bounds.zw);
        float4 ref = tap(p,coverage);
        float2 t = fract(p), s = 1-t;
        float2 a = s*s*s/6, b = t*t*t/6;
        float4 wx = float4(a.x,s.x-2*a.x+b.x,t.x-2*b.x+a.x,b.x);
        float4 wy = float4(a.y,s.y-2*a.y+b.y,t.y-2*b.y+a.y,b.y);
        float4 sum = 0;
        float total = 0, alpha = 0;
        for (int j=0;j<4;++j)
        for (int i=0;i<4;++i) {
            float c;
            float2 at = floor(p)+float2(i-1,j-1);
            float4 v = weighted(clamp(at,f.bounds.xy,f.bounds.zw),c);
            float3 d = abs(v.rgb-ref.rgb);
            float distance = max(max(d.r,d.g),max(d.b,abs(c-coverage)));
            float w = wx[i]*wy[j]/(1+13*distance*distance);
            sum += w*v;
            alpha += w*c;
            total += w;
        }
        float amount = 1-smoothstep(.1f,1.f,size);
        coverage = mix(coverage,alpha/total,amount);
        return mix(ref,sum/total,amount);
    }
    float4 samplePage(float2 dx, float2 dy, thread float &coverage) const {
        float size = max(dot(dx,dx),dot(dy,dy));
        if (!u.rgb || (u.filter==2 && size<=1.0001f))
            return weighted(clamp(floor(f.uv+.5f),f.bounds.xy,f.bounds.zw),coverage);
        if (u.filter==4 && size<1 && all(f.bounds.zw-f.bounds.xy<64.f)) return icon(size,coverage);
        if (u.filter==5 && size<1) {
            float4 ink = wordAt(vram,int2((f.clut&63)*16+15,f.clut>>6),u.factor);
            float peak = max(ink.r,max(ink.g,ink.b));
            if (peak>0 && ink.a<.5f) {
                float4 mid = wordAt(vram,int2((f.clut&63)*16+8,f.clut>>6),u.factor);
                coverage = glyphMask(mid.a>.5f ? .61f : .53f,size);
                return float4(saturate(ink.rgb*f.color*(255.f/128.f)),0)*coverage;
            }
        }
        if (u.filter==3 && size<1) {
            float2 centre=floor(f.uv+.5f), delta=f.uv-centre;
            float width=mix(.5f,1.f,smoothstep(.25f,1.f,size));
            return tap(centre+sign(delta)*max(float2(0),(abs(delta)-.5f)/width+.5f),coverage);
        }
        if (size<=1) return tap(f.uv,coverage,u.filter==4 ? 1-size : 0);
        dx *= .25f*min(1.f,16.f/max(length(dx),1.f));
        dy *= .25f*min(1.f,16.f/max(length(dy),1.f));
        float a,b,c,d;
        float4 t = tap(f.uv-dx-dy,a)+tap(f.uv+dx-dy,b)+tap(f.uv-dx+dy,c)+tap(f.uv+dx+dy,d);
        coverage = (a+b+c+d)*.25f;
        return t*.25f;
    }
};
constant int dither[16] = {-4,0,-3,1,2,-2,3,-1,-3,1,-4,0,3,-1,2,-2};
// Apple GPU framebuffer fetch blends against the ordered destination pixel,
// including reverse subtract and the PS1 mask bit, in a single draw.
// A screen-space draw contributes source + destination * transmission.
// Keep signed contributions for subtractive panels and the actual glyph
// coverage. Neither term depends on the current jittered world color.
inline float4 compose(float3 source, float transmission, float3 destination,
                      float mask, thread float4 &hud) {
    hud = float4(source, 1.f - transmission);
    return float4(source + destination * transmission, mask);
}

inline float4 shadePrim(Fragment f, float4 dst, constant Prim &u, texture2d<float> vram,
                        texture2d_array<float> pages, texture2d<float> image,
                        texture2d<float> replacement, texture2d<float> palette,
                        texture2d<float> previous, thread float4 &hud) {
    float2 dx=dfdx(f.uv), dy=dfdy(f.uv);
    if (f.clip<0 || (u.checkMask && dst.a>=.5f)) discard_fragment();
    float2 k = u.blend<0 ? float2(1,0) : u.blend==0 ? float2(.5f,.5f)
             : u.blend==2 ? float2(-1,1) : u.blend==3 ? float2(.25f,1) : float2(1,1);
    float mask = float(u.setMask);
    // GlCore packs the untextured light shape in the two unused page bits.
    // Integrate the pixel footprint before blending, including the destination
    // term for opaque stars and reverse-subtractive rays.
    int shape = f.page & 3;
    if ((f.page & 0x8000) && shape != 0) {
        float coverage = 1.f;
        if (shape >= 2) {
            float2 span = max(abs(dx) + abs(dy), float2(.00001f));
            float2 covered = saturate((.5f - abs(f.uv)) / span + .5f);
            coverage = shape == 2 ? covered.x * covered.y : covered.y;
            if (coverage <= 0.f) discard_fragment();
        }
        return compose(f.color * (coverage * k.x), mix(1.f, k.y, coverage), dst.rgb, mask, hud);
    }
    if (f.page & 0xe000) {
        int3 rgb = int3(f.color*255+.5f);
        if (!(f.page & 0x8000)) {
            bool replace = (f.page & 0x4000)==0;
            float2 size=float2(u.window.xy)+1;
            float2 coord=(f.uv-floor(f.uv/size)*size+float2(u.window.zw)-u.replacement.xy)/u.replacement.zw;
            float4 t=replace ? replacement.sample(linearEdge,coord) : image.sample(linearEdge,f.uv);
            if (!replace && (f.page&0x800)) {
                if (t.a<=0) discard_fragment();
                hud = float4(t.rgb * t.a, t.a);
                return float4(round(mix(dst.rgb,t.rgb,t.a)*31)/31.f,mask);
            }
            if (t.a<.5f) discard_fragment();
            rgb=(int3(t.rgb*255+.5f)*rgb)>>7;
            if (replace) {
                if (t.a<.95f) mask=1;
                else k=float2(1,0);
            }
        }
        if (!u.rgb && (f.page & 1024)) {
            int2 p=int2(floor(f.position.xy/u.factor-u.bias));
            rgb=clamp(rgb+dither[(p.y&3)*4+(p.x&3)],0,255);
        }
        float3 color=u.rgb ? saturate(float3(rgb)/255.f) : float3(min(rgb>>3,31))/31.f;
        return compose(color*k.x, k.y, dst.rgb, mask, hud);
    }
    if (u.filter == 6 || u.filter == 7) {
        float2 a = dx * .25f, b = dy * .25f;
        float4 tile = .25f * (image.sample(linearEdge,f.uv-a-b) + image.sample(linearEdge,f.uv+a-b)
                            + image.sample(linearEdge,f.uv-a+b) + image.sample(linearEdge,f.uv+a+b));
        float coverage = tile.a;
        if (coverage <= .001f) discard_fragment();
        if (u.filter == 7) {
            float3 art = saturate(tile.rgb / coverage * f.color * (255.f / 128.f));
            return compose(art*coverage, 1.f-coverage, dst.rgb, mask, hud);
        }
        float4 ink = wordAt(vram,int2((f.clut&63)*16+15,f.clut>>6),u.factor);
        if (all(ink == 0)) discard_fragment();
        float2 factors = ink.a > .5f ? k : float2(1,0);
        float3 rgb = saturate(f.color*ink.rgb*(255.f/128.f));
        return compose(rgb*factors.x*coverage, mix(1.f,factors.y,coverage), dst.rgb, max(mask,ink.a), hud);
    }
    Page page{vram,palette,pages,f,u,k};
    float coverage, unused;
    float4 t = page.samplePage(dx,dy,coverage);
    if (u.previous>0) {
        float2 uv=(f.uv-f.bounds.xy+.5f)/(f.bounds.zw-f.bounds.xy+1);
        float4 old=previous.sample(linearEdge,uv);
        t.rgb=mix(t.rgb,old.rgb,u.previous);
        coverage=mix(coverage,old.a,u.previous);
    }
    t /= max(coverage,.00001f);
    if (u.filter==1) coverage=step(.5f,coverage);
    float2 cell=floor(f.uv+.5f);
    if (u.inset.z>0 && all(f.uv>=u.inset.xy-1) && all(f.uv<u.inset.zw))
        coverage=all(cell>=u.inset.xy) && all(cell<u.inset.zw) ? 0.f : 1.f;
    if (coverage<=.001f) discard_fragment();
    float stp=page.decode(clamp(cell,f.bounds.xy,f.bounds.zw),unused).a;
    return compose(t.rgb*coverage, mix(1.f,t.a,coverage), dst.rgb, max(mask,stp), hud);
}

fragment float4 primFS(Fragment f [[stage_in]], float4 dst [[color(0)]],
                       constant Prim &u [[buffer(0)]], texture2d<float> vram [[texture(0)]],
                       texture2d_array<float> pages [[texture(1)]], texture2d<float> image [[texture(2)]],
                       texture2d<float> replacement [[texture(3)]], texture2d<float> palette [[texture(4)]],
                       texture2d<float> previous [[texture(5)]]) {
    float4 unused;
    return shadePrim(f,dst,u,vram,pages,image,replacement,palette,previous,unused);
}

struct HudOutput {
    float4 original [[color(0)]];
    float4 layer [[color(1)]];
};
fragment HudOutput hudFS(Fragment f [[stage_in]], float4 dst [[color(0)]],
                       constant Prim &u [[buffer(0)]], texture2d<float> vram [[texture(0)]],
                       texture2d_array<float> pages [[texture(1)]], texture2d<float> image [[texture(2)]],
                       texture2d<float> replacement [[texture(3)]], texture2d<float> palette [[texture(4)]],
                       texture2d<float> previous [[texture(5)]]) {
    HudOutput out;
    out.original = shadePrim(f,dst,u,vram,pages,image,replacement,palette,previous,out.layer);
    return out;
}

struct MeshVertex {
    packed_float4 position;
    packed_float2 uv;
    uchar4 color;
    packed_ushort4 bounds;
};
static_assert(sizeof(MeshVertex)==36, "IndexedMesh.VertexStride");
struct MeshParams {
    float4x4 basis;
    float2 fit, shift;
    float nearZ, paletteScale;
    int lit, blend;
    float cutoff;
};
struct Surface {
    float4 position [[position]];
    float2 uv;
    float4 bounds;
    float3 color;
};
vertex Surface meshVS(uint id [[vertex_id]], device const MeshVertex *v [[buffer(0)]],
                      device const uchar4 *lights [[buffer(1)]], constant MeshParams &u [[buffer(2)]]) {
    MeshVertex a = v[id];
    float4 p = u.basis * float4(a.position);
    p.xy = p.xy * u.fit + p.w * u.shift;
    p.y = -p.y;
    p.z = (p.z+p.w)*.5f;
    uchar4 c = u.lit ? lights[id] : a.color;
    float2 shift = float2(0, u.lit ? c.a : 0);
    return {p,float2(a.uv)*1024+shift,float4(a.bounds)+.5f+shift.xyxy,float3(c.rgb)/(u.lit ? 128.f : 255.f)};
}
float4 tile(texture2d<float> atlas, float2 p, float4 bounds, float2 cell, bool lit) {
    float2 coord = clamp(p,bounds.xy,bounds.zw)/1024.f;
    return atlas.sample(linearEdge,lit ? (coord+cell)*.25f : coord,level(0));
}
float4 gradeTile(texture2d<float> atlas, Surface s, float grade, float2 dx, float2 dy, bool lit) {
    float2 cell(fmod(grade,4.f),floor(grade*.25f));
    if (max(dot(dx,dx),dot(dy,dy))<=1) return tile(atlas,s.uv,s.bounds,cell,lit);
    dx *= .25f*min(1.f,16.f/max(length(dx),1.f));
    dy *= .25f*min(1.f,16.f/max(length(dy),1.f));
    return .25f*(tile(atlas,s.uv-dx-dy,s.bounds,cell,lit)+tile(atlas,s.uv+dx-dy,s.bounds,cell,lit)
                +tile(atlas,s.uv-dx+dy,s.bounds,cell,lit)+tile(atlas,s.uv+dx+dy,s.bounds,cell,lit));
}
fragment float4 meshFS(Surface s [[stage_in]], float4 dst [[color(0)]], texture2d<float> atlas [[texture(0)]],
                       constant MeshParams &u [[buffer(0)]]) {
    float2 dx=dfdx(s.uv), dy=dfdy(s.uv);
    float grade=clamp((1.f/s.position.w-u.nearZ)*u.paletteScale,0.f,15.f);
    float lo=floor(grade);
    float4 t=gradeTile(atlas,s,lo,dx,dy,u.lit);
    if (grade>lo) t=mix(t,gradeTile(atlas,s,lo+1,dx,dy,u.lit),grade-lo);
    if (t.a<u.cutoff || t.a<=0) discard_fragment();
    float opacity=u.blend==0 ? 128.f/255 : u.blend==3 ? 64.f/255 : 1.f;
    float3 rgb=saturate(t.rgb*s.color*(opacity/t.a));
    if (u.blend<0) return float4(rgb,0);
    return float4(dst.rgb*(u.blend==0 ? 1-t.a : 1)+(u.blend==2 ? -rgb : rgb)*t.a,dst.a);
}

// Motion is previous minus current in input pixels. The depth convention
// shared by track and car draws is 1 - 1/z. Project directions at infinity
// for the sky, omitting translation so it never follows nearby scenery.
struct FxUniforms {
    float4x4 toPrevious;
    float4 projection, prior;
    float2 viewportOffset;
    int mode, reset;
    uint2 origin;
    int hud, pad;
};
kernel void prepareTemporal(texture2d<float> world [[texture(0)]],
                            depth2d<float> z [[texture(2)]],
                            texture2d<uint,access::read> owners [[texture(3)]],
                            texture2d<half,access::write> color [[texture(4)]],
                            texture2d<float,access::write> depth [[texture(5)]],
                            texture2d<half,access::write> motion [[texture(6)]],
                            constant FxUniforms &u [[buffer(0)]], constant float4 *cars [[buffer(1)]],
                            uint2 pos [[thread_position_in_grid]]) {
    uint2 q=pos+u.origin;
    float2 size=float2(color.get_width(),color.get_height());
    // Reconstruct the unshifted position. Motion vectors exclude jitter.
    float2 p=float2(pos)+.5f-u.viewportOffset;
    float d=z.read(q);
    float2 mv=0;
    if (!u.reset) {
        uint owner=owners.read(q).r & 255;
        float4 car=cars[owner];
        if (owner && car.x>0) {
            float2 target=p+float2(u.origin);
            mv=target*(car.xy-1)+car.zw;
        } else if (!owner) {
            float2 uv=(2*p/size-1-u.projection.zw)/u.projection.xy;
            float4 v=u.toPrevious*float4(uv,1,1-d);
            if (v.z>.001f)
                mv=(v.xy/v.z*u.prior.xy+u.prior.zw+1)*.5f*size-p;
        }
    }
    depth.write(float4(d),pos);
    motion.write(half4(half2(clamp(mv,-size,size)),0,0),pos);
    float3 rgb=world.read(q).rgb;
    if (u.mode>=2) {
        float2 step=1.f/float2(world.get_width(),world.get_height());
        rgb=resolveColor(world,(float2(q)+.5f)*step,step,u.mode);
    }
    float3 linear=select(pow((rgb+.055f)/1.055f,float3(2.4f)),rgb/12.92f,rgb<=.04045f);
    color.write(half4(half3(linear),1),pos);
}

struct UiVertex { packed_float2 xy, uv; uchar4 color; };
struct Ui { float4 position [[position]]; float2 uv; float4 color; };
vertex Ui uiVS(uint id [[vertex_id]], device const UiVertex *vertices [[buffer(0)]],
               constant float2 &scale [[buffer(1)]]) {
    UiVertex v=vertices[id];
    return {float4(float2(v.xy)*scale+float2(-1,1),0,1),v.uv,float4(v.color)/255.f};
}
// The inputs are full-range, display-encoded RGB. Decode exactly once;
// the layer is linear Display P3, including for ordinary sRGB monitors.
float3 outputRGB(float3 rgb, float vivid) {
    // A monotone S curve keeps black, mid-gray and white fixed. No clipping
    // of near-black or near-white levels and no video-range expansion.
    rgb += vivid * .38f * rgb * (1.f-rgb) * (2.f*rgb-1.f);
    float3 linear = select(pow((rgb+.055f)/1.055f, float3(2.4f)),rgb/12.92f,rgb<=.04045f);
    const float3x3 srgbToP3(float3(.822462f,.033194f,.017083f),
                                float3(.177538f,.966806f,.072397f),
                                float3(0.f,0.f,.910520f));
    // The reference transform applies to the entire desktop UI. Only game
    // imagery in Vivid mode uses a wider range of the display primaries.
    return mix(srgbToP3*linear,linear,vivid*.80f);
}
inline float3 compositeHud(float3 world, float4 hud) {
    return saturate(world*(1-hud.a)+hud.rgb);
}
fragment float4 uiFS(Ui in [[stage_in]], texture2d<float> tex [[texture(0)]],
                     texture2d<float> overlay [[texture(1)]], constant float4 &options [[buffer(0)]],
                     constant float4 &hudRegion [[buffer(1)]]) {
    float4 sampled=tex.sample(linearEdge,in.uv);
    if (options.y>0) {
        float3 linear=saturate(sampled.rgb);
        float3 rgb=select(1.055f*pow(linear,float3(1.f/2.4f))-.055f,linear*12.92f,linear<=.0031308f);
        sampled=float4(rgb,1);
    }
    if (options.z>0) {
        float4 hud=overlay.sample(linearEdge,hudRegion.xy+in.uv*hudRegion.zw);
        sampled=float4(compositeHud(sampled.rgb,hud),1);
    }
    float4 color=in.color*sampled;
    return float4(outputRGB(color.rgb,options.x),color.a);
}
