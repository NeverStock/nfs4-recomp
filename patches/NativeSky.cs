using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;
using RecompOne.Runtime.Sdk;

namespace Nfs4Port;

internal static class NativeSky
{
    public static void DrawDomePanel(CpuContext cpu, IMemory memory)
    {
        uint sky = memory.ReadU32(cpu.GP + 0x1338);
        bool textured = memory.ReadU32(sky) == 1;
        bool shaded = EffectRules.ShadeSky(textured, textured ? memory.ReadU32(sky + 4) : 0);
        uint uv = textured ? memory.ReadU32(cpu.S3 + 4u * memory.ReadU8(cpu.T5)) : 0;
        uint i = 4 * cpu.T1;
        uint ring = cpu.S1 + i;
        uint flatTint = shaded ? 0 : memory.ReadU32(sky + 8);
        uint tintA = shaded ? memory.ReadU32(cpu.T7 + i) : flatTint;
        uint tintB = shaded ? memory.ReadU32(cpu.T7 + i + 4) : flatTint;
        uint tintC = shaded ? memory.ReadU32(cpu.T9 + i) : flatTint;
        uint tintD = shaded ? memory.ReadU32(cpu.T8 + i) : flatTint;

        var a = Vertex(memory, ring + 0x44, tintA, uv);
        var b = Vertex(memory, ring + 0x48, tintB, textured ? uv + 4 : 0);
        var c = Vertex(memory, ring, tintC, textured ? uv + 8 : 0);
        var d = Vertex(memory, ring + 4, tintD, textured ? uv + 12 : 0);
        var material = Material(memory, uv, textured, shaded);
        if (textured && (material.TPage & 0x180) == 0 && a.U != b.U &&
            a.V == b.V && c.V == d.V && c.V > a.V)
        {
            // The game reuses the sky table before the renderer drains its queue.
            uint row = cpu.T5 - cpu.T1 % 17;
            for (uint end = 0; end < 2; ++end)
            {
                uint tile = memory.ReadU8(row + EffectRules.DomeNeighbour(cpu.T1, end != 0));
                uint other = memory.ReadU32(cpu.S3 + 4 * tile);
                if (!ValidPanel(other)) continue;
                uint side = other + 4 * (1 - end);
                byte u = memory.ReadU8(side), v = memory.ReadU8(side + 9);
                if (memory.ReadU8(side + 8) != u || v - memory.ReadU8(side + 1) != c.V - a.V)
                    continue;
                SetEdge(ref material, (a.U < b.U) == (end == 0), EffectRules.DomeEdge(
                    material.TPage, material.Clut, memory.ReadU16(other + 6), memory.ReadU16(other + 2), u, v));
            }
            if (a.U == c.U && b.U == d.U)
            {
                material.DomeTop = RowEdge(cpu, memory, a.U, b.U, true, out material.DomeTopPage);
                material.DomeBottom = RowEdge(cpu, memory, a.U, b.U, false, out material.DomeBottomPage);
            }
        }
        QueueBackground(memory, memory.ReadU32(cpu.S0), new NativeDraw(a, b, c, d, material));
    }

    private static uint RowEdge(CpuContext cpu, IMemory memory, float u0, float u1, bool top, out byte page)
    {
        page = 0;
        int offset = EffectRules.DomeRowOffset(cpu.T1, top);
        if (offset == 0) return 0;
        uint tile = memory.ReadU8(unchecked(cpu.T5 + (uint)offset));
        uint other = memory.ReadU32(cpu.S3 + 4 * tile);
        if (!ValidPanel(other)) return 0;
        ushort otherPage = memory.ReadU16(other + 6);
        if ((otherPage & 0x180) != 0) return 0;
        uint row = other + (top ? 8u : 0u);
        byte u = memory.ReadU8(row), v = memory.ReadU8(row + 1), last = memory.ReadU8(row + 4);
        if (v != memory.ReadU8(row + 5) || System.Math.Abs(last - u) != System.MathF.Abs(u1 - u0)) return 0;
        if (u0 > u1) (u, last) = (last, u);
        page = (byte)(otherPage & 31);
        return EffectRules.DomeRowEdge(memory.ReadU16(other + 2), u, last, v);
    }

    public static void DrawHorizonPanel(CpuContext cpu, IMemory memory)
    {
        uint panel = cpu.S2, ring = panel + cpu.S6;
        uint first = panel + cpu.FP;
        uint order = memory.ReadU32(cpu.GP + 0x1334) + 0x20;
        bool clipRight = memory.ReadU8(order + cpu.S4) < 8;
        uint projected = cpu.SP + 0x38;
        uint uv = cpu.S1;
        uint Point(int i) => EffectRules.HorizonPoint(i, clipRight, ring, cpu.S3, projected);
        var a = Vertex(memory, Point(0), memory.ReadU32(first), uv);
        var b = Vertex(memory, Point(1), memory.ReadU32(first + 4), uv + 4);
        var c = Vertex(memory, Point(2), memory.ReadU32(first - 0x44), uv + 8);
        var d = Vertex(memory, Point(3), memory.ReadU32(panel + 0x80121ae8), uv + 12);
        var material = Material(memory, uv, textured: true, shaded: true);
        uint rowsA = 0, rowsB = 0;
        if (cpu.S4 < 16 && (material.TPage & 0x180) == 0x80 && a.V == b.V && c.V == d.V &&
            a.U == c.U && b.U == d.U && a.U != b.U)
        {
            for (int end = 0; end < 2; ++end)
            {
                bool next = clipRight == (end != 0);
                uint n = EffectRules.HorizonNeighbour(cpu.S4, next);
                uint direction = memory.ReadU8(order + n);
                if (direction >= 16) continue;
                uint other = memory.ReadU32(0x80121aa4 + 4 * n);
                if (!ValidPanel(other)) continue;
                uint side = other + 4 * EffectRules.HorizonSide(direction, next);
                uint page = memory.ReadU16(other + 6);
                if ((page & 0x180) != 0x80 || memory.ReadU16(other + 2) != material.Clut) continue;
                uint top = memory.ReadU8(side + 1);
                uint edge = memory.ReadU16(side + 8);
                if ((edge & 255) != memory.ReadU8(side) || !EffectRules.HorizonJoin(a.V, c.V, top, edge >> 8)) continue;
                if (end == 0) rowsA = (edge >> 8) - top;
                else rowsB = (edge >> 8) - top;
                SetEdge(ref material, (a.U < b.U) == (end == 0), EffectRules.HorizonEdge(page, edge));
            }
        }

        var topA = Vertex(memory, Point(2) - 0x44, 0, 0);
        var topB = Vertex(memory, Point(3) - 0x44, 0, 0);
        float fraction = 0;
        if ((material.HorizonLeft | material.HorizonRight) != 0 && c.V == d.V)
            fraction = clipRight ? CropFraction(a, c, topA) : CropFraction(b, d, topB);
        AlignColumn(ref a, c, topA, fraction);
        AlignColumn(ref b, d, topB, fraction);
        float dxA = EffectRules.HorizonMargin(rowsA, c.V - a.V, c.X, d.X);
        float dxB = EffectRules.HorizonMargin(rowsB, d.V - b.V, d.X, c.X);
        a.X += dxA; c.X += dxA;
        b.X += dxB; d.X += dxB;
        QueueBackground(memory, memory.ReadU32(0x1f800000), new NativeDraw(a, b, c, d, material));
    }

    private static bool ValidPanel(uint address)
    {
        uint physical = address & 0x1fffffff;
        return address != 0 && ((physical < 0x800000 && (physical & 0x1fffff) <= 0x1ffff0) ||
            physical is >= 0x1f800000 and <= 0x1f8003f0);
    }

    private static void SetEdge(ref PrimFlags material, bool minU, uint edge)
    {
        if (minU) material.HorizonLeft = edge;
        else material.HorizonRight = edge;
    }

    private static float CropFraction(in HleVertex cut, in HleVertex foot, in HleVertex top) =>
        cut.HasGteZ && foot.HasGteZ && top.HasGteZ
            ? EffectRules.HorizonFraction(foot.Y, top.Y, cut.Y, foot.V - cut.V) : 0;

    private static void AlignColumn(ref HleVertex cut, in HleVertex foot, in HleVertex top, float fraction)
    {
        float dy = top.Y - foot.Y;
        if (!top.HasGteZ || !foot.HasGteZ || !cut.HasGteZ || System.MathF.Abs(dy) < 1) return;
        float bottomQ = 1 / foot.Z, topQ = 1 / top.Z;
        float t = fraction > 0 ? EffectRules.HorizonProject(fraction, bottomQ, topQ) : (cut.Y - foot.Y) / dy;
        float q = bottomQ + t * (topQ - bottomQ);
        if (t < 0 || t > 1.01f || !(q > 0)) return;
        cut.X = foot.X + t * (top.X - foot.X);
        if (fraction > 0) cut.Y = foot.Y + t * dy;
        cut.Depth = cut.Z = 1 / q;
    }

    public static void DrawStar(CpuContext cpu, IMemory memory)
    {
        uint tint = memory.ReadU32(memory.ReadU32(cpu.GP + 0x1328) + 4 * cpu.A2);
        uint position = memory.ReadU32(cpu.SP + 0x20);
        var dot = new HleRect
        {
            X = (short)position, Y = (short)(position >> 16), W = 1, H = 1,
            R = (byte)tint, G = (byte)(tint >> 8), B = (byte)(tint >> 16)
        };
        // A2 is the index in the star catalogue, including the culled stars.
        // Preserve the same subpixel projection as the dome. The packed
        // coordinates are still needed by the original visibility test.
        if (PgxpMemory.TryProjected(cpu.SP + 0x20, position, out var p))
        {
            dot.X = p.X;
            dot.Y = p.Y;
        }
        var flags = new PrimFlags { LightKey = NativeEffects.StarKey(cpu.A2) };
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(0x1f800000) + 4 * cpu.S3, new NativeDraw(dot, flags, 0));
    }

    public static void SetSunBlend(CpuContext cpu, IMemory memory) =>
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(0x1f800000) + 4 * cpu.S0, new NativeDraw(0x120));

    private static void QueueBackground(IMemory memory, uint table, in NativeDraw draw) =>
        LibGpu.QueueNativeDraw(memory, table + 4 * memory.ReadU32(0x8013ea98) - 8, draw);

    private static PrimFlags Material(IMemory memory, uint uv, bool textured, bool shaded) => new()
    {
        Textured = textured, Gouraud = shaded,
        Clut = textured ? memory.ReadU16(uv + 2) : (ushort)0,
        TPage = textured ? memory.ReadU16(uv + 6) : (ushort)0
    };

    private static HleVertex Vertex(IMemory memory, uint address, uint tint, uint uv) =>
        NativeDrawBuilders.ProjectedVertex(memory, address, tint, uv == 0 ? (ushort)0 : memory.ReadU16(uv));
}
