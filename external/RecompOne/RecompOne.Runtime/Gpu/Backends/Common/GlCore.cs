using System.Runtime.InteropServices;
using Silk.NET.OpenGL;

namespace RecompOne.Runtime.Hle;

public sealed partial class GlCore : IGpuBackend
{
    [StructLayout(LayoutKind.Sequential)]
    private struct GlVertex
    {
        public float X, Y;
        public float R, G, B;
        public float Clut, Texpage;
        public float U, V;
        public float W;
        public System.Numerics.Vector4 UvBounds;
        public float InvDepth, ClipDistance;
        public float MaterialPage;
    }

    private const int MaxVerts = 0x40000;
    private int _vertexCursor, _firstVertex;

    // The car projector interleaves paint, glass and reflections. Keep the
    // exact draw boundaries but upload a contiguous block of vertices once.
    // Nine 32-bit fields, also consumed directly by the Metal encoder.
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct CarPass(int End, int Filter, int WheelFlag, int TransparentFlag,
        int Blend, int AndX, int AndY, int OrX, int OrY)
    {
        public bool Wheel => WheelFlag != 0;
        public bool Transparent => TransparentFlag != 0;
    }
    private readonly List<CarPass> _carPasses = new(256);

    private readonly GL _gl;
    private readonly IGlVram _vram;
    private readonly List<uint> _images = [];
    private readonly GlDisplayRt?[] _rts = new GlDisplayRt?[2];
    private long _rtStamp;
    private long _frame;
    private long _depthScene;
    private bool _kDepth;
    private bool _kHud;
    private GlUpscale? _upscale;
    private uint _kOwner;
    private readonly Dictionary<uint, int> _ownerIds = new();
    private bool _kSurfaceDecal, _kWheel;
    private int _uDepthEnabled, _uLayerSlack, _uTrueColor;
    public static volatile bool ModernInterface = true;
    public static volatile bool SmoothInterface = true;
    private static volatile bool _hdInterface = true;
    public static bool HdInterface
    {
        get => ModernInterface && _hdInterface;
        set => _hdInterface = value;
    }
    private const int FilterColor = 0, FilterCutout = 1, FilterUi = 2, FilterHighlight = 3, FilterHdUi = 4, FilterGlyph = 5, FilterOutline = 6, FilterArtwork = 7;
    private readonly Dictionary<GlyphAtlas, int> _fonts = new();
    private int _uPageFilter, _kPageFilter;
    
    public void AdvanceFrame()
    {
        BeginScene();
        _frame++;
        if (_frame % 120 == 0) CollectSceneResources();
        if (_frame % 120 == 0 && GpuHle.TraceResolvedMaterials) ReportResolvedMaterials();
    }


    internal void PrimeUpscaler(IndexedScene? scene) => _upscale?.Prime(scene);

    public void BeginScene()
    {
        Flush();
        _depthScene++;
        _ownerIds.Clear();
    }

    private uint _vao, _vbo, _presentVao, _presentVbo, _progPrim, _progPresent, _progPresent24;
    private uint _presentFbo, _presentTex;
    private int _presentW, _presentH;

    private uint _postProg, _postFbo, _postTex;
    private int _postW, _postH, _postVersion = -1;
    private int _uPostTexSize, _uPostOutputSize, _uPostTime, _uPostFrame;
    private int _postFrame, _postParamVersion = -1;
    private (string Name, float Value)[] _postParams = [];
    private int[] _postParamLoc = [];
    private readonly System.Diagnostics.Stopwatch _postClock = System.Diagnostics.Stopwatch.StartNew();

    private readonly GlVertex[] _verts = new GlVertex[MaxVerts];
    private int _count;
    private float _drawMinX, _drawMinY, _drawMaxX, _drawMaxY;
    private System.Numerics.Vector4 _uvBounds;
    private float _hudScaleX = 1f, _hudScaleY = 1f;
    private float _hudOffsetX;
    private SpriteDissolve _dissolve;
    private SpriteSnapshot? _uploadedSnapshot;
    private uint _snapshotTexture;
    private int _uPreviousWeight;
    private System.Numerics.Vector4 _insetBounds;
    private int _uInsetBounds;

    private HleDrawEnv _env;

    private GlDisplayRt? _kTarget;
    private bool _kSamplesVram;
    private int _kTexX0, _kTexY0, _kTexX1, _kTexY1;
    private bool _vramDirty;
    private int _vdX0, _vdY0, _vdX1, _vdY1;
    private bool _kTransparent;
    private int _kImage = -1;
    private bool _kQuantizedAlpha;
    private int _kBlend, _kSetMask, _kCheckMask;
    private int _kTwAndX, _kTwAndY, _kTwOrX, _kTwOrY;
    private int _kClipX0, _kClipY0, _kClipX1, _kClipY1;
    private uint _kRepTex, _kRepClut;
    private float _kRepX, _kRepY, _kRepW, _kRepH;
    private int _kRepClutCount;
    private int _uTexWindow, _uBlend, _uBlendOpaque, _uSetMask, _uCheckMask, _uPosBias, _uFbInv;
    private int _uRepRect, _uRepClutCount;
    private int _uPresentOrigin, _uPresentSize, _uPresentTexSize, _uPresent24Origin, _uPresent24Size;
    private int _uRaceAA, _uPixel;

    public bool Ready { get; private set; }

    private readonly bool _legacy;
    private int _uVramSize, _uDestSize, _uSemiTrans, _uBlendMode;

    public GlCore(GL gl, IGlVram vram, bool legacy = false)
    {
        _gl = gl;
        _vram = vram;
        _legacy = legacy;
    }

    public unsafe void InitGl()
    {
        _vram.Init();

        var primVs = _legacy ? GlShaders.PrimVs120 : GlShaders.PrimVs;
        var primFs = _legacy ? GlShaders.PrimFs120 : GlShaders.PrimFs;
        var fullVs = _legacy ? GlShaders.FullscreenVs120 : GlShaders.FullscreenVs;
        var presentFs = _legacy ? GlShaders.PresentFs120 : GlShaders.PresentFs;
        var present24Fs = _legacy ? GlShaders.Present24Fs120 : GlShaders.Present24Fs;

        _progPrim = GlShaders.BuildPrim(_gl, primVs, primFs, "prim");
        _progPresent = GlShaders.BuildFullscreen(_gl, fullVs, presentFs, "present");
        _progPresent24 = GlShaders.BuildFullscreen(_gl, fullVs, present24Fs, "present24");
        if (_progPrim == 0 || _progPresent == 0 || _progPresent24 == 0) return;

        _uVramSize = _gl.GetUniformLocation(_progPrim, "uVramSize");
        _uDestSize = _gl.GetUniformLocation(_progPrim, "uDestSize");
        _uSemiTrans = _gl.GetUniformLocation(_progPrim, "uSemiTrans");
        _uBlendMode = _gl.GetUniformLocation(_progPrim, "uBlendMode");

        _uTexWindow = _gl.GetUniformLocation(_progPrim, "uTexWindow");
        _uBlend = _gl.GetUniformLocation(_progPrim, "uBlend");
        _uBlendOpaque = _gl.GetUniformLocation(_progPrim, "uBlendOpaque");
        _uSetMask = _gl.GetUniformLocation(_progPrim, "uSetMask");
        _uCheckMask = _gl.GetUniformLocation(_progPrim, "uCheckMask");
        _uPosBias = _gl.GetUniformLocation(_progPrim, "uPosBias");
        _uDepthEnabled = _gl.GetUniformLocation(_progPrim, "uDepthEnabled");
        _uPageFilter = _gl.GetUniformLocation(_progPrim, "uPageFilter");
        _uLayerSlack = _gl.GetUniformLocation(_progPrim, "uLayerSlack");
        _uTrueColor = _gl.GetUniformLocation(_progPrim, "uTrueColor");
        _uFbInv = _gl.GetUniformLocation(_progPrim, "uFbInv");
        _uRepRect = _gl.GetUniformLocation(_progPrim, "uRepRect");
        _uRepClutCount = _gl.GetUniformLocation(_progPrim, "uRepClutCount");
        _uPreviousWeight = _gl.GetUniformLocation(_progPrim, "uPreviousWeight");
        _uInsetBounds = _gl.GetUniformLocation(_progPrim, "uInsetBounds");
        if (!_legacy) _uSkyEdges = _gl.GetUniformLocation(_progPrim, "uSkyEdges[0]");

        _gl.UseProgram(_progPrim);
        _gl.Uniform1(_gl.GetUniformLocation(_progPrim, "uVram"), 0);
        _gl.Uniform1(_gl.GetUniformLocation(_progPrim, "uDest"), 1);
        _gl.Uniform1(_gl.GetUniformLocation(_progPrim, "uExtTex"), 2);
        _gl.Uniform1(_gl.GetUniformLocation(_progPrim, "uRepTex"), 3);
        _gl.Uniform1(_gl.GetUniformLocation(_progPrim, "uRepClut"), 4);
        _gl.Uniform1(_gl.GetUniformLocation(_progPrim, "uPreviousImage"), 5);
        _gl.Uniform1(_gl.GetUniformLocation(_progPrim, "uResolvedPages"), 6);
        SetScaleUniform(_progPrim);
        if (_uVramSize >= 0) _gl.Uniform2(_uVramSize, (float)GlVram.Width, GlVram.Height);

        _uPresentOrigin = _gl.GetUniformLocation(_progPresent, "uOrigin");
        _uRaceAA = _gl.GetUniformLocation(_progPresent, "uRaceAA");
        _uPixel = _gl.GetUniformLocation(_progPresent, "uPixel");
        _uPresentSize = _gl.GetUniformLocation(_progPresent, "uSize");
        _uPresentTexSize = _gl.GetUniformLocation(_progPresent, "uTexSize");
        _gl.UseProgram(_progPresent);
        _gl.Uniform1(_gl.GetUniformLocation(_progPresent, "uVram"), 0);

        _uPresent24Origin = _gl.GetUniformLocation(_progPresent24, "uOrigin");
        _uPresent24Size = _gl.GetUniformLocation(_progPresent24, "uSize");
        _gl.UseProgram(_progPresent24);
        _gl.Uniform1(_gl.GetUniformLocation(_progPresent24, "uVram"), 0);
        SetScaleUniform(_progPresent24);
        var uVramSize24 = _gl.GetUniformLocation(_progPresent24, "uVramSize");
        if (uVramSize24 >= 0) _gl.Uniform2(uVramSize24, (float)GlVram.Width, GlVram.Height);

        _vao = _gl.GenVertexArray();
        _vbo = _gl.GenBuffer();
        _gl.BindVertexArray(_vao);
        _gl.BindBuffer(BufferTargetARB.ArrayBuffer, _vbo);
        _gl.BufferData(BufferTargetARB.ArrayBuffer, (nuint)(MaxVerts * sizeof(GlVertex)), null,
            BufferUsageARB.DynamicDraw);
        var stride = (uint)sizeof(GlVertex);
        _gl.EnableVertexAttribArray(0);
        _gl.VertexAttribPointer(0, 2, VertexAttribPointerType.Float, false, stride, (void*)0);
        _gl.EnableVertexAttribArray(1);
        _gl.VertexAttribPointer(1, 3, VertexAttribPointerType.Float, false, stride, (void*)8);
        _gl.EnableVertexAttribArray(2);
        _gl.VertexAttribPointer(2, 1, VertexAttribPointerType.Float, false, stride, (void*)20);
        _gl.EnableVertexAttribArray(3);
        _gl.VertexAttribPointer(3, 1, VertexAttribPointerType.Float, false, stride, (void*)24);
        _gl.EnableVertexAttribArray(4);
        _gl.VertexAttribPointer(4, 2, VertexAttribPointerType.Float, false, stride, (void*)28);
        _gl.EnableVertexAttribArray(5);
        _gl.VertexAttribPointer(5, 1, VertexAttribPointerType.Float, false, stride, (void*)36);
        _gl.EnableVertexAttribArray(6);
        _gl.VertexAttribPointer(6, 4, VertexAttribPointerType.Float, false, stride, (void*)40);
        _gl.EnableVertexAttribArray(7);
        _gl.VertexAttribPointer(7, 2, VertexAttribPointerType.Float, false, stride, (void*)56);
        if (!_legacy)
        {
            _gl.EnableVertexAttribArray(8);
            _gl.VertexAttribPointer(8, 1, VertexAttribPointerType.Float, false, stride, (void*)64);
        }

        // fullscreen quad for present, real vbo since gl_VertexID without arrays does not draw on mesa for some reason?? or i did it wrong?
        _presentVao = _gl.GenVertexArray();
        _presentVbo = _gl.GenBuffer();
        _gl.BindVertexArray(_presentVao);
        _gl.BindBuffer(BufferTargetARB.ArrayBuffer, _presentVbo);
        float[] quad = { -1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f };
        fixed (float* qp = quad)
        {
            _gl.BufferData(BufferTargetARB.ArrayBuffer, (nuint)(quad.Length * sizeof(float)), qp,
                BufferUsageARB.StaticDraw);
        }

        _gl.EnableVertexAttribArray(0);
        _gl.VertexAttribPointer(0, 2, VertexAttribPointerType.Float, false, 2 * sizeof(float), (void*)0);
        _gl.BindBuffer(BufferTargetARB.ArrayBuffer, 0);

        _presentTex = _gl.GenTexture();
        _gl.BindTexture(TextureTarget.Texture2D, _presentTex);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
        _presentFbo = _gl.GenFramebuffer();
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _presentFbo);
        _gl.FramebufferTexture2D(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0,
            TextureTarget.Texture2D, _presentTex, 0);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);

        _kClipX1 = 1023;
        _kClipY1 = 511;
        Ready = true;
        InitIndexedScenes();
        if (!_legacy && OperatingSystem.IsWindows()) _upscale = new(_gl, _presentVao, _progPresent);
    }

    public void SetDrawEnv(in HleDrawEnv env)
    {
        _env = env;
    }

    private const int FbSlackW = 64;
    private const int FbSlackH = 32;

    private int _clsClipX0 = int.MinValue, _clsClipY0, _clsClipX1, _clsClipY1;
    private long _clsVersion = -1;
    private GlDisplayRt? _clsResult;

    private void InvalidateClassify()
    {
        _clsClipX0 = int.MinValue;
    }

    private GlDisplayRt? Classify()
    {
        if (_clsClipX0 == _env.ClipX0 && _clsClipY0 == _env.ClipY0 && _clsClipX1 == _env.ClipX1 &&
            _clsClipY1 == _env.ClipY1 && _clsVersion == GpuHle.ViewVersion)
        {
            if (_clsResult != null) _clsResult.Stamp = ++_rtStamp;
        }
        else
        {
            _clsClipX0 = _env.ClipX0;
            _clsClipY0 = _env.ClipY0;
            _clsClipX1 = _env.ClipX1;
            _clsClipY1 = _env.ClipY1;
            _clsVersion = GpuHle.ViewVersion;
            _clsResult = ClassifySlow();
        }
        // A draw can introduce subpixel detail. DrawRect recognizes full clears.
        if (_clsResult != null) _clsResult.BitmapOnly = false;
        return _clsResult;
    }

    private GlDisplayRt? ClassifySlow()
    {
        int clipX = _env.ClipX0, clipY = _env.ClipY0;
        int clipW = _env.ClipX1 - _env.ClipX0 + 1, clipH = _env.ClipY1 - _env.ClipY0 + 1;
        if (clipW <= 0 || clipH <= 0) return null;

        long bestStamp = -1;
        int fbX = 0, fbY = 0, fbW = 0, fbH = 0;
        for (var i = 0; i < GpuHle.RectCount; i++)
        {
            var r = GpuHle.GetRect(i);
            if (!r.Valid || r.W <= 0 || r.H <= 0 || r.Stamp <= bestStamp) continue;

            var clipInside = clipX >= r.X && clipX + clipW <= r.X + r.W && clipY >= r.Y && clipY + clipH <= r.Y + r.H;
            var clipIsFb = clipX <= r.X && clipX + clipW >= r.X + r.W && clipY <= r.Y && clipY + clipH >= r.Y + r.H &&
                           clipW - r.W <= FbSlackW && clipH - r.H <= FbSlackH;
            if (clipInside)
            {
                bestStamp = r.Stamp;
                fbX = r.X;
                fbY = r.Y;
                fbW = r.W;
                fbH = r.H;
            }
            else if (clipIsFb)
            {
                bestStamp = r.Stamp;
                fbX = clipX;
                fbY = clipY;
                fbW = clipW;
                fbH = clipH;
            }
        }

        return bestStamp < 0 ? null : GetOrCreateRt(fbX, fbY, fbW, fbH);
    }

    private GlDisplayRt GetOrCreateRt(int fbX, int fbY, int fbW, int fbH)
    {
        var slot = -1;
        for (var i = 0; i < _rts.Length; i++)
            if (_rts[i] is { } rt && rt.X == fbX && rt.Y == fbY)
            {
                var sameW = rt.W == fbW;
                var fitsH = rt.H >= fbH && rt.H - fbH <= FbSlackH;
                if (sameW && fitsH && rt.Margin == GpuHle.WideMargin(rt.W))
                {
                    rt.Stamp = ++_rtStamp;
                    return rt;
                }

                slot = i;
                break;
            }

        if (slot < 0)
        {
            slot = 0;
            for (var i = 1; i < _rts.Length; i++)
            {
                if (_rts[i] == null)
                {
                    slot = i;
                    break;
                }

                if (_rts[slot] != null && _rts[i]!.Stamp < _rts[slot]!.Stamp) slot = i;
            }
        }

        if (_rts[slot] is { } old)
        {
            if (old.Dirty) Writeback(old);
            old.Destroy(_gl);
            InvalidateClassify();
        }

        var fresh = new GlDisplayRt
        {
            X = fbX, Y = fbY, W = fbW, H = fbH, Margin = GpuHle.WideMargin(fbW), Stamp = ++_rtStamp,
            LastDrawFrame = _frame
        };
        fresh.Create(_gl);
        _rts[slot] = fresh;
        SyncRtFromVram(fresh, fbX, fbY, fbW, fbH);
        return fresh;
    }

    private void Writeback(GlDisplayRt rt)
    {
        var s = GlVram.Scale;
        _gl.Disable(EnableCap.ScissorTest);
        _gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer, rt.Fbo);
        _gl.BindFramebuffer(FramebufferTarget.DrawFramebuffer, _vram.Fbo);
        _gl.BlitFramebuffer(rt.Margin * s, 0, (rt.Margin + rt.W) * s, rt.H * s,
            rt.X * s, rt.Y * s, (rt.X + rt.W) * s, (rt.Y + rt.H) * s,
            ClearBufferMask.ColorBufferBit, BlitFramebufferFilter.Nearest);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        rt.Dirty = false;
        InvalidateResolvedMaterials(rt.X, rt.Y, rt.W, rt.H);
        Assets.Textures.VramTracker.MarkGpuWrite(rt.X, rt.Y, rt.W, rt.H);
    }

    private void SyncRtFromVram(GlDisplayRt rt, int rx, int ry, int rw, int rh)
    {
        _upscale?.InvalidatePage(rt, rt.Covers(rx, ry, rx + rw - 1, ry + rh - 1));
        int x0 = Math.Max(rx, rt.X), y0 = Math.Max(ry, rt.Y);
        int x1 = Math.Min(rx + rw, rt.X + rt.W), y1 = Math.Min(ry + rh, rt.Y + rt.H);
        if (x0 >= x1 || y0 >= y1) return;
        var s = GlVram.Scale;
        _gl.Disable(EnableCap.ScissorTest);
        _gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer, _vram.Fbo);
        _gl.BindFramebuffer(FramebufferTarget.DrawFramebuffer, rt.Fbo);
        _gl.BlitFramebuffer(x0 * s, y0 * s, x1 * s, y1 * s,
            (x0 - rt.X + rt.Margin) * s, (y0 - rt.Y) * s, (x1 - rt.X + rt.Margin) * s, (y1 - rt.Y) * s,
            ClearBufferMask.ColorBufferBit, BlitFramebufferFilter.Nearest);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
    }

    private void WritebackDirtyIntersecting(int x, int y, int w, int h)
    {
        foreach (var rt in _rts)
            if (rt is { Dirty: true } && rt.Intersects(x, y, w, h))
                Writeback(rt);
    }

    private void SyncRtsFromVram(int x, int y, int w, int h, bool upload)
    {
        foreach (var rt in _rts)
        {
            if (rt == null || !rt.Intersects(x, y, w, h)) continue;
            // A loading image replaces the whole menu page, then updates
            // its caption and progress bar in small strips. A VRAM copy,
            // unlike those uploads, may carry high-resolution geometry.
            if (rt.Covers(x, y, x + w - 1, y + h - 1)) rt.SceneAaPending = false;
            rt.BitmapOnly = upload && (rt.BitmapOnly || rt.Covers(x, y, x + w - 1, y + h - 1));
            SyncRtFromVram(rt, x, y, w, h);
        }
    }

    private void CheckTextureFeedback(in PrimFlags f)
    {
        if (!f.Textured || f.UseImage) return;
        var px = (f.TPage & 0xF) * 64;
        var py = ((f.TPage >> 4) & 1) * 256;
        var depth = (f.TPage >> 7) & 3;
        var pw = depth == 0 ? 64 : depth == 1 ? 128 : 256;
        foreach (var rt in _rts)
            if (rt is { Dirty: true } && rt.Intersects(px, py, pw, 256))
            {
                Flush();
                Writeback(rt);
            }
    }

    private bool DesiredMatches(bool transparent, int blend, int image)
    {
        int twAndX = ~(_env.TwMaskX * 8) & 0xFF, twAndY = ~(_env.TwMaskY * 8) & 0xFF;
        int twOrX = (_env.TwOffX & _env.TwMaskX) * 8, twOrY = (_env.TwOffY & _env.TwMaskY) * 8;
        return _kRepTex == _pendingRepTex && _kRepClut == _pendingRepClut
                                          && (_pendingRepTex == 0 || (_kRepX == _pendingRepX && _kRepY == _pendingRepY
                                              && _kRepW == _pendingRepW && _kRepH == _pendingRepH))
                                          && _kTransparent == transparent && _kBlend == blend && _kImage == image
                                          && _kSetMask == (_env.SetMask ? 1 : 0) &&
                                          _kCheckMask == (_env.CheckMask ? 1 : 0)
                                          && _kTwAndX == twAndX && _kTwAndY == twAndY && _kTwOrX == twOrX &&
                                          _kTwOrY == twOrY
                                          && _kClipX0 == _env.ClipX0 && _kClipY0 == _env.ClipY0 &&
                                          _kClipX1 == _env.ClipX1 && _kClipY1 == _env.ClipY1;
    }

    private void Begin(in PrimFlags f, int vertsNeeded, bool useDepth = false, uint owner = 0, bool surfaceDecal = false,
        bool worldPolygon = false, bool screenTile = false, bool wheel = false)
    {
        var transparent = f.SemiTrans;
        var blend = f.BlendMode;
        var image = f.UseImage ? f.Image : -1;
        var target = Classify();
        if (target != null) target.MenuModelFrame = _env.MenuModelFrame;
        useDepth &= target != null;
        int filter = FilterColor;
        // Use coverage filtering on menu and HUD tiles by default. Keep point
        // sampling optional for aligned sprites, separate from showroom glints.
        if (Display.SeparateFrontEnd && f.Textured && !f.UseImage && f.Dissolve.Image == null &&
            (_env.FitHud || !Display.RaceActive))
        {
            // Dealer confirmations and help text use the same additive
            // blend as the car glints behind them. Classify explicit HD
            // interface tiles first, retaining the original material rules.
            bool hdTile = screenTile && SmoothInterface && HdInterface && (f.FontGlyph || f.Atlas != null);
            if (!hdTile && !Display.RaceActive && _env.MenuModelFrame && transparent && blend is 1 or 3)
                filter = FilterHighlight;
            else if (screenTile && !SmoothInterface)
                filter = FilterUi;
            else if (screenTile && HdInterface && _pendingRepTex == 0 && _pendingRepClut == 0 &&
                     (f.TPage & 0x180) < 0x100)
                filter = f.FontGlyph && (f.TPage & 0x180) == 0 ? FilterGlyph : FilterHdUi;
        }
        // Only a depth writer needs binary coverage. Preserve filtered
        // coverage on the keyed skyline where sky colour is already present.
        else if (worldPolygon && useDepth && Display.RaceActive && !_env.FitHud && !transparent) filter = FilterCutout;
        if (f.Atlas is { } font && (font.AlwaysVisible || filter == FilterGlyph || (filter == FilterHdUi && !f.FontGlyph)))
        {
            if (!_fonts.TryGetValue(font, out image))
            {
                image = RegisterImage(font.Rasterize(), font.Columns * font.CellSize, font.Rows * font.CellSize);
                _fonts.Add(font, image);
            }
            filter = f.FontGlyph ? FilterOutline : FilterArtwork;
        }
        if (!useDepth) owner = 0;
        float ratio = target != null ? Display.RaceAspect / GpuHle.BaseAspect : 1f;
        // Preserve vertical world FOV in portrait. The HUD always fits inside the visible canvas.
        float sx = _env.FitHud ? Math.Min(1f, 1f / ratio) : Math.Max(1f, 1f / ratio);
        float sy = _env.FitHud ? Math.Min(1f, ratio) : 1f;
        float offsetX = target != null && _env.FitHud && sx < 1f
            ? _env.HorizontalAnchor * (target.W * .5f * (1f - sx) + target.Margin) : 0f;
        if (_count > 0 && (sx != _hudScaleX || sy != _hudScaleY || offsetX != _hudOffsetX ||
            f.Dissolve != _dissolve || f.InsetBounds != _insetBounds)) Flush();
        _insetBounds = f.InsetBounds;
        _hudScaleX = sx;
        _hudScaleY = sy;
        _hudOffsetX = offsetX;
        _dissolve = f.Dissolve;
        if (_count > 0 && (_kHud != _env.FitHud || target != _kTarget || _kQuantizedAlpha || f.QuantizedAlpha ||
#if NFS4_SHARED_SAMPLING
            !CommandRules.Fits((uint)_count, (uint)vertsNeeded, MaxVerts) ||
            !CommandRules.SameScope(_kOwner, owner, _kDepth, useDepth, _kSurfaceDecal, surfaceDecal,
                CommandRules.SameClip(_kClipX0, _kClipY0, _kClipX1, _kClipY1,
                    _env.ClipX0, _env.ClipY0, _env.ClipX1, _env.ClipY1))))
#else
            _count + vertsNeeded > MaxVerts || useDepth != _kDepth || owner != _kOwner ||
            surfaceDecal != _kSurfaceDecal || _kClipX0 != _env.ClipX0 || _kClipY0 != _env.ClipY0 ||
            _kClipX1 != _env.ClipX1 || _kClipY1 != _env.ClipY1))
#endif
            Flush();
        if (_count > 0 && (filter != _kPageFilter || wheel != _kWheel || !DesiredMatches(transparent, blend, image)))
        {
            // Destination reads, clip changes and external textures require
            // their own bindings. Never combine across vehicles or views.
            if (!_legacy && owner != 0 && !surfaceDecal && _kImage < 0 && image < 0 &&
                _kRepTex == 0 && _kRepClut == 0 && _pendingRepTex == 0 && _pendingRepClut == 0 &&
                _kCheckMask == 0 && !_env.CheckMask && _kSetMask == (_env.SetMask ? 1 : 0))
                EndCarPass();
            else Flush();
        }
        _materialPage = ResolveMaterialPage(f);
        if (_materialPage >= 0 && (f.HorizonLeft | f.HorizonRight | f.DomeTop | f.DomeBottom) != 0 && _pendingRepClut == 0)
            _materialPage = ResolveSkyMaterial(f, _materialPage);
        if (_materialPage < 0) CheckTextureFeedback(f);
        if (_count == 0)
        {
            _drawMinX = _drawMinY = float.PositiveInfinity;
            _drawMaxX = _drawMaxY = float.NegativeInfinity;
        }

        if (target != null) ClearMargin(target);

        _kPageFilter = filter;
        _kDepth = useDepth;
        _kHud = _env.FitHud;
        _kOwner = owner;
        _kSurfaceDecal = surfaceDecal;
        _kWheel = wheel;
        _kTarget = target;
        _kImage = image;
        _kQuantizedAlpha = f.QuantizedAlpha;
        _kTransparent = transparent;
        _kBlend = blend;
        _kSetMask = _env.SetMask ? 1 : 0;
        _kCheckMask = _env.CheckMask ? 1 : 0;
        _kTwAndX = ~(_env.TwMaskX * 8) & 0xFF;
        _kTwAndY = ~(_env.TwMaskY * 8) & 0xFF;
        _kTwOrX = (_env.TwOffX & _env.TwMaskX) * 8;
        _kTwOrY = (_env.TwOffY & _env.TwMaskY) * 8;
        _kClipX0 = _env.ClipX0;
        _kClipY0 = _env.ClipY0;
        _kClipX1 = _env.ClipX1;
        _kClipY1 = _env.ClipY1;
        _kRepTex = _pendingRepTex;
        _kRepClut = _pendingRepClut;
        _kRepClutCount = _pendingRepClutCount;
        _kRepX = _pendingRepX;
        _kRepY = _pendingRepY;
        _kRepW = _pendingRepW;
        _kRepH = _pendingRepH;

        if (f.Textured && !f.UseImage && _pendingRepTex == 0 && _materialPage < 0)
        {
            var depth = (f.TPage >> 7) & 3;
            AddTexRect((f.TPage & 0xF) * 64, ((f.TPage >> 4) & 1) * 256,
                depth == 0 ? 64 : depth == 1 ? 128 : 256, 256);
            if (depth < 2)
                AddTexRect((f.Clut & 0x3F) * 16, (f.Clut >> 6) & 0x1FF, depth == 0 ? 16 : 256, 1);
        }
    }

    private void AddTexRect(int x, int y, int w, int h)
    {
        if (!_kSamplesVram)
        {
            _kSamplesVram = true;
            _kTexX0 = x;
            _kTexY0 = y;
            _kTexX1 = x + w;
            _kTexY1 = y + h;
            return;
        }

        if (x < _kTexX0) _kTexX0 = x;
        if (y < _kTexY0) _kTexY0 = y;
        if (x + w > _kTexX1) _kTexX1 = x + w;
        if (y + h > _kTexY1) _kTexY1 = y + h;
    }

    private bool SampledRegionIsDirty()
    {
        return _vramDirty && _kTexX0 < _vdX1 && _vdX0 < _kTexX1 && _kTexY0 < _vdY1 && _vdY0 < _kTexY1;
    }

    private uint _pendingRepTex, _pendingRepClut;
    private int _pendingRepClutCount = 16;
    private float _pendingRepX, _pendingRepY, _pendingRepW = 1, _pendingRepH = 1;

    private readonly Dictionary<Assets.ReplacementTexture, uint> _repTextures = [];
    private readonly Dictionary<Assets.ReplacementClut, uint> _repCluts = [];

    private void ResolveReplacement(in PrimFlags f, int uMin, int vMin, int uMax, int vMax)
    {
        _uvBounds = new(uMin, vMin, uMax, vMax);
        _pendingRepTex = 0;
        _pendingRepClut = 0;

        if (!f.Textured || f.UseImage) return;

        int twAndX = ~(_env.TwMaskX * 8) & 0xFF, twAndY = ~(_env.TwMaskY * 8) & 0xFF;
        int twOrX = (_env.TwOffX & _env.TwMaskX) * 8, twOrY = (_env.TwOffY & _env.TwMaskY) * 8;

        if (!Assets.Textures.TextureResolver.Resolve(f.TPage, f.Clut, uMin, vMin, uMax, vMax,
                twAndX, twAndY, twOrX, twOrY, out var res))
            return;

        if (res.Texture is { Mode: Assets.TextureMode.Rgba } tex)
        {
            _pendingRepTex = EnsureRepTexture(tex);
            _pendingRepX = res.Rect.U0;
            _pendingRepY = res.Rect.V0;
            _pendingRepW = res.Rect.W;
            _pendingRepH = res.Rect.H;
        }

        if (_pendingRepTex == 0 && res.Clut is { } clut && res.Rect.ClutCount > 0 && clut.Count == res.Rect.ClutCount)
        {
            _pendingRepClut = EnsureRepClut(clut);
            _pendingRepClutCount = clut.Count;
        }
    }

    private unsafe uint EnsureRepTexture(Assets.ReplacementTexture tex)
    {
        if (_repTextures.TryGetValue(tex, out var handle)) return handle;

        _gl.ActiveTexture(TextureUnit.Texture7);
        handle = _gl.GenTexture();
        _gl.BindTexture(TextureTarget.Texture2D, handle);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        _gl.TexImage2D<byte>(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)tex.Width, (uint)tex.Height, 0,
            PixelFormat.Rgba, PixelType.UnsignedByte, tex.Rgba);
        _gl.ActiveTexture(TextureUnit.Texture0);

        _repTextures[tex] = handle;
        return handle;
    }

    private unsafe uint EnsureRepClut(Assets.ReplacementClut clut)
    {
        if (_repCluts.TryGetValue(clut, out var handle)) return handle;

        _gl.ActiveTexture(TextureUnit.Texture7);
        handle = _gl.GenTexture();
        _gl.BindTexture(TextureTarget.Texture2D, handle);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Nearest);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Nearest);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        _gl.TexImage2D<byte>(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)clut.Count, 1, 0,
            PixelFormat.Rgba, PixelType.UnsignedByte, clut.Rgba);
        _gl.ActiveTexture(TextureUnit.Texture0);

        _repCluts[clut] = handle;
        return handle;
    }

    private bool DitherOf(in PrimFlags f)
    {
        return _env.Dither && (f.Gouraud || (f.Textured && !f.RawTexture));
    }

    private GlVertex V(in HleVertex v, in PrimFlags f, bool dither, float biasU = 0, float biasV = 0, float slopeOffset = 0f)
    {
        float x = v.X, y = v.Y;
        if (_kTarget is { } target)
        {
            x = FitCoordinate(x, target.X, target.W, _hudScaleX) + _hudOffsetX;
            y = FitCoordinate(y, target.Y, target.H, _hudScaleY);
        }
        var raw = f.Textured && f.RawTexture;
        float cr = raw ? 128f : v.R, cg = raw ? 128f : v.G, cb = raw ? 128f : v.B;
        var tpage = f.UseImage ? (f.QuantizedAlpha ? 0x4800 : 0x4000) : f.Textured ? f.TPage & 0x1FF : 0x8000;
        // Low bits are unused for untextured primitives. Keep smooth light
        // gradients out of the moving 4x4 dither pattern used by the game.
        if (tpage == 0x8000 && !_legacy && (f.LampView != 0 || f.LightKey != 0))
            tpage |= 1;
        if (dither && _pendingRepTex == 0) tpage |= 0x400;
        if (_pendingRepTex != 0) tpage |= 0x2000;
        else if (_pendingRepClut != 0) tpage |= 0x1000;
        _drawMinX = Math.Min(_drawMinX, x);
        _drawMaxX = Math.Max(_drawMaxX, x);
        _drawMinY = Math.Min(_drawMinY, y);
        _drawMaxY = Math.Max(_drawMaxY, y);

        float invDepth = !_kDepth ? 0f : v.Native ? 1f / v.Z : 1f / MathF.Max(1f, v.Depth * v.WorldDepthScale - v.WorldDepthBias);
        // Model the front of the emitting bulb only at the bright centre.
        // A tilted lamp housing can bisect a coplanar flare as the view
        // turns. Retain the regular depth test and the original rim depth.
        if (_kDepth && f.LampView != 0 && (v.R | v.G | v.B) != 0)
            invDepth = 1f / MathF.Max(1f, v.Depth - MathF.Min(.01f * v.Depth, 8f));
        return new GlVertex
        {
            X = x, Y = y, UvBounds = _uvBounds,
            R = cr, G = cg, B = cb,
            Clut = f.Clut & 0x7FFF,
            Texpage = tpage,
            U = v.U + biasU, V = v.V + biasV,
            MaterialPage = _materialPage, ClipDistance = v.ClipDistance,
            InvDepth = invDepth + MathF.Min(slopeOffset, invDepth * .02f),
            W = v.HasGteZ && v.Z > 0f ? v.Z : 1f
        };
    }

    private static float FitCoordinate(float p, int origin, int size, float scale)
    {
        float center = origin + size * 0.5f;
        return p * scale + center * (1f - scale);
    }

    private static bool DepthVertex(in HleVertex v) =>
        v.Native && !v.IgnoreDepth && v.HasGteZ && float.IsFinite(v.Z) && v.Z >= 1f;

    private static bool ValidWorldDepth(in HleVertex v) =>
        !v.Native && !v.IgnoreDepth && v.WorldDepthScale > 0f && float.IsFinite(v.Depth) && v.Depth * v.WorldDepthScale >= 1f;

    // At grazing angles a subpixel discrepancy between the collision surface
    // and rendered road produces a much larger difference in camera-space Z.
    // Inverse depth is affine on the projected triangle. Allow half a native
    // pixel of its gradient, independently of output resolution.
    private static float DecalSlopeOffset(in HleVertex a, in HleVertex b, in HleVertex c)
    {
        float x1 = b.X - a.X, y1 = b.Y - a.Y, x2 = c.X - a.X, y2 = c.Y - a.Y;
        float area = x1 * y2 - x2 * y1;
        if (MathF.Abs(area) < 1e-6f) return 0f;
        float za = 1f / (a.Depth * a.WorldDepthScale);
        float dz1 = 1f / (b.Depth * b.WorldDepthScale) - za;
        float dz2 = 1f / (c.Depth * c.WorldDepthScale) - za;
        float dx = (dz1 * y2 - dz2 * y1) / area;
        float dy = (x1 * dz2 - x2 * dz1) / area;
        return .5f * MathF.Max(MathF.Abs(dx), MathF.Abs(dy));
    }

    public void DrawTri(in HleVertex a, in HleVertex b, in HleVertex c, in PrimFlags f)
    {
        ResolveReplacement(f,
            (int)Math.Min(a.U, Math.Min(b.U, c.U)), (int)Math.Min(a.V, Math.Min(b.V, c.V)),
            (int)Math.Max(a.U, Math.Max(b.U, c.U)), (int)Math.Max(a.V, Math.Max(b.V, c.V)));
        if (a.Projection.Z <= 0f || a.Projection != b.Projection || a.Projection != c.Projection ||
            a.WorldDepthScale != b.WorldDepthScale || a.WorldDepthScale != c.WorldDepthScale)
        {
            DrawProjectedTri(a, b, c, f);
            return;
        }

        // Original and subdivided faces use different GTE units. Clip both
        // against the same plane in world units before perspective division.
        float near = 1f / a.WorldDepthScale;
        if (a.Camera.Z >= near && b.Camera.Z >= near && c.Camera.Z >= near)
        {
            DrawProjectedTri(Project(a), Project(b), Project(c), f);
            return;
        }
        Span<HleVertex> input = stackalloc HleVertex[] { a, b, c };
        Span<HleVertex> clipped = stackalloc HleVertex[4];
        int count = 0;
        var previous = c;
        foreach (var v in input)
        {
            bool inside = v.Camera.Z >= near;
            if (inside != (previous.Camera.Z >= near))
                clipped[count++] = Project(inside ? Intersect(v, previous, near) : Intersect(previous, v, near));
            if (inside) clipped[count++] = Project(v);
            previous = v;
        }
        for (int i = 2; i < count; ++i)
            DrawProjectedTri(clipped[0], clipped[i - 1], clipped[i], f);
    }

    private static HleVertex Project(HleVertex v)
    {
        v.Depth = v.Camera.Z;
        if (v.HasGteZ) v.Z = v.Depth;
        float factor = v.Projection.Z / v.Depth;
        v.X = v.Projection.X + v.Camera.X * factor;
        v.Y = v.Projection.Y + v.Camera.Y * factor;
        return v;
    }

    private static HleVertex Intersect(HleVertex inside, in HleVertex outside, float near)
    {
        float t = (near - inside.Camera.Z) / (outside.Camera.Z - inside.Camera.Z);
        inside.Camera = System.Numerics.Vector3.Lerp(inside.Camera, outside.Camera, t);
        inside.Camera.Z = near;
        inside.ClipDistance = float.Lerp(inside.ClipDistance, outside.ClipDistance, t);
        inside.WorldDepthBias = float.Lerp(inside.WorldDepthBias, outside.WorldDepthBias, t);
        inside.U = float.Lerp(inside.U, outside.U, t);
        inside.V = float.Lerp(inside.V, outside.V, t);
        inside.R = (byte)MathF.Round(float.Lerp(inside.R, outside.R, t));
        inside.G = (byte)MathF.Round(float.Lerp(inside.G, outside.G, t));
        inside.B = (byte)MathF.Round(float.Lerp(inside.B, outside.B, t));
        return inside;
    }

    private void DrawProjectedTri(in HleVertex a, in HleVertex b, in HleVertex c, in PrimFlags f)
    {
        var depth = NativeGeometry.Enabled && NativeGeometry.DepthBuffer &&
            DepthVertex(a) && DepthVertex(b) && DepthVertex(c);
        if (!depth && !_env.FitHud && !_env.MenuModelFrame && Display.RaceActive)
            depth = ValidWorldDepth(a) && ValidWorldDepth(b) && ValidWorldDepth(c);
        uint owner = a.DepthOwner == b.DepthOwner && a.DepthOwner == c.DepthOwner ? a.DepthOwner : 0;
        bool decal = depth && a.SurfaceDecal && b.SurfaceDecal && c.SurfaceDecal;
        float slopeOffset = decal ? DecalSlopeOffset(a, b, c) : 0f;
        var dith = DitherOf(f);
        float du = 0, dv = 0;
        bool screenTile = false;
        if (f.Textured && !f.UseImage && _pendingRepTex == 0 && (_env.FitHud || !Display.RaceActive) &&
            !a.HasGteZ && !b.HasGteZ && !c.HasGteZ)
        {
            // Menu tiles and HUD patches encode the far texel edge, including mirrored nine-slice corners.
            // Only apply the half-texel translation to separable, screen-aligned sprite mappings.
            var dx = a.X != b.X ? b : c;
            var dy = a.Y != b.Y ? b : c;
            if (dx.X != a.X && dy.Y != a.Y &&
                (a.X != b.X || a.U == b.U) && (a.X != c.X || a.U == c.U) && (b.X != c.X || b.U == c.U) &&
                (a.Y != b.Y || a.V == b.V) && (a.Y != c.Y || a.V == c.V) && (b.Y != c.Y || b.V == c.V) &&
                (a.X == b.X || a.X == c.X || b.X == c.X) && (a.Y == b.Y || a.Y == c.Y || b.Y == c.Y))
            {
                screenTile = true;
#if NFS4_SHARED_SAMPLING
                du = UiSampling.TileBias(dx.X - a.X, dx.U - a.U);
                dv = UiSampling.TileBias(dy.Y - a.Y, dy.V - a.V);
#else
                if (Math.Abs(dx.U - a.U) + 1 != Math.Abs(dx.X - a.X))
                    du = -.5f * Math.Sign((dx.U - a.U) * (dx.X - a.X));
                if (Math.Abs(dy.V - a.V) + 1 != Math.Abs(dy.Y - a.Y))
                    dv = -.5f * Math.Sign((dy.V - a.V) * (dy.Y - a.Y));
#endif
                if (du < 0) _uvBounds.Z--; else if (du > 0) _uvBounds.X++;
                if (dv < 0) _uvBounds.W--; else if (dv > 0) _uvBounds.Y++;
            }
        }
        // Match the one-based slot from NativePreview. A spinning wheel
        // must pass the actual body depth even when the stencil owner matches.
        Begin(f, 3, depth, owner, decal, worldPolygon: true, screenTile: screenTile,
            wheel: owner != 0 && a.ModelPart is >= 48 and <= 57);
        if (_kPageFilter == FilterArtwork)
        {
            // Preserve the quad's vertex shading, UV orientation and page.
            // Each triangle spans the full tile, even on a mirrored course.
            var cell = CellBounds(f);
            float left = MathF.Min(a.U, MathF.Min(b.U, c.U));
            float top = MathF.Min(a.V, MathF.Min(b.V, c.V));
            _verts[_count++] = TileVertex(a, f, cell, left, top);
            _verts[_count++] = TileVertex(b, f, cell, left, top);
            _verts[_count++] = TileVertex(c, f, cell, left, top);
            return;
        }
        _verts[_count++] = V(a, f, dith, du, dv, slopeOffset);
        _verts[_count++] = V(b, f, dith, du, dv, slopeOffset);
        _verts[_count++] = V(c, f, dith, du, dv, slopeOffset);
    }

    private static System.Numerics.Vector4 CellBounds(in PrimFlags f)
    {
        var atlas = f.Atlas!;
        float x = f.Cell % atlas.Columns, y = f.Cell / atlas.Columns;
        float pad = 2f / atlas.CellSize;
        return new((x + pad) / atlas.Columns, (y + pad) / atlas.Rows,
            (x + 1 - pad) / atlas.Columns, (y + 1 - pad) / atlas.Rows);
    }

    private GlVertex TileVertex(in HleVertex v, in PrimFlags f, System.Numerics.Vector4 bounds, float left, float top)
    {
        var result = V(v, f, false);
        result.U = v.U == left ? bounds.X : bounds.Z;
        result.V = v.V == top ? bounds.Y : bounds.W;
        return result;
    }

    public void DrawRect(in HleRect r, in PrimFlags f)
    {
        ResolveReplacement(f, r.U, r.V, r.U + Math.Max(0, r.W - 1), r.V + Math.Max(0, r.H - 1));
        Begin(f, 6, screenTile: true);
        // Boot clears the page with a solid rectangle, then uploads just
        // the LOADING strip. Like a full image upload, this leaves no
        // detail between logical pixels. The next draw resets the flag.
        if (!f.Textured && !f.SemiTrans && !f.UseImage && !_env.CheckMask && !_env.FitHud &&
            _kTarget is { Margin: 0, MenuModelFrame: false } page &&
            page.Covers(_env.ClipX0, _env.ClipY0, _env.ClipX1, _env.ClipY1) &&
            r.X == page.X && r.Y == page.Y && r.W == page.W && r.H == page.H)
            page.BitmapOnly = true;
        if (!_legacy && f.LightKey != 0 && !f.Textured && r.W == 1 && r.H == 1)
        {
            // Pad by half a pixel on each edge. The shader integrates the
            // original one-pixel square, preserving brightness as it moves.
            var star = new HleVertex { X = r.X + .5f, Y = r.Y + .5f, R = r.R, G = r.G, B = r.B };
            LightQuad(star, star, f, 1, 0, 0, 1, 2);
            return;
        }
        var a = new HleVertex { X = r.X, Y = r.Y, R = r.R, G = r.G, B = r.B, U = r.U, V = r.V };
        var b = new HleVertex { X = r.X + r.W, Y = r.Y, R = r.R, G = r.G, B = r.B, U = (short)(r.U + r.W), V = r.V };
        var c = new HleVertex { X = r.X, Y = r.Y + r.H, R = r.R, G = r.G, B = r.B, U = r.U, V = (short)(r.V + r.H) };
        var d = new HleVertex
            { X = r.X + r.W, Y = r.Y + r.H, R = r.R, G = r.G, B = r.B, U = (short)(r.U + r.W), V = (short)(r.V + r.H) };
        if (_kPageFilter is FilterOutline or FilterArtwork)
        {
            var cell = CellBounds(f);
            var window = r.AtlasWindow == default ? new System.Numerics.Vector4(0, 0, 1, 1) : r.AtlasWindow;
            a.U = c.U = float.Lerp(cell.X, cell.Z, window.X);
            b.U = d.U = float.Lerp(cell.X, cell.Z, window.Z);
            a.V = b.V = float.Lerp(cell.Y, cell.W, window.Y);
            c.V = d.V = float.Lerp(cell.Y, cell.W, window.W);
        }
        else if (!f.UseImage && _pendingRepTex == 0)
        {
            a.U -= .5f; b.U -= .5f; c.U -= .5f; d.U -= .5f;
            a.V -= .5f; b.V -= .5f; c.V -= .5f; d.V -= .5f;
        }
        _verts[_count++] = V(a, f, false);
        _verts[_count++] = V(b, f, false);
        _verts[_count++] = V(c, f, false);
        _verts[_count++] = V(b, f, false);
        _verts[_count++] = V(d, f, false);
        _verts[_count++] = V(c, f, false);
    }

    public void DrawLine(in HleVertex a, in HleVertex b, in PrimFlags f)
    {
        _pendingRepTex = 0;
        _pendingRepClut = 0;
        // A lamp's rays and its polygonal halo must see the same occluders.
        // HUD strokes and weather streaks have no world depth.
        bool depth = Display.RaceActive && !_env.FitHud && !_env.MenuModelFrame &&
            ValidWorldDepth(a) && ValidWorldDepth(b);
        Begin(f, 6, depth);
        var dith = _env.Dither;
        float x1 = a.X, y1 = a.Y;
        float x2 = b.X, y2 = b.Y;
        float dx = x2 - x1, dy = y2 - y1;

        if (!_legacy && (f.LampView != 0 || f.LightKey != 0) && dx * dx + dy * dy > .0001f)
        {
            // The old major-axis switch jumped by a pixel near 45 degrees.
            float inv = 1f / MathF.Sqrt(dx * dx + dy * dy);
            LightQuad(a, b, f, 0, 0, -dy * inv, dx * inv, 3);
            return;
        }

        if (dx == 0 && dy == 0)
        {
            LineVert(x1, y1, a, f, dith);
            LineVert(x1 + 1, y1, a, f, dith);
            LineVert(x1 + 1, y1 + 1, a, f, dith);
            LineVert(x1 + 1, y1 + 1, a, f, dith);
            LineVert(x1, y1 + 1, a, f, dith);
            LineVert(x1, y1, a, f, dith);
            return;
        }

        float xo, yo;
        if (Math.Abs(dx) > Math.Abs(dy))
        {
            xo = 0;
            yo = 1;
            if (dx > 0) x2++;
            else x1++;
        }
        else
        {
            xo = 1;
            yo = 0;
            if (dy > 0) y2++;
            else y1++;
        }

        LineVert(x1, y1, a, f, dith);
        LineVert(x2, y2, b, f, dith);
        LineVert(x2 + xo, y2 + yo, b, f, dith);
        LineVert(x2 + xo, y2 + yo, b, f, dith);
        LineVert(x1 + xo, y1 + yo, a, f, dith);
        LineVert(x1, y1, a, f, dith);
    }

    private void LightQuad(HleVertex a, HleVertex b, PrimFlags flags,
        float dx, float dy, float nx, float ny, int shape)
    {
        GlVertex Corner(HleVertex v, int x, int y)
        {
            v.X += x * dx + y * nx;
            v.Y += x * dy + y * ny;
            v.U = x;
            v.V = y;
            var result = V(v, flags, false);
            result.Texpage = 0x8000 | shape;
            return result;
        }
        var first = Corner(a, -1, -1);
        var second = Corner(b, 1, -1);
        var third = Corner(a, -1, 1);
        _verts[_count++] = first;
        _verts[_count++] = second;
        _verts[_count++] = third;
        _verts[_count++] = second;
        _verts[_count++] = Corner(b, 1, 1);
        _verts[_count++] = third;
    }

    private void LineVert(float x, float y, in HleVertex src, in PrimFlags f, bool dither)
    {
        var v = src;
        v.X = x;
        v.Y = y;
        _verts[_count++] = V(v, f, dither);
    }

    public void FillRect(int x, int y, int w, int h, ushort color15)
    {
        Flush();
        _vram.Fill(x, y, w, h, color15);
        InvalidateResolvedMaterials(x, y, w, h);
        foreach (var rt in _rts)
        {
            if (rt == null || !rt.Intersects(x, y, w, h)) continue;
            if (rt.Covers(x, y, x + w - 1, y + h - 1))
            {
                _upscale?.InvalidatePage(rt, full: true);
                FillRtFull(rt, color15);
                rt.MenuModelFrame = false;
                rt.BitmapOnly = true;
                rt.Dirty = false;
                rt.LastDrawFrame = _frame;
            }
            else
            {
                SyncRtFromVram(rt, x, y, w, h);
            }
        }
    }
    
    //the display margings dont work well on 16 9 this fix it and the command in the gpu
    public void FillDisplayMargins(int x, int y, int w, int h, ushort color15)
    {
        if (GpuHle.WideAspect <= 0f) return;
        var rt = Classify();
        if (rt == null || rt.Margin <= 0 || x > rt.X || y > rt.Y ||
            x + w < rt.X + rt.W || y + h < rt.Y + rt.H) return;
        
        Flush();
        var left = (uint)(rt.Margin * GlVram.Scale);
        var right = (uint)((rt.Margin + rt.W) * GlVram.Scale);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, rt.Fbo);
        _gl.Enable(EnableCap.ScissorTest);
        _gl.ClearColor((color15 & 0x1F) / 31f, ((color15 >> 5) & 0x1F) / 31f,
            ((color15 >> 10) & 0x1F) / 31f, 1f);
        _gl.Scissor(0, 0, left, (uint)rt.TexH);
        _gl.Clear(ClearBufferMask.ColorBufferBit);
        _gl.Scissor((int)right, 0, (uint)rt.TexW - right, (uint)rt.TexH);
        _gl.Clear(ClearBufferMask.ColorBufferBit);
        _gl.Disable(EnableCap.ScissorTest);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        rt.LastMarginFrame = _frame;
    }
    
    private void ClearMargin(GlDisplayRt rt)
    {
        if (rt.Margin <= 0 || rt.LastMarginFrame == _frame) return;
        rt.LastMarginFrame = _frame;

        var s = GlVram.Scale;
        var left = rt.Margin * s;
        var right = (rt.Margin + rt.W) * s;

        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, rt.Fbo);
        _gl.ClearColor(0f, 0f, 0f, 0f);
        _gl.Enable(EnableCap.ScissorTest);
        _gl.Scissor(0, 0, (uint)left, (uint)rt.TexH);
        _gl.Clear(ClearBufferMask.ColorBufferBit);
        _gl.Scissor(right, 0, (uint)(rt.TexW - right), (uint)rt.TexH);
        _gl.Clear(ClearBufferMask.ColorBufferBit);
        _gl.Disable(EnableCap.ScissorTest);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
    }

    private void FillRtFull(GlDisplayRt rt, ushort color15)
    {
        rt.SceneAaPending = false;
        rt.InvalidateDepth();
        float r = (color15 & 0x1F) / 31f, g = ((color15 >> 5) & 0x1F) / 31f, b = ((color15 >> 10) & 0x1F) / 31f;
        var a = (color15 & 0x8000) != 0 ? 1f : 0f;
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, rt.Fbo);
        _gl.Disable(EnableCap.ScissorTest);
        _gl.ClearColor(r, g, b, a);
        _gl.Clear(ClearBufferMask.ColorBufferBit);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
    }

    public void CopyVram(int sx, int sy, int dx, int dy, int w, int h)
    {
        Flush();
        WritebackDirtyIntersecting(sx, sy, w, h);
        _vram.CopyRect(sx, sy, dx, dy, w, h);
        InvalidateResolvedMaterials(dx, dy, w, h);
        SyncRtsFromVram(dx, dy, w, h, upload: false);
    }

    public void WriteVram(int x, int y, int w, int h, ReadOnlySpan<ushort> px)
    {
        Flush();
        _vram.WriteRect(x, y, w, h, px);
        InvalidateResolvedMaterials(x, y, w, h);
        SyncRtsFromVram(x, y, w, h, upload: true);
    }

    // The Metal adaptation reuses this class without an OpenGL context.
    internal bool CanSubmitProbePass => _gl != null;
    internal bool HasVisibilityTransfer => _vram is IVisibilityTransfer { SupportsVisibility: true };

    internal IVisibilityTransfer? ReadVisibility(int x, int y, int w, int h, Span<ushort> pixels)
    {
        Flush();
        if (_vram is IVisibilityTransfer { SupportsVisibility: true } transfer && w == 5 && h == 5)
        {
            // A sample straddling a wrapped edge can touch either target.
            if (x + w > VramShadow.Width || y + h > VramShadow.Height)
                WritebackDirtyIntersecting(0, 0, VramShadow.Width, VramShadow.Height);
            else WritebackDirtyIntersecting(x, y, w, h);
            transfer.SubmitVisibility(x, y);
            return transfer;
        }
        ReadVram(x, y, w, h, pixels);
        return null;
    }

    internal void SubmitProbePass()
    {
        Flush();
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        _gl.Flush();
    }

    public void ReadVram(int x, int y, int w, int h, Span<ushort> px)
    {
        Flush();
        WritebackDirtyIntersecting(x, y, w, h);
        _vram.ReadRect(x, y, w, h, px);
    }

    public int RegisterImage(ReadOnlySpan<byte> rgba, int width, int height)
    {
        _gl.ActiveTexture(TextureUnit.Texture7);
        var t = _gl.GenTexture();
        _gl.BindTexture(TextureTarget.Texture2D, t);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        _gl.TexImage2D(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)width, (uint)height, 0,
            PixelFormat.Rgba, PixelType.UnsignedByte, rgba);
        _gl.ActiveTexture(TextureUnit.Texture0);

        _images.Add(t);
        return _images.Count - 1;
    }

    private void EndCarPass()
    {
        // Resolving a material may call Flush before the new face is appended.
        if (_carPasses.Count == 0 || _carPasses[^1].End != _count)
            _carPasses.Add(new(_count, _kPageFilter, _kWheel ? 1 : 0, _kTransparent ? 1 : 0, _kBlend,
                _kTwAndX, _kTwAndY, _kTwOrX, _kTwOrY));
    }

    private uint _sceneAaSource;
    private int _sceneAaWidth, _sceneAaHeight;

    private static int DisplayAA(GlDisplayRt? rt) =>
        rt is { SceneAaPending: false } && SmoothInterface && HdInterface
            ? 0 : Host.HostWindow.GraphicsOptions.RaceAA;

    private static int BeginHdHud(GlDisplayRt rt)
    {
        if (!rt.SceneAaPending || !SmoothInterface || !HdInterface || !Display.RaceActive) return 0;
        rt.SceneAaPending = false;
        return Host.HostWindow.GraphicsOptions.RaceAA;
    }

    // Reuse the display shader with the whole camera as input. Copy only
    // color on the GPU and retain the guest mask, depth and stencil in place.
    private unsafe void ResolveSceneAA(GlDisplayRt rt, int aa)
    {
        _gl.ActiveTexture(TextureUnit.Texture0);
        if (_sceneAaSource == 0) _sceneAaSource = _gl.GenTexture();
        _gl.BindTexture(TextureTarget.Texture2D, _sceneAaSource);
        if (_sceneAaWidth != rt.TexW || _sceneAaHeight != rt.TexH)
        {
            (_sceneAaWidth, _sceneAaHeight) = (rt.TexW, rt.TexH);
            _gl.TexImage2D(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)rt.TexW, (uint)rt.TexH,
                0, PixelFormat.Rgba, PixelType.UnsignedByte, null);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        }
        _gl.CopyTexSubImage2D(TextureTarget.Texture2D, 0, 0, 0, 0, 0, (uint)rt.TexW, (uint)rt.TexH);
        _gl.Disable(EnableCap.Blend);
        _gl.Disable(EnableCap.DepthTest);
        _gl.Disable(EnableCap.StencilTest);
        _gl.Disable(EnableCap.CullFace);
        _gl.Disable(EnableCap.ScissorTest);
        _gl.ColorMask(true, true, true, false);
        _gl.UseProgram(_progPresent);
        _gl.BindVertexArray(_presentVao);
        _gl.Uniform1(_uRaceAA, aa);
        _gl.Uniform2(_uPixel, 1f / rt.TexW, 1f / rt.TexH);
        _gl.Uniform2(_uPresentOrigin, 0f, 0f);
        _gl.Uniform2(_uPresentSize, (float)rt.TexW, rt.TexH);
        _gl.Uniform2(_uPresentTexSize, (float)rt.TexW, rt.TexH);
        _gl.DrawArrays(PrimitiveType.TriangleStrip, 0, 4);
        _gl.ColorMask(true, true, true, true);
    }

    public void Flush()
    {
        if (_count == 0) return;

        var rt = _kTarget;
        uint destTex;
        if (rt == null)
        {
            _vram.BindDraw();
            destTex = _vram.Texture;
        }
        else
        {
            _gl.BindFramebuffer(FramebufferTarget.Framebuffer, rt.Fbo);
            _gl.Viewport(0, 0, (uint)rt.TexW, (uint)rt.TexH);
            if (_kHud && !_kDepth && !rt.MenuModelFrame)
            {
                int aa = BeginHdHud(rt);
                if (aa != 0) ResolveSceneAA(rt, aa);
                _upscale?.BeforeHud(rt);
            }
            destTex = rt.Tex;
        }

        var destW = rt == null ? GlVram.Width : rt.TexW;
        var destH = rt == null ? GlVram.Height : rt.TexH;

        GpuGlAccess.Gl = _gl;
        GpuGlAccess.TargetFbo = rt == null ? _vram.Fbo : rt.Fbo;
        GpuGlAccess.TargetWidth = destW;
        GpuGlAccess.TargetHeight = destH;
        GpuGlAccess.TargetOriginX = rt == null ? 0 : rt.X;
        GpuGlAccess.TargetOriginY = rt == null ? 0 : rt.Y;
        GpuGlAccess.TargetMargin = rt == null ? 0 : rt.Margin;

        if (_kDepth && rt != null)
        {
            rt.PrepareDepth(_gl, _depthScene);
            _gl.Enable(EnableCap.DepthTest);
            _gl.Enable(EnableCap.StencilTest);
            _gl.DepthFunc(DepthFunction.Lequal);
            _gl.DepthMask(!_kTransparent);
            _gl.StencilMask(0xff);
            _gl.StencilFunc(_kSurfaceDecal ? StencilFunction.Equal : StencilFunction.Always, 0, 0xff);
            _gl.StencilOp(StencilOp.Keep, StencilOp.Keep, _kTransparent ? StencilOp.Keep : StencilOp.Replace);
        }
        else
        {
            _gl.Disable(EnableCap.DepthTest);
            _gl.Disable(EnableCap.StencilTest);
            _gl.DepthMask(false);
        }
        _gl.Disable(EnableCap.CullFace);
        _gl.Enable(EnableCap.ScissorTest);
        var s = GlVram.Scale;

        int clipX0, clipY0, clipX1, clipY1;
        if (rt == null)
        {
            clipX0 = _kClipX0;
            clipY0 = _kClipY0;
            clipX1 = _kClipX1;
            clipY1 = _kClipY1;
        }
        else
        {
            clipX0 = (int)MathF.Floor(FitCoordinate(_kClipX0 - rt.X, 0, rt.W, _hudScaleX) + _hudOffsetX) + rt.Margin;
            clipY0 = (int)MathF.Floor(FitCoordinate(_kClipY0 - rt.Y, 0, rt.H, _hudScaleY));
            clipX1 = (int)MathF.Ceiling(FitCoordinate(_kClipX1 + 1 - rt.X, 0, rt.W, _hudScaleX) + _hudOffsetX) - 1 + rt.Margin;
            clipY1 = (int)MathF.Ceiling(FitCoordinate(_kClipY1 + 1 - rt.Y, 0, rt.H, _hudScaleY)) - 1;
            if (rt.Margin > 0 && _kClipX0 <= rt.X && _kClipX1 >= rt.X + rt.W - 1)
            {
                clipX0 = 0;
                clipX1 = rt.Wide1x - 1;
            }
        }

        clipX0 = Math.Max(0, clipX0);
        clipY0 = Math.Max(0, clipY0);
        clipX1 = Math.Min(destW / s - 1, clipX1);
        clipY1 = Math.Min(destH / s - 1, clipY1);
        var bx0 = (int)Math.Floor(_drawMinX) + (rt == null ? 0 : rt.Margin - rt.X);
        var by0 = (int)Math.Floor(_drawMinY) - (rt == null ? 0 : rt.Y);
        var bx1 = (int)Math.Ceiling(_drawMaxX) + (rt == null ? 0 : rt.Margin - rt.X);
        var by1 = (int)Math.Ceiling(_drawMaxY) - (rt == null ? 0 : rt.Y);

        int rx0 = Math.Max(clipX0, bx0), ry0 = Math.Max(clipY0, by0);
        int rx1 = Math.Min(clipX1, bx1), ry1 = Math.Min(clipY1, by1);

        _gl.Scissor(clipX0 * s, clipY0 * s,
            (uint)Math.Max(0, (clipX1 - clipX0 + 1) * s), (uint)Math.Max(0, (clipY1 - clipY0 + 1) * s));

        var readX = Math.Max(0, rx0 * s);
        var readY = Math.Max(0, ry0 * s);
        var readW = Math.Max(0, (rx1 - rx0 + 1) * s);
        var readH = Math.Max(0, (ry1 - ry0 + 1) * s);
        var needDest = _legacy || _kCheckMask != 0 || _kQuantizedAlpha;
        if (needDest)
        {
            destTex = _vram.BeginDestRead(destTex, destW, destH, readX, readY, readW, readH);
            RebindTarget(rt);
            _vramDirty = false;
        }
        else if (rt == null && _kSamplesVram && SampledRegionIsDirty())
        {
            _vram.SampleBarrier();
            _vramDirty = false;
        }

        _gl.UseProgram(_progPrim);
        _gl.Uniform1(_uPreviousWeight, _dissolve.PreviousWeight);
        _gl.Uniform4(_uInsetBounds, _insetBounds.X, _insetBounds.Y, _insetBounds.Z, _insetBounds.W);
        if (_skyEdgeCount != 0) UploadSkyEdges();
        if (_dissolve.Image is { } snapshot)
        {
            _gl.ActiveTexture(TextureUnit.Texture5);
            if (_snapshotTexture == 0)
            {
                _snapshotTexture = _gl.GenTexture();
                _gl.BindTexture(TextureTarget.Texture2D, _snapshotTexture);
                _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
                _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
                _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
                _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
            }
            _gl.BindTexture(TextureTarget.Texture2D, _snapshotTexture);
            if (!ReferenceEquals(_uploadedSnapshot, snapshot))
            {
                _gl.TexImage2D<byte>(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)snapshot.Width,
                    (uint)snapshot.Height, 0, PixelFormat.Rgba, PixelType.UnsignedByte, snapshot.Rgba);
                _uploadedSnapshot = snapshot;
            }
        }
        _gl.Uniform1(_uDepthEnabled, _kDepth ? 1 : 0);
        _gl.Uniform1(_uTrueColor, rt != null ? 1 : 0);
        _gl.Uniform1(_uPageFilter, _kPageFilter);
        _gl.BindVertexArray(_vao);
        _gl.ActiveTexture(TextureUnit.Texture0);
        _gl.BindTexture(TextureTarget.Texture2D, _vram.Texture);
        if (_resolvedPages != 0)
        {
            _gl.ActiveTexture(TextureUnit.Texture6);
            _gl.BindTexture(TextureTarget.Texture2DArray, _resolvedPages);
        }
        _gl.ActiveTexture(TextureUnit.Texture1);
        _gl.BindTexture(TextureTarget.Texture2D, destTex);
        if (_kImage >= 0 && _kImage < _images.Count)
        {
            _gl.ActiveTexture(TextureUnit.Texture2);
            _gl.BindTexture(TextureTarget.Texture2D, _images[_kImage]);
        }

        if (_kRepTex != 0)
        {
            _gl.ActiveTexture(TextureUnit.Texture3);
            _gl.BindTexture(TextureTarget.Texture2D, _kRepTex);
            _gl.Uniform4(_uRepRect, _kRepX, _kRepY, _kRepW, _kRepH);
        }

        if (_kRepClut != 0)
        {
            _gl.ActiveTexture(TextureUnit.Texture4);
            _gl.BindTexture(TextureTarget.Texture2D, _kRepClut);
            _gl.Uniform1(_uRepClutCount, (float)_kRepClutCount);
        }

        _gl.ActiveTexture(TextureUnit.Texture0);
        if (rt != null)
        {
            var jitter = !_kHud && _upscale != null ? _upscale.Raster(rt) : default;
            _gl.Uniform2(_uPosBias, rt.Margin - rt.X + jitter.X / s, -rt.Y + jitter.Y / s);
            _gl.Uniform2(_uFbInv, 2f / rt.Wide1x, 2f / rt.H);
        }
        else
        {
            _gl.Uniform2(_uPosBias, 0f, 0f);
            _gl.Uniform2(_uFbInv, 2f / VramShadow.Width, 2f / VramShadow.Height);
        }

        if (_legacy)
        {
            _gl.Uniform4(_uTexWindow, (float)_kTwAndX, _kTwAndY, _kTwOrX, _kTwOrY);
            _gl.Uniform1(_uSetMask, _kSetMask == 1 ? 1f : 0f);
            _gl.Uniform1(_uCheckMask, _kCheckMask == 1 ? 1f : 0f);
            if (_uDestSize >= 0) _gl.Uniform2(_uDestSize, (float)destW, destH);
            if (_uSemiTrans >= 0) _gl.Uniform1(_uSemiTrans, _kTransparent ? 1f : 0f);
            if (_uBlendMode >= 0) _gl.Uniform1(_uBlendMode, (float)_kBlend);
        }
        else
        {
            _gl.Uniform4(_uTexWindow, _kTwAndX, _kTwAndY, _kTwOrX, _kTwOrY);
            _gl.Uniform1(_uSetMask, _kSetMask == 1 ? 1f : 0f);
            _gl.Uniform1(_uCheckMask, _kCheckMask);
            _gl.Uniform4(_uBlendOpaque, 1f, 1f, 1f, 0f);
        }

        _gl.BindBuffer(BufferTargetARB.ArrayBuffer, _vbo);
        StreamVertices();

        int ownerId = 0;
        if (_kDepth && _kOwner != 0 && !_ownerIds.TryGetValue(_kOwner, out ownerId) && _ownerIds.Count < 255)
            _ownerIds.Add(_kOwner, ownerId = _ownerIds.Count + 1);
        if (_legacy) _gl.Disable(EnableCap.Blend);
        else
        {
            _gl.Enable(EnableCap.Blend);
            _gl.BlendFuncSeparate(BlendingFactor.Src1Color, BlendingFactor.Src1Alpha, BlendingFactor.One, BlendingFactor.Zero);
        }

        if (ownerId > 0 && rt != null && !_kHud)
            _upscale?.Car(rt, ownerId, _kOwner, _drawMinX, _drawMinY, _drawMaxX, _drawMaxY);
        if (_carPasses.Count != 0)
        {
            EndCarPass();
            int start = 0;
            foreach (var pass in _carPasses)
            {
                _gl.Uniform1(_uPageFilter, pass.Filter);
                _gl.Uniform4(_uTexWindow, pass.AndX, pass.AndY, pass.OrX, pass.OrY);
                _gl.DepthMask(!pass.Transparent);
                _gl.StencilFunc(StencilFunction.Always, 0, 0xff);
                _gl.StencilOp(StencilOp.Keep, StencilOp.Keep, pass.Transparent ? StencilOp.Keep : StencilOp.Replace);
                DrawPass(_firstVertex + start, (uint)(pass.End - start), pass.Transparent, pass.Wheel, pass.Blend);
                start = pass.End;
            }
            _carPasses.Clear();
        }
        else DrawPass(_firstVertex, (uint)_count, _kTransparent, _kWheel, _kBlend);

        _gl.Disable(EnableCap.StencilTest);
        _gl.Disable(EnableCap.ScissorTest);
        if (rt != null)
        {
            rt.Dirty = true;
            rt.LastDrawFrame = _frame;
        }
        else
        {
            var x0 = Math.Max(_kClipX0, (int)Math.Floor(_drawMinX));
            var y0 = Math.Max(_kClipY0, (int)Math.Floor(_drawMinY));
            var x1 = Math.Min(_kClipX1, (int)Math.Ceiling(_drawMaxX));
            var y1 = Math.Min(_kClipY1, (int)Math.Ceiling(_drawMaxY));
            if (x1 >= x0 && y1 >= y0)
            {
                InvalidateResolvedMaterials(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
                Assets.Textures.VramTracker.MarkGpuWrite(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
                if (!_vramDirty)
                {
                    _vramDirty = true;
                    _vdX0 = x0;
                    _vdY0 = y0;
                    _vdX1 = x1 + 1;
                    _vdY1 = y1 + 1;
                }
                else
                {
                    if (x0 < _vdX0) _vdX0 = x0;
                    if (y0 < _vdY0) _vdY0 = y0;
                    if (x1 + 1 > _vdX1) _vdX1 = x1 + 1;
                    if (y1 + 1 > _vdY1) _vdY1 = y1 + 1;
                }
            }
        }
        _count = 0;
        _skyEdgeCount = 0;
        _kSamplesVram = false;

        void DrawPass(int first, uint count, bool transparent, bool wheel, int blend)
        {
            if (ownerId != 0 && !transparent)
            {
                // Record the nearest opaque surface at its true depth. Compositing the
                // model's recessed decals must never move this surface toward the camera.
                _gl.StencilFunc(StencilFunction.Always, ownerId, 0xff);
                _gl.ColorMask(false, false, false, false);
                _gl.DrawArrays(PrimitiveType.Triangles, first, count);
                _gl.ColorMask(true, true, true, true);
                _gl.DepthMask(false);
                _gl.StencilOp(StencilOp.Keep, StencilOp.Keep, StencilOp.Keep);
            }

            if (!_legacy)
            {
                _gl.BlendEquation(BlendEquationModeEXT.FuncAdd);
                if (!transparent) SetBlend(1f, 0f);
                else if (blend == 2)
                {
                    SetBlend(0f, 1f);
                    DrawColor(ownerId, first, count, transparent, wheel);

                    if (needDest)
                    {
                        _vram.BeginDestRead(destTex, destW, destH, readX, readY, readW, readH);
                        RebindTarget(rt);
                    }

                    _gl.BlendEquationSeparate(BlendEquationModeEXT.FuncReverseSubtract, BlendEquationModeEXT.FuncAdd);
                    SetBlend(1f, 1f);
                    _gl.Uniform4(_uBlendOpaque, 0f, 0f, 0f, 1f);
                    DrawColor(ownerId, first, count, transparent, wheel);
                    _gl.Uniform4(_uBlendOpaque, 1f, 1f, 1f, 0f);
                    return;
                }
                else
                {
                    SetBlend(blend switch { 0 => 0.5f, 3 => 0.25f, _ => 1f }, blend == 0 ? 0.5f : 1f);
                }
            }
            DrawColor(ownerId, first, count, transparent, wheel);
        }
    }



    private unsafe void StreamVertices()
    {
        // A car can have hundreds of depth, stencil and color draws. Do
        // not overwrite the range the GPU is still using for the last draw.
        if (_vertexCursor + _count > MaxVerts)
        {
            _gl.BufferData(BufferTargetARB.ArrayBuffer, (nuint)(MaxVerts * sizeof(GlVertex)), null,
                BufferUsageARB.DynamicDraw);
            _vertexCursor = 0;
        }
        _firstVertex = _vertexCursor;
        _gl.BufferSubData<GlVertex>(BufferTargetARB.ArrayBuffer, _firstVertex * sizeof(GlVertex), _verts.AsSpan(0, _count));
        _vertexCursor += _count;
    }

    private void DrawColor(int ownerId, int first, uint count, bool transparent, bool wheel)
    {
        if (ownerId == 0)
        {
            _gl.DrawArrays(PrimitiveType.Triangles, first, count);
            if (_kHud && !_kDepth && _kTarget is { MenuModelFrame: false } rt)
                _upscale?.DrawHud(rt, first, count);
            return;
        }
        if (transparent)
        {
            _gl.StencilFunc(StencilFunction.Notequal, ownerId, 0xff);
            _gl.DrawArrays(PrimitiveType.Triangles, first, count);
        }
        _gl.StencilFunc(StencilFunction.Equal, ownerId, 0xff);
        _gl.Uniform1(_uLayerSlack, wheel ? 0f : 2f);
        _gl.DrawArrays(PrimitiveType.Triangles, first, count);
        _gl.Uniform1(_uLayerSlack, 0f);
    }

    private void SetBlend(float src, float dst)
    {
        _gl.Uniform4(_uBlend, src, src, src, dst);
    }

    private void SetScaleUniform(uint prog)
    {
        var loc = _gl.GetUniformLocation(prog, "uScale");
        if (loc < 0) return;
        if (_legacy) _gl.Uniform1(loc, (float)GlVram.Scale);
        else _gl.Uniform1(loc, GlVram.Scale);
    }

    private void RebindTarget(GlDisplayRt? rt)
    {
        if (rt == null)
        {
            _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _vram.Fbo);
            _gl.Viewport(0, 0, (uint)GlVram.Width, (uint)GlVram.Height);
        }
        else
        {
            _gl.BindFramebuffer(FramebufferTarget.Framebuffer, rt.Fbo);
            _gl.Viewport(0, 0, (uint)rt.TexW, (uint)rt.TexH);
        }
    }

    public void Present(in HleDispEnv disp)
    {
        PresentDisplay(disp.X, disp.Y, disp.W, disp.H, disp.Rgb24);
    }

    private float _lastSceneAspect;

    public unsafe (uint tex, int w, int h, float aspect) PresentDisplay(int dispX, int dispY, int w, int h,
        bool rgb24 = false, int outW = 0, int outH = 0, float sceneAspect = 0)
    {
        if (!Ready || w <= 0 || h <= 0) return (0, 0, 0, GpuHle.OutputAspect);

        Flush();

        for (var i = 0; i < _rts.Length; i++)
        {
            if (_rts[i] is not { } rt) continue;
            if (rt.Dirty) Writeback(rt);
            if (_frame - rt.LastDrawFrame > 300)
            {
                rt.Destroy(_gl);
                _rts[i] = null;
            }
        }

        // BeginRaceFrame and EndRace run on the producer, before the
        // display thread necessarily finishes presenting the previous page.
        bool race = !rgb24 && (Display.RacePageSize != default
            ? Display.RacePageSize == (w, h)
            : Display.RaceActive);
        GlDisplayRt? src = null;
        if (!rgb24)
            foreach (var rt in _rts)
            {
                if (rt == null || _frame - rt.LastDrawFrame > 4) continue;
                if (race && Display.RacePageSize != default && rt.W != w) continue;
                if (dispX < rt.X || dispY < rt.Y || dispX + w > rt.X + rt.W || dispY + h > rt.Y + rt.H) continue;
                if (src == null || rt.LastDrawFrame > src.LastDrawFrame) src = rt;
            }

        var w1x = src != null ? w + src.Margin * 2 : w;
        var h1x = h;
        var aspect = src is { Margin: > 0 } ? GpuHle.WideAspect :
            src != null ? GpuHle.SourceAspect : GpuHle.OutputAspect;


        GpuHle.LastDisplayW = w;
        GpuHle.LastDisplayH = h;

        _upscale?.Poll();
        if (rgb24) _upscale?.Idle();

        if (rgb24 && _movieFrameReady && _movieWidth == w && _movieHeight == h)
        {
            var movie = ApplyPostFx(_movieTexture, w, h);
            _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
            return (movie, w, h, aspect);
        }

        race &= src is { MenuModelFrame: false } || (src == null && Display.RacePageSize != default);
        if (!race) _lastSceneAspect = 0;
        else if (sceneAspect > 0) _lastSceneAspect = sceneAspect;
        if (Display.AdaptiveCamera && !rgb24)
            aspect = !race ? GpuHle.BaseAspect : _lastSceneAspect > 0 ? _lastSceneAspect : Display.ViewportAspect;
        // VRAM stores the scaled writeback too. A missing separate target
        // must not downgrade the first race page to the logical resolution.
        // Resolve uploaded bitmaps at their logical size so the final linear
        // sampler blends adjacent pixels, not repeated copies of one pixel.
        // Keep the full internal resolution for drawn HD menus and race HUDs.
        bool smoothBitmap = SmoothInterface && src is { BitmapOnly: true };
        bool preserveGeometry = race || (src != null && !smoothBitmap &&
            (!Display.AdaptiveCamera || src.MenuModelFrame || (SmoothInterface && HdInterface)));
        var presentScale = !rgb24 && preserveGeometry ? GlVram.Scale : 1;
        var fbW = w1x * presentScale;
        var fbH = h1x * presentScale;
        EnsurePresentSize(fbW, fbH);

        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _presentFbo);
        _gl.Viewport(0, 0, (uint)fbW, (uint)fbH);
        _gl.Disable(EnableCap.DepthTest);
        _gl.Disable(EnableCap.Blend);
        _gl.Disable(EnableCap.ScissorTest);
        _gl.Disable(EnableCap.CullFace);

        int aa = race && src != null ? DisplayAA(src) : 0;
        int upscale = _upscale != null && race && src != null
            ? Host.HostWindow.GraphicsOptions.RaceUpscaler : 0;
        // Both upscalers resolve the scene before compositing the HUD.
        if (upscale != 0)
        {
            uint resolved = _upscale!.Resolve(upscale, src!, dispX, dispY, _presentTex, ref fbW, ref fbH, aspect, outW, outH, aa);
            if (resolved != 0)
            {
                uint processed = ApplyPostFx(resolved, fbW, fbH);
                _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
                return (processed, fbW, fbH, aspect);
            }
            _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _presentFbo);
            _gl.Viewport(0, 0, (uint)fbW, (uint)fbH);
        }
        else _upscale?.Idle();

        _gl.UseProgram(rgb24 ? _progPresent24 : _progPresent);
        _gl.BindVertexArray(_presentVao);
        _gl.ActiveTexture(TextureUnit.Texture0);
        _gl.BindTexture(TextureTarget.Texture2D, src?.Tex ?? _vram.Texture);
        if (!rgb24) _gl.Uniform1(_uRaceAA, aa);
        if (aa != 0 && src != null)
        {
            _gl.Uniform2(_uPixel, 1f / src.TexW, 1f / src.TexH);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
        }
        if (rgb24)
        {
            _gl.Uniform2(_uPresent24Origin, (float)dispX, dispY);
            _gl.Uniform2(_uPresent24Size, (float)w, h);
        }
        else if (src != null)
        {
            _gl.Uniform2(_uPresentOrigin, (float)(dispX - src.X), dispY - src.Y);
            _gl.Uniform2(_uPresentSize, (float)w1x, h1x);
            _gl.Uniform2(_uPresentTexSize, (float)src.Wide1x, src.H);
        }
        else
        {
            _gl.Uniform2(_uPresentOrigin, (float)dispX, dispY);
            _gl.Uniform2(_uPresentSize, (float)w, h);
            _gl.Uniform2(_uPresentTexSize, (float)VramShadow.Width, VramShadow.Height);
        }

        _gl.DrawArrays(PrimitiveType.TriangleStrip, 0, 4);

        if (aa != 0)
        {
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Nearest);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Nearest);
        }
        var outTex = ApplyPostFx(_presentTex, fbW, fbH);

        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        return (outTex, fbW, fbH, aspect);
    }

    //support for post-fx shaders to be loaded, so you can have cool shaders (this was too anonying to implement)
    private unsafe uint ApplyPostFx(uint srcTex, int w, int h)
    {
        if (!PostFx.Active) return srcTex;
        if (!EnsurePostProgram()) return srcTex;

        if (_postTex == 0)
        {
            _postTex = _gl.GenTexture();
            _gl.BindTexture(TextureTarget.Texture2D, _postTex);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
            _postFbo = _gl.GenFramebuffer();
        }

        if (w != _postW || h != _postH)
        {
            _gl.BindTexture(TextureTarget.Texture2D, _postTex);
            _gl.TexImage2D(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)w, (uint)h, 0,
                PixelFormat.Rgba, PixelType.UnsignedByte, null);
            _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _postFbo);
            _gl.FramebufferTexture2D(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0,
                TextureTarget.Texture2D, _postTex, 0);
            _postW = w;
            _postH = h;
        }

        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _postFbo);
        _gl.Viewport(0, 0, (uint)w, (uint)h);
        _gl.Disable(EnableCap.DepthTest);
        _gl.Disable(EnableCap.Blend);
        _gl.Disable(EnableCap.ScissorTest);

        _gl.UseProgram(_postProg);
        _gl.BindVertexArray(_presentVao);
        _gl.ActiveTexture(TextureUnit.Texture0);
        _gl.BindTexture(TextureTarget.Texture2D, srcTex);
        if (_uPostTexSize >= 0) _gl.Uniform2(_uPostTexSize, (float)w, h);
        if (_uPostOutputSize >= 0) _gl.Uniform2(_uPostOutputSize, (float)w, h);
        if (_uPostTime >= 0) _gl.Uniform1(_uPostTime, (float)_postClock.Elapsed.TotalSeconds);
        if (_uPostFrame >= 0) _gl.Uniform1(_uPostFrame, _postFrame++);
        ApplyPostParams();
        _gl.DrawArrays(PrimitiveType.TriangleStrip, 0, 4);

        return _postTex;
    }

    private void ApplyPostParams()
    {
        var version = PostFx.ParamVersion;
        if (version != _postParamVersion)
        {
            _postParamVersion = version;
            _postParams = PostFx.SnapshotParams();
            _postParamLoc = new int[_postParams.Length];
            for (var i = 0; i < _postParams.Length; i++)
                _postParamLoc[i] = _gl.GetUniformLocation(_postProg, _postParams[i].Name);
        }

        for (var i = 0; i < _postParams.Length; i++)
            if (_postParamLoc[i] >= 0)
                _gl.Uniform1(_postParamLoc[i], _postParams[i].Value);
    }

    private bool EnsurePostProgram()
    {
        var version = PostFx.Version;
        if (version == _postVersion) return _postProg != 0;
        _postVersion = version;

        if (_postProg != 0)
        {
            _gl.DeleteProgram(_postProg);
            _postProg = 0;
        }

        var src = PostFx.Source;
        if (src == null) return false;

        _postProg = GlShaders.Build(_gl, GlShaders.FullscreenVs, src, "postfx", out var error);
        if (_postProg == 0)
        {
            PostFx.Error = error ?? "shader fails to build";
            Console.WriteLine($"[gpu-pfx] {PostFx.Error}");
            return false;
        }

        PostFx.Error = null;
        _gl.UseProgram(_postProg);
        _gl.Uniform1(_gl.GetUniformLocation(_postProg, "uTex"), 0);
        _uPostTexSize = _gl.GetUniformLocation(_postProg, "uTexSize");
        _uPostOutputSize = _gl.GetUniformLocation(_postProg, "uOutputSize");
        _uPostTime = _gl.GetUniformLocation(_postProg, "uTime");
        _uPostFrame = _gl.GetUniformLocation(_postProg, "uFrame");
        _postParamVersion = -1;
        return true;
    }

    private unsafe void EnsurePresentSize(int w, int h)
    {
        if (w == _presentW && h == _presentH) return;
        _gl.BindTexture(TextureTarget.Texture2D, _presentTex);
        _gl.TexImage2D(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)w, (uint)h, 0, PixelFormat.Rgba,
            PixelType.UnsignedByte, null);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
        _presentW = w;
        _presentH = h;
    }

    public void Dispose()
    {
        DisposeResolvedMaterials();
        if (_meshLights != 0) _gl.DeleteBuffer(_meshLights);
        if (_meshVao != 0) _gl.DeleteVertexArray(_meshVao);
        if (_meshProgram != 0) _gl.DeleteProgram(_meshProgram);
        if (_snapshotTexture != 0) _gl.DeleteTexture(_snapshotTexture);
        foreach (var rt in _rts) rt?.Destroy(_gl);
        _vram.Dispose();
        if (_vbo != 0) _gl.DeleteBuffer(_vbo);
        if (_presentVbo != 0) _gl.DeleteBuffer(_presentVbo);
        if (_vao != 0) _gl.DeleteVertexArray(_vao);
        if (_sceneAaSource != 0) _gl.DeleteTexture(_sceneAaSource);
        _upscale?.Dispose();
        if (_presentVao != 0) _gl.DeleteVertexArray(_presentVao);
        if (_progPrim != 0) _gl.DeleteProgram(_progPrim);
        if (_progPresent != 0) _gl.DeleteProgram(_progPresent);
        if (_progPresent24 != 0) _gl.DeleteProgram(_progPresent24);
        if (_presentTex != 0) _gl.DeleteTexture(_presentTex);
        if (_presentFbo != 0) _gl.DeleteFramebuffer(_presentFbo);
        if (_postProg != 0) _gl.DeleteProgram(_postProg);
        if (_postTex != 0) _gl.DeleteTexture(_postTex);
        if (_postFbo != 0) _gl.DeleteFramebuffer(_postFbo);
    }
}
