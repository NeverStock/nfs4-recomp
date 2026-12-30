using Silk.NET.OpenGL;

namespace RecompOne.Runtime.Hle;

public sealed partial class GlCore
{
    private const int MaterialSize = 256;
    private const int MaterialLayers = 128;
    private int _materialPage = -1;
    private int _uSkyEdges, _skyEdgeCount;
    private readonly int[] _skyEdges = new int[64 * 4];
    private bool _materialProgramTried;
    private uint _materialProgram, _materialFbo, _resolvedPages;
    private int _materialSource, _materialPalette, _materialKind, _materialPaletteOverride;
    private readonly Dictionary<MaterialKey, MaterialPage> _materialPages = [];
    private ulong _materialUse;
    private int _nextMaterialLayer;
    private int _materialUploads, _menuMaterials, _hudMaterials, _worldMaterials;

    private readonly record struct MaterialKey(int Page, int Clut, uint Override);

    private readonly record struct VramRegion(int X, int Y, int W, int H)
    {
        public bool Intersects(int x, int y, int w, int h) =>
            w > 0 && h > 0 && Y < y + h && y < Y + H &&
            ((X < x + w && x < X + W) || x < X + W - VramShadow.Width);
    }

    private sealed class MaterialPage(int layer, VramRegion pixels, VramRegion? palette)
    {
        public readonly int Layer = layer;
        public readonly VramRegion Pixels = pixels;
        public readonly VramRegion? Palette = palette;
        public ulong LastUse;
        public bool Stale;

        public bool Intersects(int x, int y, int w, int h) =>
            Pixels.Intersects(x, y, w, h) || Palette?.Intersects(x, y, w, h) == true;
    }

    private const string ResolveMaterialFs = """
        #version 330 core
        uniform sampler2D uVram;
        uniform sampler2D uOverride;
        uniform ivec2 uSource, uPalette;
        uniform int uScale, uKind;
        uniform bool uPaletteOverride;
        out vec4 oMaterial;

        vec4 readWord(ivec2 p) {
            return texelFetch(uVram, (p & ivec2(1023, 511)) * uScale, 0);
        }

        void main() {
            ivec2 p = ivec2(gl_FragCoord.xy);
            vec4 color;
            if (uKind >= 2) {
                color = readWord(uSource + p);
            } else {
                int shift = 2 - uKind;
                int packedX = p.x >> shift;
                vec4 encoded = readWord(uSource + ivec2(packedX, p.y));
                ivec3 rgb = ivec3(round(encoded.rgb * 31.0));
                int word = rgb.r | (rgb.g << 5) | (rgb.b << 10) | (int(ceil(encoded.a)) << 15);
                int bits = 4 << uKind;
                int index = (word >> ((p.x & ((1 << shift) - 1)) * bits)) & ((1 << bits) - 1);
                color = uPaletteOverride ? texelFetch(uOverride, ivec2(index, 0), 0)
                                         : readWord(uPalette + ivec2(index, 0));
            }
            bool covered = uPaletteOverride ? color.a >= 0.5 : any(notEqual(color, vec4(0)));
            bool blend = uPaletteOverride ? color.a < 0.95 : color.a >= 0.5;
            // RGB10 stores all 32 source color values exactly. Its two alpha
            // bits distinguish an empty texel, a solid texel and a blend texel.
            oMaterial = vec4(color.rgb, !covered ? 0.0 : blend ? 2.0 / 3.0 : 1.0 / 3.0);
        }
        """;

    private unsafe bool InitResolvedMaterials()
    {
        if (_materialProgramTried) return _resolvedPages != 0;
        _materialProgramTried = true;
        _materialProgram = GlShaders.BuildFullscreen(_gl, GlShaders.FullscreenVs, ResolveMaterialFs, "resolved materials");
        if (_materialProgram == 0) return false;

        _gl.UseProgram(_materialProgram);
        _gl.Uniform1(_gl.GetUniformLocation(_materialProgram, "uVram"), 0);
        _gl.Uniform1(_gl.GetUniformLocation(_materialProgram, "uOverride"), 4);
        _gl.Uniform1(_gl.GetUniformLocation(_materialProgram, "uScale"), GlVram.Scale);
        _materialSource = _gl.GetUniformLocation(_materialProgram, "uSource");
        _materialPalette = _gl.GetUniformLocation(_materialProgram, "uPalette");
        _materialKind = _gl.GetUniformLocation(_materialProgram, "uKind");
        _materialPaletteOverride = _gl.GetUniformLocation(_materialProgram, "uPaletteOverride");

        _resolvedPages = _gl.GenTexture();
        _gl.ActiveTexture(TextureUnit.Texture6);
        _gl.BindTexture(TextureTarget.Texture2DArray, _resolvedPages);
        _gl.TexParameter(TextureTarget.Texture2DArray, TextureParameterName.TextureMinFilter, (int)GLEnum.Nearest);
        _gl.TexParameter(TextureTarget.Texture2DArray, TextureParameterName.TextureMagFilter, (int)GLEnum.Nearest);
        _gl.TexImage3D(TextureTarget.Texture2DArray, 0, InternalFormat.Rgb10A2,
            MaterialSize, MaterialSize, MaterialLayers, 0, PixelFormat.Rgba, PixelType.UnsignedByte, null);

        _materialFbo = _gl.GenFramebuffer();
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _materialFbo);
        _gl.FramebufferTextureLayer(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0,
            _resolvedPages, 0, 0);
        bool complete = _gl.CheckFramebufferStatus(FramebufferTarget.Framebuffer) == GLEnum.FramebufferComplete;
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        _gl.ActiveTexture(TextureUnit.Texture0);
        if (!complete)
        {
            DisposeResolvedMaterials();
            Console.Error.WriteLine("[Renderer] Material texture array could not be allocated.");
        }
        return complete;
    }

    internal void PrepareMenuPages(ReadOnlySpan<PrimFlags> pages)
    {
        // A write just finished flushing the old batch. The regular draw
        // still resolves replacements and checks the current VRAM version.
        if (_pendingRepTex != 0 || _pendingRepClut != 0 || _count != 0) return;
        foreach (ref readonly var flags in pages) ResolveMaterialPage(flags, preparing: true);
    }

    // Use a small per-batch table so ordinary vertices retain their original
    // stride. The low byte identifies the material, the high byte a join.
    private int ResolveSkyMaterial(in PrimFlags flags, int material)
    {
        int left = ResolveSkyEdge(flags, flags.HorizonLeft, false);
        int right = ResolveSkyEdge(flags, flags.HorizonRight, false);
        int top = ResolveSkyEdge(flags, flags.DomeTop, true, flags.DomeTopPage);
        int bottom = ResolveSkyEdge(flags, flags.DomeBottom, true, flags.DomeBottomPage);
        // Resolving a stale page can flush the batch. Allocate only now.
        int i = _skyEdgeCount * 4;
        if (i > 0 && _skyEdges[i - 4] == left && _skyEdges[i - 3] == right &&
            _skyEdges[i - 2] == top && _skyEdges[i - 1] == bottom)
            return material | (_skyEdgeCount << 8);
        if (i == _skyEdges.Length)
        {
            Flush();
            i = 0;
        }
        _skyEdges[i] = left;
        _skyEdges[i + 1] = right;
        _skyEdges[i + 2] = top;
        _skyEdges[i + 3] = bottom;
        return material | (++_skyEdgeCount << 8);
    }

    private unsafe void UploadSkyEdges()
    {
        fixed (int* records = _skyEdges)
            _gl.Uniform4(_uSkyEdges, (uint)_skyEdgeCount, records);
    }

    // Neighbours use the same cache and invalidation as a regular draw.
    // Pack a one-based layer and UV. A negative row runs right to left.
    private int ResolveSkyEdge(in PrimFlags flags, uint edge, bool row, byte rowPage = 0)
    {
        if (edge == 0) return 0;
        var other = flags;
        bool tagged = (edge & 0x80000000u) != 0;
        if (row || tagged) other.Clut = (ushort)((edge >> 16) & 0x7fff);
        else other.TPage = (ushort)(edge >> 16);
        if (row) other.TPage = rowPage;
        int layer = ResolveMaterialPage(other, preparing: true);
        if (layer < 0) return 0;
        int column = ((layer + 1) << 16) | (int)(edge & 0xffff);
        return row && tagged ? -column : column;
    }

    private int ResolveMaterialPage(in PrimFlags flags, bool preparing = false)
    {
        if (_legacy || !flags.Textured || flags.UseImage ||
            _pendingRepTex != 0 || !InitResolvedMaterials()) return -1;

        int page = flags.TPage & 0x19f;
        int kind = Math.Min(2, page >> 7);
        uint paletteOverride = kind < 2 ? _pendingRepClut : 0;
        int clut = kind < 2 && paletteOverride == 0 ? flags.Clut & 0x7fff : 0;
        var key = new MaterialKey(page, clut, paletteOverride);
        var source = new VramRegion((page & 15) * 64, ((page >> 4) & 1) * 256, 64 << kind, 256);
        VramRegion? palette = kind < 2 && paletteOverride == 0
            ? new VramRegion((clut & 63) * 16, clut >> 6, kind == 0 ? 16 : 256, 1)
            : null;

        bool Reads(int x, int y, int w, int h) =>
            source.Intersects(x, y, w, h) || palette?.Intersects(x, y, w, h) == true;

        // An older queued draw may produce the texture or its palette. Resolve
        // the material after that draw and any display-target writeback.
        if (_count > 0)
        {
            var writeRegion = PendingWriteRegion();
            if (Reads(writeRegion.X, writeRegion.Y, writeRegion.W, writeRegion.H))
                Flush();
        }

        foreach (var rt in _rts)
            if (rt is { Dirty: true } && Reads(rt.X, rt.Y, rt.W, rt.H))
                Writeback(rt);

        if (!preparing)
        {
            if (_env.FitHud) _hudMaterials++;
            else if (Display.RaceActive) _worldMaterials++;
            else _menuMaterials++;
        }

        if (_materialPages.TryGetValue(key, out var cached))
        {
            if (cached.Stale)
            {
                Flush();
                DrawResolvedMaterial(cached, key, kind);
                cached.Stale = false;
            }
            cached.LastUse = ++_materialUse;
            return cached.Layer;
        }

        int layer;
        if (_nextMaterialLayer < MaterialLayers) layer = _nextMaterialLayer++;
        else
        {
            Flush();
            var oldest = _materialPages.MinBy(entry => entry.Value.LastUse);
            _materialPages.Remove(oldest.Key);
            layer = oldest.Value.Layer;
        }

        var material = new MaterialPage(layer, source, palette) { LastUse = ++_materialUse };
        DrawResolvedMaterial(material, key, kind);
        _materialPages.Add(key, material);
        return layer;
    }

    private VramRegion PendingWriteRegion()
    {
        if (_kTarget is { } target)
            return new VramRegion(target.X, target.Y, target.W, target.H);
        int left = Math.Max(_kClipX0, (int)MathF.Floor(_drawMinX));
        int top = Math.Max(_kClipY0, (int)MathF.Floor(_drawMinY));
        int right = Math.Min(_kClipX1, (int)MathF.Ceiling(_drawMaxX));
        int bottom = Math.Min(_kClipY1, (int)MathF.Ceiling(_drawMaxY));
        return new VramRegion(left, top, right - left + 1, bottom - top + 1);
    }

    private void DrawResolvedMaterial(MaterialPage material, MaterialKey key, int kind)
    {
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _materialFbo);
        _gl.FramebufferTextureLayer(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0,
            _resolvedPages, 0, material.Layer);
        _gl.Viewport(0, 0, MaterialSize, MaterialSize);
        _gl.Disable(EnableCap.ScissorTest);
        _gl.Disable(EnableCap.DepthTest);
        _gl.Disable(EnableCap.StencilTest);
        _gl.Disable(EnableCap.Blend);
        _gl.Disable(EnableCap.CullFace);
        _gl.UseProgram(_materialProgram);
        _gl.Uniform2(_materialSource, material.Pixels.X, material.Pixels.Y);
        _gl.Uniform2(_materialPalette, material.Palette?.X ?? 0, material.Palette?.Y ?? 0);
        _gl.Uniform1(_materialKind, kind);
        _gl.Uniform1(_materialPaletteOverride, key.Override != 0 ? 1 : 0);
        _gl.ActiveTexture(TextureUnit.Texture4);
        _gl.BindTexture(TextureTarget.Texture2D, key.Override);
        _gl.ActiveTexture(TextureUnit.Texture0);
        _gl.BindTexture(TextureTarget.Texture2D, _vram.Texture);
        _gl.BindVertexArray(_presentVao);
        _gl.DrawArrays(PrimitiveType.TriangleStrip, 0, 4);
        _materialUploads++;
    }

    private void InvalidateResolvedMaterials(int x, int y, int w, int h)
    {
        if (w <= 0 || h <= 0) return;
        bool wraps = x < 0 || y < 0 || x + w > VramShadow.Width || y + h > VramShadow.Height;
        foreach (var material in _materialPages.Values)
            if (wraps || material.Intersects(x, y, w, h))
                material.Stale = true;
    }

    private void ReportResolvedMaterials()
    {
        var (primitives, uploads, nativeDraws, nativeViews, legacyPackets, legacyClears) = Runtime.Gpu?.TakeDirectDrawCounts() ?? default;
        if (_menuMaterials + _hudMaterials + _worldMaterials + primitives + uploads +
            nativeDraws + nativeViews + legacyPackets + legacyClears == 0) return;
        Console.WriteLine($"[Renderer] resolved materials: menu {_menuMaterials}, HUD {_hudMaterials}, world {_worldMaterials}, updates {_materialUploads}, direct primitives {primitives}, direct uploads {uploads}, typed draws {nativeDraws}, native view setups {nativeViews}, legacy order packets {legacyPackets}, legacy order clears {legacyClears}");
        _menuMaterials = _hudMaterials = _worldMaterials = _materialUploads = 0;
    }

    private void DisposeResolvedMaterials()
    {
        if (_materialFbo != 0) _gl.DeleteFramebuffer(_materialFbo);
        if (_resolvedPages != 0) _gl.DeleteTexture(_resolvedPages);
        if (_materialProgram != 0) _gl.DeleteProgram(_materialProgram);
        _materialFbo = _resolvedPages = _materialProgram = 0;
        _materialPages.Clear();
    }
}
