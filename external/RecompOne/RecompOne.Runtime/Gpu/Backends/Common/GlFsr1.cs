namespace RecompOne.Runtime.Hle;

// AMD FidelityFX Super Resolution 1, ffx_fsr1.h v1.20210629, FP32 EASU and RCAS.
// https://github.com/GPUOpen-Effects/FidelityFX-FSR/blob/master/ffx-fsr/ffx_fsr1.h
// Fetch the 12 RGB taps directly on GL 3.3, without requiring textureGather.
// Include the license in the shader text shipped in the application.
internal static class GlFsr1
{
    private const string Header = """
        #version 330 core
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
        uniform sampler2D uInput;
        layout(location = 0) out vec4 fragColor;

        vec3 fetchRgb(ivec2 p) {
            ivec2 last = textureSize(uInput, 0) - 1;
            return texelFetch(uInput, clamp(p, ivec2(0), last), 0).rgb;
        }
        """;

    internal const string Easu = Header + "\n" + """
        uniform vec2 uOutputSize;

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
            vec2 samplePos = gl_FragCoord.xy * (vec2(textureSize(uInput, 0)) / uOutputSize) - 0.5;
            ivec2 base = ivec2(floor(samplePos));
            vec2 uv = fract(samplePos);

            // The four central texels each contribute a cross-shaped gradient.
            //   b c
            // e f g h
            // i j k l
            //   n o
            vec3 b = fetchRgb(base + ivec2( 0, -1));
            vec3 c = fetchRgb(base + ivec2( 1, -1));
            vec3 e = fetchRgb(base + ivec2(-1,  0));
            vec3 f = fetchRgb(base);
            vec3 g = fetchRgb(base + ivec2( 1,  0));
            vec3 h = fetchRgb(base + ivec2( 2,  0));
            vec3 i = fetchRgb(base + ivec2(-1,  1));
            vec3 j = fetchRgb(base + ivec2( 0,  1));
            vec3 k = fetchRgb(base + ivec2( 1,  1));
            vec3 l = fetchRgb(base + ivec2( 2,  1));
            vec3 n = fetchRgb(base + ivec2( 0,  2));
            vec3 o = fetchRgb(base + ivec2( 1,  2));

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
            fragColor = vec4(clamp(sum.rgb / max(sum.a, 1e-6), low, high), 1.0);
        }
        """;

    internal const string Rcas = Header + "\n" + GlUpscaleShaders.Hud + "\n" + """
        in vec2 vUv;
        void main() {
            ivec2 p = ivec2(gl_FragCoord.xy);
            vec3 center = fetchRgb(p);
            vec3 left = fetchRgb(p - ivec2(1, 0));
            vec3 right = fetchRgb(p + ivec2(1, 0));
            vec3 down = fetchRgb(p - ivec2(0, 1));
            vec3 up = fetchRgb(p + ivec2(0, 1));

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
            fragColor = vec4(compositeHud(clamp(result, 0.0, 1.0), vUv), 1.0);
        }
        """;
}
