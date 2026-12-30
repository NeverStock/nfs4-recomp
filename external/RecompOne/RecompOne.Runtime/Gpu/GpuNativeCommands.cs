using System.Runtime.InteropServices;
using RecompOne.Runtime.Assets.Textures;
using RecompOne.Runtime.Events;
using RecompOne.Runtime.Hle;

namespace RecompOne.Runtime;

public sealed partial class Gpu
{
    private int _directPrimitives, _directUploads, _nativeDraws, _nativeViews, _legacyOrderPackets, _legacyOrderClears;

    public static bool AcceptsNativeDraws => HleOn &&
        !Event.HasAnyListeners<RenderPrimEvent>();

    private void SetNativeEnvironment(int hudAnchor)
    {
        _fifoBase = 0;
        var env = CurEnv();
        if (env.FitHud && Display.HudPacketAnchor != null) env.HorizontalAnchor = hudAnchor;
        GpuHle.Backend!.SetDrawEnv(env);
    }

    internal void DrawNativeRectangle(HleRect rect, PrimFlags material, int hudAnchor)
    {
        SetNativeEnvironment(hudAnchor);
        material.TPage = (ushort)CurTPage();
        rect.X += _drawOffsetX;
        rect.Y += _drawOffsetY;
        GpuHle.Backend!.DrawRect(rect, material);
        CountNativeDraw();
    }

    internal void DrawNativeQuad(HleVertex a, HleVertex b, HleVertex c, HleVertex d,
        PrimFlags material, int hudAnchor)
    {
        if (material.Textured) SetTexpageFromWord(material.TPage);
        material.TPage = (ushort)CurTPage();
        SetNativeEnvironment(hudAnchor);
        a.X += _drawOffsetX; a.Y += _drawOffsetY;
        b.X += _drawOffsetX; b.Y += _drawOffsetY;
        c.X += _drawOffsetX; c.Y += _drawOffsetY;
        d.X += _drawOffsetX; d.Y += _drawOffsetY;
        var backend = GpuHle.Backend!;
        backend.DrawTri(a, b, c, material);
        if (material.LightKey != 0) material.LightKey |= 1;
        backend.DrawTri(b, c, d, material);
        CountNativeDraw();
    }

    internal void SetNativeDrawMode(ushort mode)
    {
        SetDrawMode(mode);
        CountNativeDraw();
    }

    internal void SetNativeTextureWindow(byte maskX, byte maskY, byte windowX, byte windowY)
    {
        _texWinMaskX = maskX;
        _texWinMaskY = maskY;
        _texWinOffX = windowX;
        _texWinOffY = windowY;
    }

    internal void SetNativeWriteMask(ushort mode)
    {
        _setMask = (mode & 1) != 0;
        _checkMask = (mode & 2) != 0;
        CountNativeDraw();
    }

    internal void SetNativeClip(int x, int y, int width, int height)
    {
        _drawAreaLeft = x & 0x3ff;
        _drawAreaTop = y & 0x3ff;
        _drawAreaRight = (x + width - 1) & 0x3ff;
        _drawAreaBottom = (y + height - 1) & 0x3ff;
        CountNativeDraw();
    }

    internal void DrawNativeTriangle(HleVertex a, HleVertex b, HleVertex c, PrimFlags material)
    {
        if (material.Textured) SetTexpageFromWord(material.TPage);
        material.TPage = (ushort)CurTPage();
        SetNativeEnvironment(0);
        OffsetNativeVertex(ref a);
        OffsetNativeVertex(ref b);
        OffsetNativeVertex(ref c);
        GpuHle.Backend!.DrawTri(a, b, c, material);
        CountNativeDraw();
    }

    internal void DrawNativeLine(HleVertex a, HleVertex b, PrimFlags material)
    {
        material.TPage = (ushort)CurTPage();
        SetNativeEnvironment(0);
        OffsetNativeVertex(ref a);
        OffsetNativeVertex(ref b);
        GpuHle.Backend!.DrawLine(a, b, material);
        CountNativeDraw();
    }

    private void OffsetNativeVertex(ref HleVertex vertex)
    {
        vertex.X += _drawOffsetX;
        vertex.Y += _drawOffsetY;
    }

    internal void BeginNativeView(in NativeViewEnvironment view)
    {
        if (GpuHle.TraceResolvedMaterials) Interlocked.Increment(ref _nativeViews);
        _drawAreaLeft = Math.Clamp(view.X, 0, VramWidth - 1);
        _drawAreaTop = Math.Clamp(view.Y, 0, VramHeight - 1);
        _drawAreaRight = Math.Clamp(view.X + view.Width - 1, 0, VramWidth - 1);
        _drawAreaBottom = Math.Clamp(view.Y + view.Height - 1, 0, VramHeight - 1);
        _drawOffsetX = view.OffsetX;
        _drawOffsetY = view.OffsetY;
        SetDrawMode(view.TexturePage);
        _texWinMaskX = (-view.TextureWindowWidth & 255) >> 3;
        _texWinMaskY = (-view.TextureWindowHeight & 255) >> 3;
        _texWinOffX = (view.TextureWindowX & 255) >> 3;
        _texWinOffY = (view.TextureWindowY & 255) >> 3;
        _setMask = _checkMask = false;
        if (view.Clear)
            DrawNativeRectangle(new HleRect
            {
                X = view.X - view.OffsetX, Y = view.Y - view.OffsetY, W = view.Width, H = view.Height,
                R = view.Red, G = view.Green, B = view.Blue
            }, default, 0);
    }

    private void CountNativeDraw()
    {
        if (GpuHle.TraceResolvedMaterials) Interlocked.Increment(ref _nativeDraws);
    }

    internal void CountLegacyOrderPacket()
    {
        if (GpuHle.TraceResolvedMaterials) Interlocked.Increment(ref _legacyOrderPackets);
    }

    internal void CountLegacyOrderClear()
    {
        if (GpuHle.TraceResolvedMaterials) Interlocked.Increment(ref _legacyOrderClears);
    }

    private int SubmitNativeDraws(ReadOnlySpan<uint> words, uint address)
    {
        int offset = 0;
        while (offset < words.Length)
        {
            uint command = words[offset];
            uint op = command >> 24;
            if (op is 0 or 1)
            {
                offset++;
                continue;
            }
            if (op is >= 0xE1 and <= 0xE6)
            {
                _fifoBase = address == 0 ? 0 : address + (uint)offset * 4;
                ApplyDrawState(command);
                offset++;
                continue;
            }
            if (op != 2 && (op < 0x20 || op > 0x9f)) break;
            int length = CommandLength(command);
            if (length == LenPolyline)
            {
                int terminator = FindPolylineTerminator(words[offset..]);
                if (terminator < 0 || terminator > _fifo.Length) break;
                DrawPolyline(words.Slice(offset, terminator));
                offset += terminator + 1;
                if (GpuHle.TraceResolvedMaterials) Interlocked.Increment(ref _directPrimitives);
                continue;
            }
            if (length <= 0 || length > words.Length - offset) break;

            _fifoBase = address == 0 ? 0 : address + (uint)offset * 4;
            var packet = words.Slice(offset, length);
            if (op == 2) FillRect(packet);
            else if (op < 0x40) DrawPolygon(packet);
            else if (op < 0x60) DrawLine(packet);
            else if (op < 0x80) DrawRectangle(packet);
            else CopyVramToVram(packet);
            if (GpuHle.TraceResolvedMaterials) Interlocked.Increment(ref _directPrimitives);
            offset += length;
        }
        return offset;
    }

    private static int FindPolylineTerminator(ReadOnlySpan<uint> packet)
    {
        bool shaded = (packet[0] & (1u << 28)) != 0;
        int step = shaded ? 2 : 1;
        for (int i = shaded ? 4 : 3; i < packet.Length; i += step)
            if ((packet[i] & 0xf000f000u) == 0x50005000u) return i;
        return -1;
    }

    internal bool TryUploadNativeImage(int x, int y, int width, int height, ReadOnlySpan<uint> words)
    {
        if (!HleOn || _loadImage || _polyline || _fifoCount != 0 || _setMask || _checkMask)
            return false;
        x &= VramWidth - 1;
        y &= VramHeight - 1;
        if (width <= 0 || height <= 0 || width > VramWidth - x || height > VramHeight - y ||
            words.Length * 2 < width * height) return false;

        var pixels = MemoryMarshal.Cast<uint, ushort>(words)[..(width * height)];
        for (int row = 0; row < height; row++)
            pixels.Slice(row * width, width).CopyTo(Vram.AsSpan((y + row) * VramWidth + x, width));
        VramTracker.MarkCpuWrite(x, y, width, height);
        GpuHle.Backend!.WriteVram(x, y, width, height, pixels);
        if (GpuHle.TraceResolvedMaterials) Interlocked.Increment(ref _directUploads);
        return true;
    }

    internal (int Primitives, int Uploads, int NativeDraws, int NativeViews, int LegacyOrderPackets, int LegacyOrderClears) TakeDirectDrawCounts() =>
        (Interlocked.Exchange(ref _directPrimitives, 0), Interlocked.Exchange(ref _directUploads, 0),
            Interlocked.Exchange(ref _nativeDraws, 0), Interlocked.Exchange(ref _nativeViews, 0),
            Interlocked.Exchange(ref _legacyOrderPackets, 0), Interlocked.Exchange(ref _legacyOrderClears, 0));
}
