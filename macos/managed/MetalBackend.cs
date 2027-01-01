using System.Numerics;

namespace RecompOne.Runtime.Hle;

// Keep the display target classifier, vertex preparation, material cache,
// visibility rules and interpolation identical on the two desktop renderers.
public sealed partial class GlCore
{
    private bool IsMetal => _vram is MetalVram;

    internal static unsafe GlCore CreateMetal()
    {
        if (sizeof(GlVertex) != 68 || sizeof(PrimUniforms) != 96 || sizeof(CarPass) != 36 ||
            sizeof(MeshUniforms) != 100 || IndexedMesh.VertexStride != 36)
            throw new InvalidOperationException("The RecompOne vertex layout differs from the Metal shaders.");
        var core = new GlCore(null!, new MetalVram());
        core._vram.Init();
        core._resolvedPages = Metal.metal_texture(MaterialSize, MaterialSize, MaterialLayers);
        core.Ready = true;
        return core;
    }

    private struct PrimUniforms
    {
        public Vector2 Bias, Scale;
        public Vector4 Inset, Replacement;
        public int AndX, AndY, OrX, OrY;
        public int ScaleFactor, Depth, Blend, Filter;
        public int SetMask, CheckMask, TrueColor;
        public float PreviousWeight;
    }

    private unsafe void DrawMetal(GlDisplayRt? rt, int left, int top, int right, int bottom)
    {
        if (right < left || bottom < top)
        {
            _carPasses.Clear();
            return;
        }
        if (_dissolve.Image is { } snapshot && !ReferenceEquals(snapshot, _uploadedSnapshot))
        {
            Metal.metal_delete(_snapshotTexture);
            _snapshotTexture = Metal.Upload(snapshot.Rgba, snapshot.Width, snapshot.Height);
            _uploadedSnapshot = snapshot;
        }
        var uniforms = new PrimUniforms
        {
            Bias = rt == null ? default : new(rt.Margin - rt.X, -rt.Y),
            Scale = new(2f / (rt?.Wide1x ?? VramShadow.Width), 2f / (rt?.H ?? VramShadow.Height)),
            Inset = _insetBounds, Replacement = new(_kRepX, _kRepY, _kRepW, _kRepH),
            AndX = _kTwAndX, AndY = _kTwAndY, OrX = _kTwOrX, OrY = _kTwOrY,
            ScaleFactor = GlVram.Scale, Depth = _kDepth ? 1 : 0, Blend = _kTransparent ? _kBlend : -1,
            Filter = _kPageFilter, SetMask = _kSetMask, CheckMask = _kCheckMask, TrueColor = rt != null ? 1 : 0,
            PreviousWeight = _dissolve.PreviousWeight
        };
        uint image = (uint)_kImage < _images.Count ? _images[_kImage] : 0;
        int owner = 0;
        if (_kDepth && _kOwner != 0 && !_ownerIds.TryGetValue(_kOwner, out owner) && _ownerIds.Count < 255)
            _ownerIds.Add(_kOwner, owner = _ownerIds.Count + 1);
        bool reset = _kDepth && rt!.StartMetalDepth(_depthScene);
        if (reset) rt!.SceneAaPending = true;
        if (_kHud && !_kDepth && rt is { MenuModelFrame: false })
        {
            int aa = BeginHdHud(rt);
            if (aa != 0) Metal.metal_scene_aa(rt.Tex, aa);
        }
        if (_carPasses.Count != 0) EndCarPass();
        fixed (CarPass* passes = System.Runtime.InteropServices.CollectionsMarshal.AsSpan(_carPasses))
        fixed (GlVertex* v = _verts)
        fixed (int* edges = _skyEdges)
            Metal.metal_prims(rt?.Tex ?? _vram.Texture, _vram.Texture, _resolvedPages, image, _kRepTex,
                _kRepClut, _snapshotTexture, v, _count, &uniforms, edges, _skyEdgeCount, left, top,
                right - left + 1, bottom - top + 1, uniforms.Depth, owner, _kSurfaceDecal ? 1 : 0,
                _kWheel ? 1 : 0, reset ? 1 : 0, passes, _carPasses.Count, _kOwner, _kHud ? 1 : 0);
        _carPasses.Clear();
    }

    private struct MeshUniforms
    {
        public Matrix4x4 Basis;
        public Vector2 Fit, Shift;
        public float Near, PaletteScale;
        public int Lit, Blend;
        public float Cutoff;
    }

    // Matches FxCamera. One placement per replayed view, including the
    // interpolation delta actually used for this pose, not just its tick.
    private struct FxCamera
    {
        public Matrix4x4 Axes;
        public Vector4 Projection;
        public int X, Y, Z, Generation;
        public uint View;
        public int Reverse;
    }

    private unsafe void DrawMetalScene(IndexedScene scene, GlDisplayRt rt)
    {
        int x = 0, y = 0, right = rt.Wide1x, bottom = rt.H;
        if (scene.ClipToView)
        {
            if (_env.ClipX0 > rt.X || _env.ClipX1 < rt.X + rt.W - 1)
            {
                x = Math.Max(0, _env.ClipX0 - rt.X + rt.Margin);
                right = Math.Min(right, _env.ClipX1 - rt.X + rt.Margin + 1);
            }
            y = Math.Max(0, _env.ClipY0 - rt.Y);
            bottom = Math.Min(bottom, _env.ClipY1 - rt.Y + 1);
        }
        if (right <= x || bottom <= y) return;
        rt.StartMetalDepth(_depthScene);
        rt.SceneAaPending = true;
        var lights = scene.VertexLights;
        MeshUniforms u = new()
        {
            Fit = new(320f / rt.Wide1x, -240f / rt.H),
            Shift = new((2f * (scene.OffsetX - rt.X + rt.Margin) + 320f) / rt.Wide1x - 1f,
                (2f * (scene.OffsetY - rt.Y) + 240f) / rt.H - 1f),
            Lit = lights.IsEmpty ? 0 : 1
        };
        var c = scene.Camera;
        int fx = Display.RaceActive ? Host.HostWindow.DisplayModes.MetalFX : 0;
        // Split views share a HUD but have independent camera transforms.
        if (scene.ClipToView || c.Generation == 0) fx = Math.Min(fx, 1);
        FxCamera camera = new()
        {
            Axes = scene.Weight < 1f ? c.Axes * scene.Delta : c.Axes,
            Projection = new(c.Lens.X * u.Fit.X, c.Lens.Y * u.Fit.Y,
                c.Lens.Z * u.Fit.X + u.Shift.X, c.Lens.W * u.Fit.Y + u.Shift.Y),
            X = c.X, Y = c.Y, Z = c.Z, Generation = c.Generation, View = scene.ViewId,
            Reverse = scene.ReverseWinding ? 1 : 0
        };
        fixed (uint* p = lights)
            Metal.metal_scene(rt.Tex, x, y, right - x, bottom - y, p, lights.Length,
                camera.Reverse, fx, fx >= 2 ? &camera : null);
        MeshAtlas? atlas = null;
        uint texture = 0;
        foreach (ref readonly var draw in scene.Draws)
        {
            if (atlas != draw.Atlas)
            {
                atlas = draw.Atlas;
                texture = _meshTextures.GetValue(atlas, _allocateAtlas ??= AllocateAtlas).Id;
                if (atlas.Pending)
                {
                    var uploads = atlas.TakeUploads();
                    try
                    {
                        foreach (var a in uploads)
                            Metal.metal_upload(texture, a.X, a.Y, a.Width, a.Height, (void*)a.DangerousGetHandle(), 4);
                    }
                    finally { foreach (var a in uploads) a.Dispose(); }
                }
            }
            var buffers = _meshBuffers.GetValue(draw.Mesh, _uploadMesh ??= UploadMesh);
            u.Basis = scene.Weight < 1f ? scene.Camera.Reproject(draw.Projection, scene.Delta) : draw.Projection;
            u.Near = draw.PaletteNear;
            u.PaletteScale = draw.PaletteScale;
            u.Blend = draw.Blend;
            u.Cutoff = draw.Blend < 0 && draw.Cutout ? .5f : 0;
            Metal.metal_mesh(texture, buffers.Vertices, buffers.Indices, draw.FirstVertex, draw.FirstIndex, draw.Count,
                draw.LightOffset, (draw.TwoSided ? 1 : 0) | (draw.DepthWrite ? 2 : 0), &u);
        }
        rt.Dirty = true;
        rt.LastDrawFrame = _frame;
    }
}
