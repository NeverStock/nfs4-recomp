// Spatial upscalers for exact-size, GL_LINEAR, GL_CLAMP_TO_EDGE textures.
// Use the same UV orientation on both passes. Only presentation flips Y.
// FP32 EASU and RCAS ported from the desktop GlFsr1.cs (ffx_fsr1.h v1.20210629).
constexpr char upscale_easu_fs[]=R"GLSL(#version 100
precision highp float;
uniform highp sampler2D uInput;
uniform vec2 uInputSize;
varying vec2 vUv;
/*
MIT License

Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

// GLES 2 has no texelFetch. Tap each input texel at its center and let
// the sampler extend edge texels over the filter footprint.
vec3 fetchRgb(vec2 center) {
    return texture2D(uInput, center / uInputSize).rgb;
}

float luma(vec3 rgb) {
    return dot(rgb, vec3(0.5, 1.0, 0.5));
}

// Estimate the gradient and how consistently both slopes point across
// the edge. Suppress the direction estimate for local extrema.
vec3 gradient(float center, vec2 before, vec2 after) {
    vec2 delta = after - before;
    vec2 slope = max(abs(after - center), abs(center - before));
    vec2 ratio = min(abs(delta) / max(slope, vec2(1e-6)), vec2(1.0));
    return vec3(delta, dot(ratio, ratio));
}

vec4 tap(vec3 rgb, vec2 offset, mat2 ellipse, float lobe) {
    vec2 v = ellipse * offset;
    float r2 = dot(v, v);
    float window = max(0.0, 1.0 - lobe * r2);
    float x = 1.0 - 0.4 * r2;
    float weight = window * window * (1.5625 * x * x - 0.5625);
    return vec4(rgb, 1.0) * weight;
}

void main() {
    vec2 samplePos = vUv * uInputSize - 0.5;
    vec2 base = floor(samplePos) + 0.5;
    vec2 uv = fract(samplePos);

    // The four central texels each contribute a cross-shaped gradient.
    //   b c
    // e f g h
    // i j k l
    //   n o
    vec3 b = fetchRgb(base + vec2( 0, -1));
    vec3 c = fetchRgb(base + vec2( 1, -1));
    vec3 e = fetchRgb(base + vec2(-1,  0));
    vec3 f = fetchRgb(base);
    vec3 g = fetchRgb(base + vec2( 1,  0));
    vec3 h = fetchRgb(base + vec2( 2,  0));
    vec3 i = fetchRgb(base + vec2(-1,  1));
    vec3 j = fetchRgb(base + vec2( 0,  1));
    vec3 k = fetchRgb(base + vec2( 1,  1));
    vec3 l = fetchRgb(base + vec2( 2,  1));
    vec3 n = fetchRgb(base + vec2( 0,  2));
    vec3 o = fetchRgb(base + vec2( 1,  2));

    vec3 df = gradient(luma(f), vec2(luma(e), luma(b)), vec2(luma(g), luma(j)));
    vec3 dg = gradient(luma(g), vec2(luma(f), luma(c)), vec2(luma(h), luma(k)));
    vec3 dj = gradient(luma(j), vec2(luma(i), luma(f)), vec2(luma(k), luma(n)));
    vec3 dk = gradient(luma(k), vec2(luma(j), luma(g)), vec2(luma(l), luma(o)));
    vec3 field = mix(mix(df, dg, uv.x), mix(dj, dk, uv.x), uv.y);
    float norm2 = dot(field.xy, field.xy);
    vec2 axis = norm2 < 1.0 / 32768.0 ? vec2(1, 0) : field.xy * inversesqrt(norm2);
    float strength = 0.25 * field.z * field.z;
    float stretch = 1.0 / max(abs(axis.x), abs(axis.y));
    vec2 scale = mix(vec2(1.0), vec2(stretch, 0.5), strength);
    mat2 ellipse = mat2(scale * vec2(axis.x, -axis.y), scale * axis.yx);
    float lobe = mix(0.50, 0.21, strength);

    vec4 sum = tap(f, -uv, ellipse, lobe);
    sum += tap(g, vec2( 1,  0) - uv, ellipse, lobe);
    sum += tap(j, vec2( 0,  1) - uv, ellipse, lobe);
    sum += tap(k, vec2( 1,  1) - uv, ellipse, lobe);
    sum += tap(b, vec2( 0, -1) - uv, ellipse, lobe);
    sum += tap(c, vec2( 1, -1) - uv, ellipse, lobe);
    sum += tap(e, vec2(-1,  0) - uv, ellipse, lobe);
    sum += tap(h, vec2( 2,  0) - uv, ellipse, lobe);
    sum += tap(i, vec2(-1,  1) - uv, ellipse, lobe);
    sum += tap(l, vec2( 2,  1) - uv, ellipse, lobe);
    sum += tap(n, vec2( 0,  2) - uv, ellipse, lobe);
    sum += tap(o, vec2( 1,  2) - uv, ellipse, lobe);

    // Limit ringing to the local range at the destination sample.
    vec3 low = min(min(f, g), min(j, k));
    vec3 high = max(max(f, g), max(j, k));
    gl_FragColor = vec4(clamp(sum.rgb / max(sum.a, 1e-6), low, high), 1.0);
}
)GLSL";

constexpr char upscale_rcas_fs[]=R"GLSL(#version 100
precision highp float;
uniform highp sampler2D uInput;
uniform vec2 uInputSize;
varying vec2 vUv;

void main() {
    vec2 stepUv = 1.0 / uInputSize;
    vec3 center = texture2D(uInput, vUv).rgb;
    vec3 left = texture2D(uInput, vUv - vec2(stepUv.x, 0.0)).rgb;
    vec3 right = texture2D(uInput, vUv + vec2(stepUv.x, 0.0)).rgb;
    vec3 down = texture2D(uInput, vUv - vec2(0.0, stepUv.y)).rgb;
    vec3 up = texture2D(uInput, vUv + vec2(0.0, stepUv.y)).rgb;

    // Limit sharpening by the smallest headroom across RGB. Guard
    // saturated and black neighborhoods and use one stop of attenuation.
    vec3 low = min(min(left, right), min(down, up));
    vec3 high = max(max(left, right), max(down, up));
    vec3 dark = min(low, center) / max(4.0 * high, vec3(1e-6));
    vec3 light = (1.0 - max(high, center)) / max(4.0 * (1.0 - low), vec3(1e-6));
    vec3 headroom = min(dark, light);
    float gain = 0.5 * min(0.1875, min(headroom.r, min(headroom.g, headroom.b)));
    vec3 detail = 4.0 * center - ((left + right) + (up + down));
    vec3 result = center + detail * (gain / (1.0 - 4.0 * gain));
    gl_FragColor = vec4(clamp(result, 0.0, 1.0), 1.0);
}
)GLSL";

constexpr char upscale_bicubic_fs[]=R"GLSL(#version 100
precision highp float;
uniform highp sampler2D uInput;
uniform vec2 uInputSize;
varying vec2 vUv;

void main() {
    vec2 p = vUv * uInputSize - 0.5;
    vec2 f = fract(p);
    vec2 base = floor(p) + 0.5;

    // The two middle Catmull-Rom coefficients are nonnegative. Combine
    // them with hardware linear sampling in each axis: 3 x 3 fetches.
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (0.5 * f - 0.5);
    vec2 w12 = 1.0 - w0 - w3;
    vec2 invSize = 1.0 / uInputSize;
    vec2 a = (base - 1.0) * invSize;
    vec2 b = (base + w2 / w12) * invSize;
    vec2 c = (base + 2.0) * invSize;

    vec3 top = texture2D(uInput, a).rgb * w0.x
             + texture2D(uInput, vec2(b.x, a.y)).rgb * w12.x
             + texture2D(uInput, vec2(c.x, a.y)).rgb * w3.x;
    vec3 mid = texture2D(uInput, vec2(a.x, b.y)).rgb * w0.x
             + texture2D(uInput, b).rgb * w12.x
             + texture2D(uInput, vec2(c.x, b.y)).rgb * w3.x;
    vec3 bot = texture2D(uInput, vec2(a.x, c.y)).rgb * w0.x
             + texture2D(uInput, vec2(b.x, c.y)).rgb * w12.x
             + texture2D(uInput, c).rgb * w3.x;
    gl_FragColor = vec4(clamp(top * w0.y + mid * w12.y + bot * w3.y, 0.0, 1.0), 1.0);
}
)GLSL";
