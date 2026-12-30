namespace RecompOne.Runtime.Hle;

internal static class GlUpscaleShaders
{
    // The render texture's first row is the top of the display. All passes
    // (including D3D12) use the same origin. Only the final presenter flips.
    internal const string Prepare = """
        #version 330 core
        uniform sampler2D uWorld, uFinal, uDepth, uCars;
        uniform usampler2D uOwner;
        uniform vec2 uOrigin, uJitter;
        uniform mat4 uPrevious;
        uniform vec4 uProjection, uOldProjection;
        layout(location=0) out vec4 color;
        layout(location=1) out float depth;
        layout(location=2) out vec2 motion;
        layout(location=3) out vec4 overlay;
        vec3 sampleRGB(vec2 p) { return texture(uWorld,p).rgb; }
        """ + "\n" + GlShaders.RaceAA + "\n" + """
        void main() {
            vec2 size = vec2(textureSize(uDepth,0));
            ivec2 ip = ivec2(gl_FragCoord.xy);
            ivec2 src = ip + ivec2(uOrigin);
            vec3 world = texelFetch(uWorld,src,0).rgb;
            vec3 final = texelFetch(uFinal,src,0).rgb;
            // Already blended (including translucent overlays). Keep these
            // exact pixels out of temporal feedback, as on Metal.
            overlay = any(notEqual(final,world)) ? vec4(final,1.) : vec4(0.);
            vec3 rgb = resolveColor((gl_FragCoord.xy+uOrigin)*uPixel);
            color = vec4(pow(max(rgb,vec3(0.)),vec3(2.2)),1.);
            depth = texelFetch(uDepth,ip,0).r;
            vec2 p = gl_FragCoord.xy-uJitter;
            vec2 ray = (2.*p/size-1.-uProjection.zw)/uProjection.xy;
            // The hardware depth is 1-1/z. Homogeneous reprojection also
            // works for background pixels (w=0 removes camera translation).
            vec4 v = uPrevious*vec4(ray,1.,1.-depth);
            vec2 old = (v.xy/max(v.z,0.0001)*uOldProjection.xy+uOldProjection.zw+1.)*.5*size;
            uint id = texelFetch(uOwner,ip,0).r;
            if (id != 0u) {
                vec4 delta = texelFetch(uCars,ivec2(id,0),0);
                old = delta.x > 0. ? p*delta.xy+delta.zw : p;
            }
            motion = clamp(old-p,-size,size);
        }
        """;

    internal const string Temporal = """
        #version 330 core
        in vec2 vUv;
        uniform sampler2D uInput, uDepth, uMotion, uHistory;
        uniform vec2 uJitter;
        uniform int uReset;
        out vec4 result;
        void main() {
            vec2 pixel = 1./vec2(textureSize(uInput,0));
            vec2 uv = vUv+uJitter*pixel;
            vec3 cur = texture(uInput,uv).rgb;
            float z = 1.-texture(uDepth,uv).r;
            result = vec4(cur,z);
            if (uReset != 0) return;
            vec2 motion = texture(uMotion,uv).rg;
            vec2 old = vUv+motion*pixel;
            if (any(lessThan(old,vec2(0))) || any(greaterThan(old,vec2(1)))) return;
            vec4 history = texture(uHistory,old);
            if (abs(history.a-z) > max(0.000002,z*.12)) return;
            vec3 n = textureOffset(uInput,uv,ivec2(0,-1)).rgb;
            vec3 s = textureOffset(uInput,uv,ivec2(0,1)).rgb;
            vec3 e = textureOffset(uInput,uv,ivec2(1,0)).rgb;
            vec3 w = textureOffset(uInput,uv,ivec2(-1,0)).rgb;
            vec3 lo = min(cur,min(min(n,s),min(e,w)));
            vec3 hi = max(cur,max(max(n,s),max(e,w)));
            float weight = .85/(1.+.04*length(motion));
            result.rgb = mix(cur,clamp(history.rgb,lo,hi),weight);
        }
        """;

    internal const string Composite = """
        #version 330 core
        in vec2 vUv;
        uniform sampler2D uResult, uOverlay;
        out vec4 result;
        void main() {
            vec3 rgb = pow(clamp(texture(uResult,vUv).rgb,0.,1.),vec3(1./2.2));
            vec4 hud = texture(uOverlay,vUv);
            result = vec4(rgb*(1.-hud.a)+hud.rgb,1.);
        }
        """;
}
