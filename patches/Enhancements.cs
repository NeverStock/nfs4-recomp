using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;
using RecompOne.Runtime;

namespace Nfs4Port;

public static class Enhancements
{
    // The original game has already applied its NTSC pixel-aspect correction to the Y row.
    // Scale the camera before it is transposed and used for projection and visibility.
    public static void FitCamera(IMemory memory, uint view)
    {
        var aspect = Display.RaceAspect;
        var scaleX = Math.Min(1.0, GpuHle.BaseAspect / aspect);
        ScaleRow(memory, view + 0x0C, scaleX);
    }

    private static void ScaleRow(IMemory memory, uint row, double scale)
    {
        if (scale == 1.0) return;
        for (uint offset = 0; offset < 12; offset += 4)
        {
            int component = (int)memory.ReadU32(row + offset);
            memory.WriteU32(row + offset, unchecked((uint)(int)Math.Round(component * scale)));
        }
    }

    // The legacy sky path overwrites projected Y with camera Y / 4. Restore the
    // same perspective projection for both axes, including the word used for tile culling.
    public static void StoreSkyVertex(IMemory memory, uint address)
    {
        uint xy = Gte.Read(14);
        memory.WriteU32(address, xy);
        if (!Pgxp.MemoryTracking) return;
        var vertex = PgxpGte.Sxy2;
        PgxpMemory.Store(address, in vertex, xy);
    }

    private const uint HorizonBase = 0x1F800058;
    private static readonly PgxpValue[] topRing = new PgxpValue[17], bottomRing = new PgxpValue[17];

    public static void CaptureHorizon(IMemory memory, uint ring, uint stack)
    {
        if (!Pgxp.MemoryTracking) return;
        Span<short> r = stackalloc short[9];
        Span<int> tr = stackalloc int[3], view = stackalloc int[3];
        bool valid = Gte.Snapshot(PgxpGte.Sxy2.Transform, r, tr, view);
        short top = (short)memory.ReadU16(stack + 0x2A), bottom = (short)memory.ReadU16(stack + 0x32);
        for (uint i = 0; i < topRing.Length; ++i)
        {
            uint address = HorizonBase + i * 4;
            topRing[i] = bottomRing[i] = default;
            if (!valid || !PgxpMemory.TryProjected(address, memory.ReadU32(address), out var v)) continue;
            // Each end of a panorama panel has its own depth when the camera
            // turns. Project the two heights on that column of the authored ring.
            int x = (short)memory.ReadU16(ring + 8 * i), z = (short)memory.ReadU16(ring + 8 * i + 4);
            topRing[i] = ProjectRing(v, r, tr, view, x, top, z);
            bottomRing[i] = ProjectRing(v, r, tr, view, x, bottom, z);
        }
    }

    private static PgxpValue ProjectRing(PgxpValue v, ReadOnlySpan<short> r, ReadOnlySpan<int> tr,
        ReadOnlySpan<int> view, int x, int y, int z)
    {
        float cx = ((long)r[0] * x + (long)r[1] * y + (long)r[2] * z) / 4096f + tr[0];
        float cy = ((long)r[3] * x + (long)r[4] * y + (long)r[5] * z) / 4096f + tr[1];
        float cz = ((long)r[6] * x + (long)r[7] * y + (long)r[8] * z) / 4096f + tr[2];
        v.Z = Math.Max(view[0] * .5f, Math.Max(1f, cz));
        v.X = view[1] / 65536f + cx * view[0] / v.Z;
        v.Y = view[2] / 65536f + cy * view[0] / v.Z;
        return v;
    }

    public static void StoreHorizon(IMemory memory)
    {
        if (!Pgxp.MemoryTracking) return;
        for (uint i = 0; i < topRing.Length; ++i)
        {
            if (topRing[i].Transform <= 0 || (int)memory.ReadU32(0x1F800124 + 4 * i) <= 0) continue;
            var a = topRing[i];
            var b = bottomRing[i];
            StoreScreen(memory, 0x1F800014 + 4 * i, a, a.X, a.Y, a.Z);
            StoreScreen(memory, HorizonBase + 4 * i, b, b.X, b.Y, b.Z);
        }
    }

    public static void InterpolateHorizon(CpuContext cpu, IMemory memory)
    {
        uint dest = cpu.A0, a = cpu.A1, b = cpu.A2, coeff = cpu.A3;
        int n = (int)memory.ReadU32(cpu.SP + 0x10);
        bool perPoint = memory.ReadU32(cpu.SP + 0x14) != 0;
        Recompiled.nfs4_nfs4.Horizon_InterpolateLineSCoords__FP7DVECTORN20Piii(cpu, memory);
        if (!Pgxp.MemoryTracking) return;
        for (int i = 0; i < n; ++i, dest += 4, a += 4, b += 4)
        {
            if (PgxpMemory.TryProjected(a, memory.ReadU32(a), out var p) &&
                PgxpMemory.TryProjected(b, memory.ReadU32(b), out var q) && p.Transform == q.Transform)
            {
                int weight = (int)memory.ReadU32(coeff);
                float z = EffectRules.HorizonDepth(p.Z, q.Z, weight);
                if (z > 0)
                    StoreScreen(memory, dest, p, EffectRules.HorizonCoordinate(p.X, q.X, weight),
                        EffectRules.HorizonCoordinate(p.Y, q.Y, weight), z);
            }
            if (perPoint) coeff += 4;
        }
    }

    private static void StoreScreen(IMemory memory, uint address, PgxpValue v, float x, float y, float z)
    {
        v.ScreenSpace = true;
        v.ProjectedWord = v.Value = memory.ReadU32(address);
        v.X = x;
        v.Y = y;
        v.Z = z;
        PgxpMemory.Store(address, in v, v.Value);
    }

    public static void PlaceLensPiece(IMemory memory, uint dest, uint origin, uint distance)
    {
        if (!PgxpMemory.TryProjected(origin, memory.ReadU32(origin), out var center)) return;
        float t = (int)distance / 65536f;
        StoreScreen(memory, dest, center, center.X + t * (320 - 2 * center.X),
            center.Y + t * (240 - 2 * center.Y), center.Z);
    }

    public static void PlaceFlareCorners(IMemory memory, uint dest, uint origin)
    {
        uint xy = memory.ReadU32(origin);
        if (!PgxpMemory.TryProjected(origin, xy, out var center)) return;
        for (int i = 0; i < 4; ++i, dest += 4)
        {
            uint corner = memory.ReadU32(dest);
            StoreScreen(memory, dest, center, center.X + (short)corner - (short)xy,
                center.Y + (short)(corner >> 16) - (short)(xy >> 16), center.Z);
        }
    }

    public static void DrawView(CpuContext cpu, IMemory memory, bool pause)
    {
        // The race loop increments S1 before drawing. The pause menu draws one explicit view.
        uint index = pause ? memory.ReadU32(0x8013e6cc) : cpu.S1 - 1;
        bool playerView = !pause && (index == memory.ReadU32(cpu.GP + 0xE74) ||
                                     index == memory.ReadU32(cpu.GP + 0xE78));
        Display.DrawingHud = !playerView;
        if (!pause && !playerView) RaceHud.SelectView(cpu, memory, index);
        try
        {
            if (!pause && NativeHudViews.TryDraw(index)) return;
            if (!pause && DesktopRace.DrawView(memory, index)) return;
            if (RecompOne.Runtime.Sdk.LibGpu.TryDrawNativePass(index)) return;
            throw new InvalidOperationException($"No native draw pass was prepared for view {index}.");
        }
        finally
        {
            Display.DrawingHud = false;
            Display.HudAnchor = 0;
            Display.HudPacketAnchor = null;
            Display.HudInset = default;
        }
    }
}
