using System.Runtime.CompilerServices;
using Silk.NET.OpenGL;

namespace RecompOne.Runtime.Hle;

public sealed partial class GlCore
{
    private const uint MeshVertexSize = IndexedMesh.VertexStride;
    private sealed record MeshBuffers(uint Vertices, uint Indices);
    private sealed record AtlasTexture(uint Id);
    private readonly ConditionalWeakTable<IndexedMesh, MeshBuffers> _meshBuffers = new();
    private readonly ConditionalWeakTable<MeshAtlas, AtlasTexture> _meshTextures = new();
    private ConditionalWeakTable<IndexedMesh, MeshBuffers>.CreateValueCallback? _uploadMesh;
    private ConditionalWeakTable<MeshAtlas, AtlasTexture>.CreateValueCallback? _allocateAtlas;
    private readonly List<(WeakReference Owner, MeshBuffers Buffers)> _residentMeshes = [];
    private readonly List<(WeakReference Owner, AtlasTexture Texture)> _residentAtlases = [];
    private uint _meshProgram, _meshVao, _meshLights;
    private int _meshPalette, _meshLit;
    private int _meshBasis, _meshFit, _meshShift, _meshCutoff, _meshBlend;

    public bool SupportsIndexedScenes => _meshProgram != 0;

    private void InitIndexedScenes()
    {
        const string vertex = """
            INPUT vec4 aPos;
            INPUT vec2 aUv;
            INPUT vec4 aColor;
            INPUT vec4 aBounds;
            uniform mat4 uBasis;
            uniform vec2 uFit, uShift;
            uniform float uLit;
            VARYING vec2 vUv;
            VARYING vec4 vBounds;
            // The indexed pass keeps whole road polygons. Interpolate their
            // light in the same projected space as the surface coordinates.
            VARYING vec3 vColor;
            void main() {
                vec4 p = uBasis * aPos;
                p.xy = p.xy * uFit + p.w * uShift;
                gl_Position = p;
                // The fourth byte of the view's color stream carries the
                // current vertical offset of a scrolling track tile.
                vec2 shift = vec2(0.0, floor(aColor.a * 255.0 + 0.5) * uLit);
                vUv = aUv * 1024.0 + shift;
                vBounds = aBounds + vec4(0.5) + shift.xyxy;
                vColor = aColor.rgb * mix(1.0, 255.0 / 128.0, uLit);
            }
            """;
        const string fragment = """
            VARYING vec2 vUv;
            VARYING vec4 vBounds;
            VARYING vec3 vColor;
            uniform sampler2D uAtlas;
            uniform float uCutoff;
            uniform float uLit;
            uniform vec2 uPalette;
            uniform int uBlend;
            vec4 tap(vec2 uv, vec2 cell) {
                vec2 pos = clamp(uv, vBounds.xy, vBounds.zw) / 1024.0;
                return SAMPLE(uAtlas, mix(pos, (pos + cell) * 0.25, uLit));
            }
            vec4 sampleTile(float level, vec2 dx, vec2 dy) {
                vec2 cell = vec2(mod(level, 4.0), floor(level * 0.25));
                if (max(dot(dx, dx), dot(dy, dy)) <= 1.0) return tap(vUv, cell);
                dx *= 0.25 * min(1.0, 16.0 / max(length(dx), 1.0));
                dy *= 0.25 * min(1.0, 16.0 / max(length(dy), 1.0));
                return 0.25 * (tap(vUv - dx - dy, cell) + tap(vUv + dx - dy, cell)
                             + tap(vUv - dx + dy, cell) + tap(vUv + dx + dy, cell));
            }
            void main() {
                // Take derivatives before any depth-dependent branch. Sample
                // each palette separately, including at 4x4 atlas row breaks.
                vec2 dx = dFdx(vUv), dy = dFdy(vUv);
                float grade = clamp((1.0 / gl_FragCoord.w - uPalette.x) * uPalette.y, 0.0, 15.0);
                float lo = floor(grade);
                vec4 texel = sampleTile(lo, dx, dy);
                if (grade > lo)
                    texel = mix(texel, sampleTile(lo + 1.0, dx, dy), grade - lo);
                if (texel.a < uCutoff || texel.a <= 0.0) discard;
                // Zero texels carry zero RGB. Undo only their coverage, leaving
                // the material opacity to the blend unit exactly once.
                float opacity = uBlend == 0 ? 128.0 / 255.0 : (uBlend == 3 ? 64.0 / 255.0 : 1.0);
                texel.rgb *= opacity / texel.a;
                COLOR = vec4(texel.rgb * vColor, uBlend >= 0 ? texel.a : 0.0);
            }
            """;
        var vs = (_legacy ? "#version 120\n#define INPUT attribute\n#define VARYING varying\n"
                           : "#version 330\n#define INPUT in\n#define VARYING out\n") + vertex;
        var fs = (_legacy ? "#version 120\n#define VARYING varying\n#define SAMPLE texture2D\n#define COLOR gl_FragColor\n"
                           : "#version 330\n#define VARYING in\n#define SAMPLE texture\nout vec4 meshColor;\n#define COLOR meshColor\n") + fragment;
        _meshProgram = GlShaders.Build(_gl, vs, fs, "indexed scene", [(0, "aPos"), (1, "aUv"), (2, "aColor"), (3, "aBounds")]);
        if (_meshProgram == 0) return;

        _meshVao = _gl.GenVertexArray();
        _meshLights = _gl.GenBuffer();
        _meshLit = _gl.GetUniformLocation(_meshProgram, "uLit");
        _meshPalette = _gl.GetUniformLocation(_meshProgram, "uPalette");
        _meshBasis = _gl.GetUniformLocation(_meshProgram, "uBasis");
        _meshFit = _gl.GetUniformLocation(_meshProgram, "uFit");
        _meshShift = _gl.GetUniformLocation(_meshProgram, "uShift");
        _meshCutoff = _gl.GetUniformLocation(_meshProgram, "uCutoff");
        _meshBlend = _gl.GetUniformLocation(_meshProgram, "uBlend");
    }

    private unsafe MeshBuffers UploadMesh(IndexedMesh mesh)
    {
        var buffers = new MeshBuffers(_gl.GenBuffer(), _gl.GenBuffer());
        _gl.BindBuffer(BufferTargetARB.ArrayBuffer, buffers.Vertices);
        fixed (byte* vertices = mesh.Vertices)
            _gl.BufferData(BufferTargetARB.ArrayBuffer, (nuint)mesh.Vertices.Length, vertices, BufferUsageARB.StaticDraw);
        _gl.BindBuffer(BufferTargetARB.ElementArrayBuffer, buffers.Indices);
        fixed (ushort* indices = mesh.Indices)
            _gl.BufferData(BufferTargetARB.ElementArrayBuffer, (nuint)mesh.Indices.Length * sizeof(ushort),
                indices, BufferUsageARB.StaticDraw);
        _residentMeshes.Add((new WeakReference(mesh), buffers));
        return buffers;
    }

    private unsafe AtlasTexture AllocateAtlas(MeshAtlas atlas)
    {
        var texture = new AtlasTexture(_gl.GenTexture());
        _gl.BindTexture(TextureTarget.Texture2D, texture.Id);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        _gl.TexImage2D(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)atlas.Width, (uint)atlas.Height,
            0, PixelFormat.Rgba, PixelType.UnsignedByte, null);
        _residentAtlases.Add((new WeakReference(atlas), texture));
        return texture;
    }

    private unsafe void BindMeshAtlas(MeshAtlas atlas)
    {
        var texture = _meshTextures.GetValue(atlas, _allocateAtlas ??= AllocateAtlas);
        _gl.BindTexture(TextureTarget.Texture2D, texture.Id);
        if (!atlas.Pending) return;
        var uploads = atlas.TakeUploads();
        try
        {
            foreach (var region in uploads)
                _gl.TexSubImage2D(TextureTarget.Texture2D, 0, region.X, region.Y, (uint)region.Width,
                    (uint)region.Height, PixelFormat.Rgba, PixelType.UnsignedByte, (void*)region.DangerousGetHandle());
        }
        finally
        {
            foreach (var region in uploads) region.Dispose();
        }
    }

    private void CollectSceneResources()
    {
        _residentMeshes.RemoveAll(entry =>
        {
            if (entry.Owner.IsAlive) return false;
            _gl.DeleteBuffer(entry.Buffers.Vertices);
            _gl.DeleteBuffer(entry.Buffers.Indices);
            return true;
        });
        _residentAtlases.RemoveAll(entry =>
        {
            if (entry.Owner.IsAlive) return false;
            _gl.DeleteTexture(entry.Texture.Id);
            return true;
        });
    }

    public unsafe void DrawIndexedScene(IndexedScene scene)
    {
        if (!SupportsIndexedScenes || scene.Draws.Length == 0) return;
        Flush();
        var rt = Classify();
        if (rt == null) return;

        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, rt.Fbo);
        _gl.Viewport(0, 0, (uint)rt.TexW, (uint)rt.TexH);
        _gl.Disable(EnableCap.ScissorTest);
        if (scene.ClipToView)
        {
            int left = Math.Clamp(_env.ClipX0 - rt.X + rt.Margin, 0, rt.Wide1x);
            int right = Math.Clamp(_env.ClipX1 - rt.X + rt.Margin + 1, 0, rt.Wide1x);
            int top = Math.Clamp(_env.ClipY0 - rt.Y, 0, rt.H);
            int bottom = Math.Clamp(_env.ClipY1 - rt.Y + 1, 0, rt.H);
            if (_env.ClipX0 <= rt.X && _env.ClipX1 >= rt.X + rt.W - 1)
            {
                left = 0;
                right = rt.Wide1x;
            }
            if (right <= left || bottom <= top) return;
            int scale = GlVram.Scale;
            _gl.Enable(EnableCap.ScissorTest);
            _gl.Scissor(left * scale, top * scale, (uint)((right - left) * scale),
                (uint)((bottom - top) * scale));
        }
        // Clear only after installing the clip. In split screen the other
        // player's depth and vehicle stencil must survive this view.
        rt.PrepareDepth(_gl, _depthScene, beginView: true);
        _gl.Disable(EnableCap.StencilTest);
        _gl.Enable(EnableCap.DepthTest);
        _gl.DepthFunc(DepthFunction.Lequal);
        if (scene.ReverseWinding) _gl.FrontFace(FrontFaceDirection.CW);
        var jitter = _upscale?.Begin(scene, rt) ?? default;
        _gl.UseProgram(_meshProgram);
        _gl.Uniform2(_meshFit, 320f / rt.Wide1x, -240f / rt.H);
        _gl.Uniform2(_meshShift, (2f * (scene.OffsetX - rt.X + rt.Margin) + 320f) / rt.Wide1x - 1f + 2 * jitter.X / rt.TexW,
            (2f * (scene.OffsetY - rt.Y) + 240f) / rt.H - 1f + 2 * jitter.Y / rt.TexH);
        _gl.ActiveTexture(TextureUnit.Texture0);
        _gl.BindVertexArray(_meshVao);
        var lights = scene.VertexLights;
        _gl.Uniform1(_meshLit, lights.IsEmpty ? 0f : 1f);
        if (!lights.IsEmpty)
        {
            _gl.BindBuffer(BufferTargetARB.ArrayBuffer, _meshLights);
            fixed (uint* samples = lights)
                _gl.BufferData(BufferTargetARB.ArrayBuffer, (nuint)lights.Length * sizeof(uint), samples, BufferUsageARB.StreamDraw);
        }
        for (uint i = 0; i < 4; i++) _gl.EnableVertexAttribArray(i);
        MeshAtlas? atlas = null;
        IndexedMesh? mesh = null;
        uint vertexBuffer = 0;
        // Only reuse state within this view. Splits, replays and other passes
        // can change every GL binding. Keep the original translucent order.
        var draws = scene.Draws;
        for (int i = 0; i < draws.Length; ++i)
        {
            ref readonly var draw = ref draws[i];
            ref readonly var last = ref draws[i == 0 ? 0 : i - 1];
            if (!ReferenceEquals(atlas, draw.Atlas))
            {
                atlas = draw.Atlas;
                BindMeshAtlas(atlas);
            }
            if (!ReferenceEquals(mesh, draw.Mesh))
            {
                mesh = draw.Mesh;
                var buffers = _meshBuffers.GetValue(mesh, _uploadMesh ??= UploadMesh);
                vertexBuffer = buffers.Vertices;
                _gl.BindBuffer(BufferTargetARB.ArrayBuffer, buffers.Vertices);
                _gl.BindBuffer(BufferTargetARB.ElementArrayBuffer, buffers.Indices);
            }
            if (i == 0 || draw.TwoSided != last.TwoSided)
            {
                if (draw.TwoSided) _gl.Disable(EnableCap.CullFace);
                else _gl.Enable(EnableCap.CullFace);
            }
            if (i == 0 || draw.DepthWrite != last.DepthWrite)
                _gl.DepthMask(draw.DepthWrite);
            bool blendChanged = i == 0 || draw.Blend != last.Blend;
            if (blendChanged)
            {
                if (draw.Blend < 0) _gl.Disable(EnableCap.Blend);
                else
                {
                    _gl.Enable(EnableCap.Blend);
                    _gl.BlendEquation(draw.Blend == 2 ? BlendEquationModeEXT.FuncReverseSubtract : BlendEquationModeEXT.FuncAdd);
                    _gl.BlendFunc(BlendingFactor.SrcAlpha,
                        draw.Blend == 0 ? BlendingFactor.OneMinusSrcAlpha : BlendingFactor.One);
                }
                _gl.ColorMask(true, true, true, draw.Blend < 0);
                _gl.Uniform1(_meshBlend, draw.Blend);
            }
            if (blendChanged || draw.Cutout != last.Cutout)
                _gl.Uniform1(_meshCutoff, draw.Blend < 0 && draw.Cutout ? .5f : 0f);
            if (i == 0 || draw.PaletteNear != last.PaletteNear || draw.PaletteScale != last.PaletteScale)
                _gl.Uniform2(_meshPalette, draw.PaletteNear, draw.PaletteScale);
            if (i == 0 || draw.Projection != last.Projection)
            {
                var matrix = scene.Weight < 1f ? scene.Camera.Reproject(draw.Projection, scene.Delta) : draw.Projection;
                _gl.UniformMatrix4(_meshBasis, 1, false, &matrix.M11);
            }

            var offset = (nuint)draw.FirstVertex * MeshVertexSize;
            _gl.VertexAttribPointer(0, 4, VertexAttribPointerType.Float, false, MeshVertexSize, (void*)offset);
            _gl.VertexAttribPointer(1, 2, VertexAttribPointerType.Float, false, MeshVertexSize, (void*)(offset + 16));
            _gl.VertexAttribPointer(3, 4, VertexAttribPointerType.UnsignedShort, false, MeshVertexSize, (void*)(offset + 28));
            if (lights.IsEmpty)
                _gl.VertexAttribPointer(2, 4, VertexAttribPointerType.UnsignedByte, true, MeshVertexSize, (void*)(offset + 24));
            else
            {
                _gl.BindBuffer(BufferTargetARB.ArrayBuffer, _meshLights);
                _gl.VertexAttribPointer(2, 4, VertexAttribPointerType.UnsignedByte, true, 4, (void*)(draw.LightOffset * 4));
                _gl.BindBuffer(BufferTargetARB.ArrayBuffer, vertexBuffer);
            }
            _gl.DrawElements(PrimitiveType.Triangles, draw.Count, DrawElementsType.UnsignedShort,
                (void*)((nuint)draw.FirstIndex * sizeof(ushort)));
        }
        _gl.ColorMask(true, true, true, true);
        if (scene.ReverseWinding) _gl.FrontFace(FrontFaceDirection.Ccw);
        _gl.Disable(EnableCap.CullFace);
        _gl.Disable(EnableCap.Blend);
        _gl.Disable(EnableCap.ScissorTest);
        _gl.BlendEquation(BlendEquationModeEXT.FuncAdd);
        rt.Dirty = true;
        rt.LastDrawFrame = _frame;
    }
}
