using Silk.NET.OpenGL;

namespace RecompOne.Runtime.Hle;

internal static class GlShaders
{
    // Shared by GL 2.1 and the core backends. Filter decoded colors and coverage together.
    private const string PageFilter = """
        uniform sampler2D uPreviousImage;
        uniform float uPreviousWeight;
        uniform vec4 uInsetBounds;
        uniform int uPageFilter;
        vec4 pageTap(vec2 coord, out float coverage) {
            coord = clamp(coord, vUvBounds.xy, vUvBounds.zw);
            vec2 lo = floor(coord), hi = min(lo + 1.0, vUvBounds.zw);
            vec2 f = fract(coord);
            float a, b, c, d;
            vec4 tl = weighted(lo, a), tr = weighted(vec2(hi.x, lo.y), b);
            vec4 bl = weighted(vec2(lo.x, hi.y), c), br = weighted(hi, d);
            coverage = mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
            return mix(mix(tl, tr, f.x), mix(bl, br, f.x), f.y);
        }
        vec4 samplePage(out float coverage) {
            vec2 dx = dFdx(vUV), dy = dFdy(vUV);
            float footprint = max(dot(dx, dx), dot(dy, dy));
            vec4 color;
            // Nearest magnification keeps small HUD strokes and menu labels
            // legible. Preserve the footprint filter on shrinking tiles.
            if (!uTrueColor || (uPageFilter == 2 && footprint <= 1.0001)) {
                color = weighted(clamp(floor(vUV + 0.5), vUvBounds.xy, vUvBounds.zw), coverage);
            } else if (uPageFilter == 3 && footprint < 1.0) {
                // Narrow the kernel for magnified specular detail. Ease back
                // into the regular footprint as the projected car turns.
                vec2 centre = floor(vUV + 0.5);
                vec2 delta = vUV - centre;
                float width = mix(0.5, 1.0, smoothstep(0.25, 1.0, footprint));
                color = pageTap(centre + sign(delta) * max(vec2(0.0),
                    (abs(delta) - 0.5) / width + 0.5), coverage);
            } else if (footprint <= 1.0) {
                color = pageTap(vUV, coverage);
            } else {
                // Integrate along both pixel axes on receding roads and oblique walls.
                dx *= 0.25 * min(1.0, 16.0 / max(length(dx), 1.0));
                dy *= 0.25 * min(1.0, 16.0 / max(length(dy), 1.0));
                float a, b, c, d;
                color = pageTap(vUV - dx - dy, a) + pageTap(vUV + dx - dy, b)
                      + pageTap(vUV - dx + dy, c) + pageTap(vUV + dx + dy, d);
                color *= 0.25;
                coverage = (a + b + c + d) * 0.25;
            }
            if (uPreviousWeight > 0.0) {
                vec2 uv = (vUV - vUvBounds.xy + 0.5) / (vUvBounds.zw - vUvBounds.xy + 1.0);
                #if __VERSION__ >= 130
                vec4 previous = texture(uPreviousImage, uv);
                #else
                vec4 previous = texture2D(uPreviousImage, uv);
                #endif
                color.rgb = mix(color.rgb, previous.rgb, uPreviousWeight);
                coverage = mix(coverage, previous.a, uPreviousWeight);
            }
            color /= max(coverage, 0.00001);
            // A keyed surface owns either all or none of a depth sample. A
            // partly blended leaf writing full depth traps the sky in its rim.
            if (uPageFilter == 1) coverage = step(0.5, coverage);
            // An adjoining sprite fills this cutout. Both primitives must assign
            // the edge to exactly one surface, including on fractional output scales.
            if (uInsetBounds.z > 0.0 && all(greaterThanEqual(vUV, uInsetBounds.xy - 1.0)) &&
                all(lessThan(vUV, uInsetBounds.zw))) {
                vec2 cell = floor(vUV + 0.5);
                coverage = all(greaterThanEqual(cell, uInsetBounds.xy)) &&
                           all(lessThan(cell, uInsetBounds.zw)) ? 0.0 : 1.0;
            }
            return color;
        }
        """;

    public const string FullscreenVs = """
                                       #version 330 core
                                       layout(location = 0) in vec2 aPos;
                                       out vec2 vUv;
                                       void main() {
                                           vUv = aPos * 0.5 + 0.5;
                                           gl_Position = vec4(aPos, 0.0, 1.0);
                                       }
                                       """;

    internal const string RaceAA = """
                                  uniform int uRaceAA;
                                  uniform vec2 uPixel;
                                  float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
                                  vec3 resolveColor(vec2 uv) {
                                      vec3 center = sampleRGB(uv);
                                      if (uRaceAA == 0) return center;
                                      vec2 d = uPixel;
                                      float nw = luma(sampleRGB(uv - d));
                                      float ne = luma(sampleRGB(uv + vec2(d.x, -d.y)));
                                      float sw = luma(sampleRGB(uv + vec2(-d.x, d.y)));
                                      float se = luma(sampleRGB(uv + d));
                                      float mid = luma(center);
                                      float lowY = min(mid, min(min(nw, ne), min(sw, se)));
                                      float highY = max(mid, max(max(nw, ne), max(sw, se)));
                                      if (highY - lowY < max(0.03125, highY * (uRaceAA == 3 ? 0.063 : 0.125))) return center;
                                      vec2 dir = vec2(sw + se - nw - ne, nw + sw - ne - se);
                                      float bias = max(0.0078125, (nw + ne + sw + se) * 0.03125);
                                      float span = uRaceAA == 1 ? 4.0 : 8.0;
                                      dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + bias), -span, span) * d;
                                      vec3 a = (sampleRGB(uv - dir / 6.0) + sampleRGB(uv + dir / 6.0)) * 0.5;
                                      if (uRaceAA == 1) return a;
                                      vec3 b = (sampleRGB(uv - dir * 0.5) + sampleRGB(uv + dir * 0.5)) * 0.25 + a * 0.5;
                                      if (uRaceAA == 3) {
                                          vec3 inner = sampleRGB(uv - dir / 3.0) + sampleRGB(uv + dir / 3.0);
                                          b = (2.0 * b + 0.5 * inner) / 3.0;
                                      }
                                      float y = luma(b);
                                      return y < lowY || y > highY ? a : b;
                                  }
                                  """;

    public const string PresentFs = """
                                    #version 330 core
                                    in vec2 vUv;
                                    uniform sampler2D uVram;
                                    uniform vec2 uOrigin;
                                    uniform vec2 uSize;
                                    uniform vec2 uTexSize;
                                    out vec4 oColor;
                                    vec3 sampleRGB(vec2 p) { return texture(uVram, p).rgb; }
                                    """ + "\n" + RaceAA + "\n" + """
                                    void main() {
                                        vec2 t = (uOrigin + vUv * uSize) / uTexSize;
                                        oColor = vec4(resolveColor(t), 1.0);
                                    }
                                    """;

    public const string Present24Fs = """
                                      #version 330 core
                                      in vec2 vUv;
                                      uniform sampler2D uVram;
                                      uniform vec2 uOrigin;
                                      uniform vec2 uSize;
                                      uniform int uScale;
                                      out vec4 oColor;

                                      int u5(float f) { return int(floor(f * 31.0 + 0.5)); }
                                      int texel16(int lin) {
                                          vec4 p = texelFetch(uVram, ivec2((lin & 1023) * uScale, ((lin >> 10) & 511) * uScale), 0);
                                          return u5(p.r) | (u5(p.g) << 5) | (u5(p.b) << 10) | (int(ceil(p.a)) << 15);
                                      }
                                      int byteAt(int b) {
                                          int t = texel16(b >> 1);
                                          return (b & 1) == 0 ? (t & 0xff) : ((t >> 8) & 0xff);
                                      }
                                      void main() {
                                          int px = int(floor(vUv.x * uSize.x));
                                          int py = int(floor(vUv.y * uSize.y));
                                          int ty = int(uOrigin.y) + py;
                                          int base = (ty * 1024 + int(uOrigin.x)) * 2 + px * 3;
                                          oColor = vec4(float(byteAt(base)) / 255.0, float(byteAt(base + 1)) / 255.0,
                                                        float(byteAt(base + 2)) / 255.0, 1.0);
                                      }
                                      """;

    public const string PrimVs = """
                                 #version 330 core
                                 layout(location = 0) in vec2  inPos;
                                 layout(location = 1) in vec3  inColorF;
                                 layout(location = 2) in float inClutF;
                                 layout(location = 3) in float inTexpageF;
                                 layout(location = 4) in vec2  inUV;
                                 layout(location = 6) in vec4 inUvBounds;
                                 layout(location = 5) in float inW;
                                 layout(location = 7) in vec2 inInvDepth;
                                 layout(location = 8) in float inMaterialPage;
                                 uniform ivec4 uSkyEdges[64];

                                 noperspective out vec4 vColor;
                                 flat out vec4 vUvBounds;
                                 out float vClipDistance;
                                 out vec2 vUV;
                                 flat out ivec2 clutBase;
                                 flat out ivec2 pageBase;
                                 flat out int   texMode;
                                 flat out int   vDither;
                                 flat out int   vRepClut;
                                 flat out int   vMaterialPage;
                                 flat out ivec4 vSkyEdges;

                                 uniform vec2 uVertexOffset;
                                 uniform vec2 uPosBias;
                                 uniform vec2 uFbInv;
                                 uniform bool uDepthEnabled;
                                 uniform float uLayerSlack;

                                 void main() {
                                     vUvBounds = inUvBounds;
                                     vClipDistance = inInvDepth.y;
                                     vec2 p = (inPos + uVertexOffset + uPosBias) * uFbInv - 1.0;
                                     float invDepth = inInvDepth.x / max(inInvDepth.x, 1.0 - uLayerSlack * inInvDepth.x);
                                     gl_Position = vec4(p * inW, uDepthEnabled ? inW * (1.0 - 2.0 * invDepth) : 0.0, inW);

                                     int inClut = int(inClutF + 0.5);
                                     int inTexpage = int(inTexpageF + 0.5);

                                     vColor = vec4(inColorF, 0.0) / 255.0;
                                     vDither = (inTexpage >> 10) & 1;
                                     vRepClut = (inTexpage >> 12) & 1;
                                     int material = int(inMaterialPage);
                                     vMaterialPage = material < 0 ? -1 : material & 255;
                                     vSkyEdges = material >= 256 ? uSkyEdges[(material >> 8) - 1] : ivec4(0);

                                     if ((inTexpage & 0x8000) != 0) {
                                         int shape = inTexpage & 3;
                                         texMode = shape == 0 ? 4 : 7 + shape;
                                         vUV = inUV;
                                     } else if ((inTexpage & 0x4000) != 0) {
                                         texMode = (inTexpage & 0x800) != 0 ? 7 : 5;
                                         vUV = inUV;
                                     } else if ((inTexpage & 0x2000) != 0) {
                                         texMode = 6;
                                         vUV = inUV;
                                     } else {
                                         texMode = (inTexpage >> 7) & 3;
                                         vUV = inUV;
                                         pageBase = ivec2((inTexpage & 0xf) * 64, ((inTexpage >> 4) & 1) * 256);
                                         clutBase = ivec2((inClut & 0x3f) * 16, (inClut >> 6) & 0x1ff);
                                     }
                                 }
                                 """;

    public const string PrimFs = """
                                 #version 330 core
                                 noperspective in vec4 vColor;
                                 flat in vec4 vUvBounds;
                                 in float vClipDistance;
                                 in vec2 vUV;
                                 flat in ivec2 clutBase;
                                 flat in ivec2 pageBase;
                                 flat in int   texMode;
                                 flat in int   vDither;
                                 flat in int   vRepClut;
                                 flat in int   vMaterialPage;
                                 flat in ivec4 vSkyEdges;

                                 layout(location = 0, index = 0) out vec4 FragColor;
                                 layout(location = 0, index = 1) out vec4 BlendColor;

                                 uniform sampler2D uVram;
                                 uniform sampler2D uDest;
                                 uniform sampler2D uExtTex;
                                 uniform sampler2D uRepTex;
                                 uniform sampler2D uRepClut;
                                 uniform sampler2DArray uResolvedPages;
                                 uniform vec4  uRepRect;
                                 uniform float uRepClutCount;
                                 uniform ivec4 uTexWindow;
                                 uniform vec4  uBlend;
                                 uniform vec4  uBlendOpaque = vec4(1.0, 1.0, 1.0, 0.0);
                                 uniform float uSetMask;
                                 uniform int   uCheckMask;
                                 uniform bool uTrueColor;
                                 uniform int   uScale;
                                 uniform vec2  uPosBias;

                                 const int ditherTbl[16] = int[16](
                                     -4,  0, -3,  1,
                                      2, -2,  3, -1,
                                     -3,  1, -4,  0,
                                      3, -1,  2, -2 );

                                 int u5(float f) { return int(floor(f * 31.0 + 0.5)); }
                                 vec4 fetch(ivec2 c) { return texelFetch(uVram, (c & ivec2(1023, 511)) * uScale, 0); }
                                 int fetch16(ivec2 c) {
                                     vec4 p = fetch(c);
                                     return u5(p.r) | (u5(p.g) << 5) | (u5(p.b) << 10) | (int(ceil(p.a)) << 15);
                                 }
                                 vec3 quant5(ivec3 c8) {
                                     if (uTrueColor) return clamp(vec3(c8) / 255.0, 0.0, 1.0);
                                     if (vDither != 0) {
                                         ivec2 vp = ivec2(floor(gl_FragCoord.xy / float(uScale) - uPosBias));
                                         c8 = clamp(c8 + ditherTbl[(vp.y & 3) * 4 + (vp.x & 3)], 0, 255);
                                     }
                                     return vec3(min(c8 >> 3, 31)) / 31.0;
                                 }

                                 // Landscape columns line up from the bottom, dome rows
                                 // from minimum U. Only mix like coverage before filtering.
                                 vec3 joinedSky(vec2 p, vec4 current) {
                                     int column = p.x == vUvBounds.x ? vSkyEdges.x :
                                                  p.x == vUvBounds.z ? vSkyEdges.y : 0;
                                     int row = p.y == vUvBounds.y ? vSkyEdges.z :
                                               p.y == vUvBounds.w ? vSkyEdges.w : 0;
                                     int edge = column != 0 ? column : abs(row);
                                     if (edge == 0) return current.rgb;
                                     ivec2 at = ivec2(edge & 255, (edge >> 8) & 255);
                                     if (column != 0) at.y -= int(vUvBounds.w - p.y);
                                     else at.x += sign(row) * int(p.x - vUvBounds.x);
                                     if (at.y < 0) return current.rgb;
                                     vec4 other = texelFetch(uResolvedPages, ivec3(at, (edge >> 16) - 1), 0);
                                     return other.a == current.a ? (current.rgb + other.rgb) * 0.5 : current.rgb;
                                 }

                                 vec4 decoded(vec2 p, out float covered) {
                                     ivec2 uv = ((ivec2(p) & uTexWindow.xy) | uTexWindow.zw) & 255;
                                     if (vMaterialPage >= 0) {
                                         vec4 material = texelFetch(uResolvedPages, ivec3(uv, vMaterialPage), 0);
                                         if (vSkyEdges != ivec4(0) && material.a != 0.0)
                                             material.rgb = joinedSky(p, material);
                                         covered = step(0.25, material.a);
                                         return vec4(material.rgb, step(0.5, material.a));
                                     }
                                     vec4 texel;
                                     if (texMode == 0) {
                                         int s = fetch16(ivec2(pageBase.x + (uv.x >> 2), pageBase.y + uv.y));
                                         int idx = (s >> ((uv.x & 3) << 2)) & 0xf;
                                         texel = vRepClut != 0
                                             ? texture(uRepClut, vec2((float(idx) + 0.5) / uRepClutCount, 0.5))
                                             : fetch(ivec2(clutBase.x + idx, clutBase.y));
                                     } else if (texMode == 1) {
                                         int s = fetch16(ivec2(pageBase.x + (uv.x >> 1), pageBase.y + uv.y));
                                         int idx = (s >> ((uv.x & 1) << 3)) & 0xff;
                                         texel = vRepClut != 0
                                             ? texture(uRepClut, vec2((float(idx) + 0.5) / uRepClutCount, 0.5))
                                             : fetch(ivec2(clutBase.x + idx, clutBase.y));
                                     } else {
                                         texel = fetch(ivec2(pageBase.x + uv.x, pageBase.y + uv.y));
                                     }
                                     bool customPalette = vRepClut != 0 && texMode < 2;
                                     covered = customPalette ? step(0.5, texel.a)
                                                             : float(any(notEqual(texel, vec4(0.0))));
                                     float stp = customPalette ? float(texel.a < 0.95) : step(0.5, texel.a);
                                     return vec4(texel.rgb, stp) * covered;
                                 }

                                 vec4 weighted(vec2 coord, out float coverage) {
                                     vec4 t = decoded(coord, coverage);
                                     vec4 factors = t.a > 0.5 ? uBlend : uBlendOpaque;
                                     vec3 rgb = clamp(t.rgb * vColor.rgb * (255.0 / 128.0), 0.0, 1.0);
                                     return vec4(rgb * factors.rgb, factors.a) * coverage;
                                 }
                                 """ + "\n" + PageFilter + "\n" + """
                                 void main() {
                                     if (vClipDistance < 0.0) discard;
                                     if (uCheckMask != 0 && texelFetch(uDest, ivec2(gl_FragCoord.xy), 0).a >= 0.5) discard;

                                     if (texMode >= 8) {
                                         float cov = 1.0;
                                         if (texMode >= 9) {
                                             vec2 span = max(fwidth(vUV), vec2(0.00001));
                                             vec2 covered = clamp((0.5 - abs(vUV)) / span + 0.5, 0.0, 1.0);
                                             cov = texMode == 9 ? covered.x * covered.y : covered.y;
                                             if (cov <= 0.0) discard;
                                         }
                                         FragColor = vec4(vColor.rgb, uSetMask);
                                         BlendColor = vec4(cov * uBlend.rgb, mix(1.0, uBlend.a, cov));
                                         return;
                                     }

                                     if (texMode == 4) {
                                         FragColor = vec4(quant5(ivec3(vColor.rgb * 255.0 + 0.5)), uSetMask);
                                         BlendColor = uBlend;
                                         return;
                                     }

                                     if (texMode == 7) {
                                         vec4 img = texture(uExtTex, vUV);
                                         if (img.a <= 0.0) discard;
                                         vec3 dst = texelFetch(uDest, ivec2(gl_FragCoord.xy), 0).rgb;
                                         vec3 rgb = mix(dst, img.rgb, img.a);
                                         FragColor = vec4(floor(rgb * 31.0 + 0.5) / 31.0, uSetMask);
                                         BlendColor = uBlendOpaque;
                                         return;
                                     }

                                     if (texMode == 5) {
                                         vec4 img = texture(uExtTex, vUV);
                                         if (img.a < 0.5) discard;
                                         ivec3 e8 = (ivec3(img.rgb * 255.0 + 0.5) * ivec3(vColor.rgb * 255.0 + 0.5)) >> 7;
                                         FragColor = vec4(quant5(e8), uSetMask);
                                         BlendColor = uBlend;
                                         return;
                                     }


                                     if (texMode == 6) {
                                         vec2 win = vec2(uTexWindow.xy) + 1.0;
                                         vec2 fuv = mod(vUV, win) + vec2(uTexWindow.zw);
                                         vec2 t = (fuv - uRepRect.xy) / uRepRect.zw;
                                         vec4 img = texture(uRepTex, t);
                                         if (img.a < 0.5) discard;
                                         ivec3 e8 = (ivec3(img.rgb * 255.0 + 0.5) * ivec3(vColor.rgb * 255.0 + 0.5)) >> 7;
                                         float stp = img.a < 0.95 ? 1.0 : 0.0;
                                         FragColor = vec4(quant5(e8), max(stp, uSetMask));
                                         BlendColor = stp > 0.5 ? uBlend : uBlendOpaque;
                                         return;
                                     }

                                     float coverage;
                                     vec4 texel = samplePage(coverage);
                                     if (coverage <= 0.001) discard;
                                     float nearestCoverage;
                                     vec4 nearest = decoded(clamp(floor(vUV + 0.5), vUvBounds.xy, vUvBounds.zw), nearestCoverage);
                                     vec3 rgb = texel.rgb;
                                     float stp = nearest.a;
                                     FragColor = vec4(rgb, max(stp, uSetMask));
                                     BlendColor = vec4(vec3(coverage), mix(1.0, texel.a, coverage));

                                 }
                                 """;

    public const string FullscreenVs120 = """
                                          #version 120
                                          attribute vec2 aPos;
                                          varying vec2 vUv;
                                          void main() {
                                              vUv = aPos * 0.5 + 0.5;
                                              gl_Position = vec4(aPos, 0.0, 1.0);
                                          }
                                          """;

    public const string PresentFs120 = """
                                       #version 120
                                       varying vec2 vUv;
                                       uniform sampler2D uVram;
                                       uniform vec2 uOrigin;
                                       uniform vec2 uSize;
                                       uniform vec2 uTexSize;
                                       vec3 sampleRGB(vec2 p) { return texture2D(uVram, p).rgb; }
                                       """ + "\n" + RaceAA + "\n" + """
                                       void main() {
                                           vec2 t = (uOrigin + vUv * uSize) / uTexSize;
                                           gl_FragColor = vec4(resolveColor(t), 1.0);
                                       }
                                       """;

    public const string Present24Fs120 = """
                                         #version 120
                                         varying vec2 vUv;
                                         uniform sampler2D uVram;
                                         uniform vec2 uOrigin;
                                         uniform vec2 uSize;
                                         uniform vec2 uVramSize;
                                         uniform float uScale;

                                         float u5(float f) { return floor(f * 31.0 + 0.5); }

                                         float texel16(float lin) {
                                             float x = mod(lin, 1024.0);
                                             float y = floor(lin / 1024.0);
                                             vec2 uv = (vec2(x, y) * uScale + 0.5) / uVramSize;
                                             vec4 p = texture2D(uVram, uv);
                                             return u5(p.r) + u5(p.g) * 32.0 + u5(p.b) * 1024.0 + ceil(p.a) * 32768.0;
                                         }

                                         float byteAt(float b) {
                                             float t = texel16(floor(b * 0.5));
                                             return mod(b, 2.0) < 0.5 ? mod(t, 256.0) : floor(t / 256.0);
                                         }

                                         void main() {
                                             float px = floor(vUv.x * uSize.x);
                                             float py = floor(vUv.y * uSize.y);
                                             float ty = uOrigin.y + py;
                                             float base = (ty * 1024.0 + uOrigin.x) * 2.0 + px * 3.0;
                                             gl_FragColor = vec4(byteAt(base) / 255.0, byteAt(base + 1.0) / 255.0, byteAt(base + 2.0) / 255.0, 1.0);
                                         }
                                         """;

    public const string BlitVs120 = """
                                    #version 120
                                    attribute vec2 aPos;
                                    uniform vec4 uDstRect;
                                    uniform vec4 uSrcRect;
                                    varying vec2 vSrc;
                                    void main() {
                                        vec2 unit = aPos * 0.5 + 0.5;
                                        vSrc = uSrcRect.xy + unit * uSrcRect.zw;
                                        vec2 p = uDstRect.xy + unit * uDstRect.zw;
                                        gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
                                    }
                                    """;

    public const string BlitFs120 = """
                                    #version 120
                                    varying vec2 vSrc;
                                    uniform sampler2D uSrc;
                                    void main() { gl_FragColor = texture2D(uSrc, vSrc); }
                                    """;

    public const string PrimVs120 = """
                                    #version 120
                                    attribute vec2  inPos;
                                    attribute float inW;
                                    attribute vec2 inInvDepth;
                                    attribute vec3  inColorF;
                                    attribute float inClutF;
                                    attribute float inTexpageF;
                                    attribute vec4 inUvBounds;
                                    attribute vec2  inUV;

                                    varying vec4  vColor;
                                    varying vec4 vUvBounds;
                                    varying float vClipDistance;
                                    varying vec2  vUV;
                                    varying vec2  vClutBase;
                                    varying vec2  vPageBase;
                                    varying float vTexMode;
                                    varying float vDither;
                                    varying float vRepClut;

                                    uniform vec2 uVertexOffset;
                                    uniform vec2 uPosBias;
                                    uniform vec2 uFbInv;
                                    uniform bool uDepthEnabled;
                                    uniform float uLayerSlack;

                                    float bitAt(float v, float bit) { return floor(mod(v / bit, 2.0)); }

                                    void main() {
                                        vUvBounds = inUvBounds;
                                        vClipDistance = inInvDepth.y;
                                        vec2 p = (inPos + uVertexOffset + uPosBias) * uFbInv - 1.0;
                                        float invDepth = inInvDepth.x / max(inInvDepth.x, 1.0 - uLayerSlack * inInvDepth.x);
                                        gl_Position = vec4(p * inW, uDepthEnabled ? inW * (1.0 - 2.0 * invDepth) : 0.0, inW);

                                        float tp = floor(inTexpageF + 0.5);
                                        float clut = floor(inClutF + 0.5);

                                        vColor = vec4(inColorF / 255.0, 0.0);
                                        vDither = bitAt(tp, 1024.0);
                                        vRepClut = bitAt(tp, 4096.0);
                                        vUV = inUV;
                                        vClutBase = vec2(0.0);
                                        vPageBase = vec2(0.0);

                                        if (bitAt(tp, 32768.0) > 0.5) {
                                            vTexMode = 4.0;
                                        } else if (bitAt(tp, 16384.0) > 0.5) {
                                            vTexMode = bitAt(tp, 2048.0) > 0.5 ? 7.0 : 5.0;
                                        } else if (bitAt(tp, 8192.0) > 0.5) {
                                            vTexMode = 6.0;
                                        } else {
                                            vTexMode = floor(mod(tp / 128.0, 4.0));
                                            vPageBase = vec2(mod(tp, 16.0) * 64.0, bitAt(tp, 16.0) * 256.0);
                                            vClutBase = vec2(mod(clut, 64.0) * 16.0, mod(floor(clut / 64.0), 512.0));
                                        }
                                    }
                                    """;

    //gl 2.1 has no dual source blending =/ has to do by hand
    public const string PrimFs120 = """
                                    #version 120
                                    varying vec4  vColor;
                                    varying vec4 vUvBounds;
                                    varying float vClipDistance;
                                    varying vec2  vUV;
                                    varying vec2  vClutBase;
                                    varying vec2  vPageBase;
                                    varying float vTexMode;
                                    varying float vDither;
                                    varying float vRepClut;

                                    uniform sampler2D uVram;
                                    uniform sampler2D uDest;
                                    uniform sampler2D uExtTex;
                                    uniform sampler2D uRepTex;
                                    uniform sampler2D uRepClut;
                                    uniform vec4  uRepRect;
                                    uniform float uRepClutCount;
                                    uniform vec4  uTexWindow;
                                    uniform float uSetMask;
                                    uniform float uCheckMask;
                                    uniform bool uTrueColor;
                                    uniform float uScale;
                                    uniform vec2  uPosBias;
                                    uniform vec2  uVramSize;
                                    uniform vec2  uDestSize;
                                    uniform float uSemiTrans;
                                    uniform float uBlendMode;

                                    float u5(float f) { return floor(f * 31.0 + 0.5); }

                                    vec4 fetch(vec2 c) {
                                        vec2 w = vec2(mod(c.x, 1024.0), mod(c.y, 512.0));
                                        return texture2D(uVram, (w * uScale + 0.5) / uVramSize);
                                    }

                                    float fetch16(vec2 c) {
                                        vec4 p = fetch(c);
                                        return u5(p.r) + u5(p.g) * 32.0 + u5(p.b) * 1024.0 + ceil(p.a) * 32768.0;
                                    }

                                    vec3 quant5(vec3 c8) {
                                        if (uTrueColor) return clamp(c8 / 255.0, 0.0, 1.0);
                                        if (vDither > 0.5) {
                                            vec2 vp = floor(gl_FragCoord.xy / uScale - uPosBias);
                                            float col = mod(vp.x, 4.0);
                                            float row = mod(vp.y, 4.0);
                                            float d = 0.0;
                                            if (row < 0.5)      d = col < 0.5 ? -4.0 : (col < 1.5 ?  0.0 : (col < 2.5 ? -3.0 :  1.0));
                                            else if (row < 1.5) d = col < 0.5 ?  2.0 : (col < 1.5 ? -2.0 : (col < 2.5 ?  3.0 : -1.0));
                                            else if (row < 2.5) d = col < 0.5 ? -3.0 : (col < 1.5 ?  1.0 : (col < 2.5 ? -4.0 :  0.0));
                                            else                d = col < 0.5 ?  3.0 : (col < 1.5 ? -1.0 : (col < 2.5 ?  2.0 : -2.0));
                                            c8 = clamp(c8 + d, 0.0, 255.0);
                                        }
                                        return min(floor(c8 / 8.0), 31.0) / 31.0;
                                    }

                                    vec3 blendWith(vec3 src, vec3 dst) {
                                        if (uBlendMode < 0.5) return (dst + src) * 0.5;
                                        if (uBlendMode < 1.5) return dst + src;
                                        if (uBlendMode < 2.5) return dst - src;
                                        return dst + src * 0.25;
                                    }

                                    vec4 decoded(vec2 p, out float covered) {
                                        vec2 uv = mod(p, 256.0);
                                        for (int i = 3; i < 8; i++) {
                                            float bit = exp2(float(i));
                                            vec2 masked = 1.0 - mod(floor(uTexWindow.xy / bit), 2.0);
                                            uv += masked * (mod(floor(uTexWindow.zw / bit), 2.0) - mod(floor(uv / bit), 2.0)) * bit;
                                        }
                                        vec4 texel;
                                        if (vTexMode < 0.5) {
                                            float s = fetch16(vec2(vPageBase.x + floor(uv.x / 4.0), vPageBase.y + uv.y));
                                            float lane = mod(uv.x, 4.0);
                                            float div = lane < 0.5 ? 1.0 : (lane < 1.5 ? 16.0 : (lane < 2.5 ? 256.0 : 4096.0));
                                            float idx = mod(floor(s / div), 16.0);
                                            texel = vRepClut > 0.5
                                                ? texture2D(uRepClut, vec2((idx + 0.5) / uRepClutCount, 0.5))
                                                : fetch(vec2(vClutBase.x + idx, vClutBase.y));
                                        } else if (vTexMode < 1.5) {
                                            float s = fetch16(vec2(vPageBase.x + floor(uv.x / 2.0), vPageBase.y + uv.y));
                                            float div = mod(uv.x, 2.0) < 0.5 ? 1.0 : 256.0;
                                            float idx = mod(floor(s / div), 256.0);
                                            texel = vRepClut > 0.5
                                                ? texture2D(uRepClut, vec2((idx + 0.5) / uRepClutCount, 0.5))
                                                : fetch(vec2(vClutBase.x + idx, vClutBase.y));
                                        } else {
                                            texel = fetch(vec2(vPageBase.x + uv.x, vPageBase.y + uv.y));
                                        }
                                        bool customPalette = vRepClut > 0.5 && vTexMode < 1.5;
                                        covered = customPalette ? step(0.5, texel.a)
                                                                : float(any(notEqual(texel, vec4(0.0))));
                                        float stp = customPalette ? float(texel.a < 0.95) : step(0.5, texel.a);
                                        return vec4(texel.rgb, stp) * covered;
                                    }

                                    vec4 weighted(vec2 coord, out float coverage) {
                                        vec4 t = decoded(coord, coverage);
                                        vec3 rgb = clamp(t.rgb * vColor.rgb * (255.0 / 128.0), 0.0, 1.0);
                                        vec3 dst = texture2D(uDest, gl_FragCoord.xy / uDestSize).rgb;
                                        if (uSemiTrans * t.a > 0.5) rgb = clamp(blendWith(rgb, dst), 0.0, 1.0);
                                        return vec4(rgb, t.a) * coverage;
                                    }
                                    """ + "\n" + PageFilter + "\n" + """
                                    void main() {
                                        if (vClipDistance < 0.0) discard;
                                        vec2 destUv = gl_FragCoord.xy / uDestSize;
                                        vec4 dstTexel = texture2D(uDest, destUv);
                                        if (uCheckMask > 0.5 && dstTexel.a >= 0.5) discard;

                                        float coverage = 1.0;
                                        vec3 rgb;
                                        float stp;
                                        float mask;

                                        if (vTexMode > 6.5) {
                                            vec4 img = texture2D(uExtTex, vUV);
                                            if (img.a <= 0.0) discard;
                                            vec3 blended = mix(dstTexel.rgb, img.rgb, img.a);
                                            gl_FragColor = vec4(floor(blended * 31.0 + 0.5) / 31.0, uSetMask);
                                            return;
                                        }

                                        if (vTexMode > 3.5 && vTexMode < 4.5) {
                                            rgb = vColor.rgb * 255.0;
                                            stp = 1.0;
                                            mask = uSetMask;
                                        } else if (vTexMode > 4.5 && vTexMode < 5.5) {
                                            vec4 img = texture2D(uExtTex, vUV);
                                            if (img.a < 0.5) discard;
                                            rgb = floor(img.rgb * 255.0 + 0.5) * floor(vColor.rgb * 255.0 + 0.5) / 128.0;
                                            stp = 1.0;
                                            mask = uSetMask;
                                        } else {
                                            vec2 win = uTexWindow.xy + 1.0;
                                            vec2 fuv = vec2(mod(vUV.x, win.x), mod(vUV.y, win.y)) + uTexWindow.zw;



                                            if (vTexMode > 5.5) {
                                                vec2 t = (fuv - uRepRect.xy) / uRepRect.zw;
                                                vec4 img = texture2D(uRepTex, t);
                                                if (img.a < 0.5) discard;
                                                rgb = floor(img.rgb * 255.0 + 0.5) * floor(vColor.rgb * 255.0 + 0.5) / 128.0;
                                                stp = img.a < 0.95 ? 1.0 : 0.0;
                                                mask = max(stp, uSetMask);
                                            } else {
                                                vec4 texel = samplePage(coverage);
                                                if (coverage <= 0.001) discard;
                                                rgb = texel.rgb * 255.0;
                                                stp = step(0.5, texel.a);
                                                mask = max(stp, uSetMask);
                                                stp = 0.0; // Page filtering already blended each color class.
                                            }
                                        }

                                        vec3 outRgb = quant5(floor(rgb));
                                        if (uSemiTrans * stp > 0.5) outRgb = clamp(blendWith(outRgb, dstTexel.rgb), 0.0, 1.0);

                                        gl_FragColor = vec4(mix(dstTexel.rgb, outRgb, coverage), mask);
                                    }
                                    """;

    private static readonly (uint Index, string Name)[] PrimAttribs =
    [
        (0, "inPos"), (1, "inColorF"), (2, "inClutF"), (3, "inTexpageF"), (4, "inUV"), (5, "inW"), (6, "inUvBounds"), (7, "inInvDepth")
    ];

    public static uint BuildPrim(GL gl, string vsSrc, string fsSrc, string name)
    {
        return Build(gl, vsSrc, fsSrc, name, PrimAttribs);
    }

    public static uint BuildFullscreen(GL gl, string vsSrc, string fsSrc, string name)
    {
        return Build(gl, vsSrc, fsSrc, name, [(0, "aPos")]);
    }

    public static uint Build(GL gl, string vsSrc, string fsSrc, string name, out string? error)
    {
        error = null;
        var vs = CompileStage(gl, ShaderType.VertexShader, vsSrc, name, out var vsLog);
        var fs = CompileStage(gl, ShaderType.FragmentShader, fsSrc, name, out var fsLog);
        if (vs == 0 || fs == 0)
        {
            error = vsLog ?? fsLog;
            if (vs != 0) gl.DeleteShader(vs);
            if (fs != 0) gl.DeleteShader(fs);
            return 0;
        }

        var prog = gl.CreateProgram();
        gl.AttachShader(prog, vs);
        gl.AttachShader(prog, fs);
        gl.LinkProgram(prog);
        gl.GetProgram(prog, ProgramPropertyARB.LinkStatus, out var ok);
        if (ok == 0)
        {
            error = gl.GetProgramInfoLog(prog);
            gl.DeleteProgram(prog);
            prog = 0;
        }

        gl.DeleteShader(vs);
        gl.DeleteShader(fs);
        return prog;
    }

    private static uint CompileStage(GL gl, ShaderType type, string src, string name, out string? log)
    {
        log = null;
        var sh = gl.CreateShader(type);
        gl.ShaderSource(sh, Ascii(src));
        gl.CompileShader(sh);
        gl.GetShader(sh, ShaderParameterName.CompileStatus, out var ok);
        if (ok == 0)
        {
            log = $"{type}: {gl.GetShaderInfoLog(sh)}";
            gl.DeleteShader(sh);
            return 0;
        }

        return sh;
    }

    public static uint Build(GL gl, string vsSrc, string fsSrc, string name,
        (uint Index, string Name)[]? attribs = null)
    {
        var vs = CompileStage(gl, ShaderType.VertexShader, vsSrc, name);
        var fs = CompileStage(gl, ShaderType.FragmentShader, fsSrc, name);
        if (vs == 0 || fs == 0) return 0;

        var prog = gl.CreateProgram();
        gl.AttachShader(prog, vs);
        gl.AttachShader(prog, fs);
        if (attribs != null)
            foreach (var (index, attrib) in attribs)
                gl.BindAttribLocation(prog, index, attrib);
        gl.LinkProgram(prog);
        gl.GetProgram(prog, ProgramPropertyARB.LinkStatus, out var ok);
        if (ok == 0)
        {
            Console.WriteLine($"[GlBackend] link failed ({name}): {gl.GetProgramInfoLog(prog)}");
            gl.DeleteProgram(prog);
            prog = 0;
        }

        gl.DeleteShader(vs);
        gl.DeleteShader(fs);
        return prog;
    }

    private static string Ascii(string s)
    {
        var a = s.ToCharArray();
        for (var i = 0; i < a.Length; i++)
            if (a[i] > 0x7F)
                a[i] = ' ';
        return new string(a);
    }

    private static uint CompileStage(GL gl, ShaderType type, string src, string name)
    {
        var sh = gl.CreateShader(type);
        gl.ShaderSource(sh, Ascii(src));
        gl.CompileShader(sh);
        gl.GetShader(sh, ShaderParameterName.CompileStatus, out var ok);
        if (ok == 0)
        {
            Console.WriteLine($"[GlBackend] compile failed ({name} {type}) {gl.GetShaderInfoLog(sh)}");
            gl.DeleteShader(sh);
            return 0;
        }

        return sh;
    }
}
