using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Sdk;

namespace Nfs4Port;

internal static class NativeHudElements
{
    private const uint CurrentLayer = 0x1f800000;

    public static bool TryDefineSprite(CpuContext cpu, IMemory memory)
    {
        uint element = cpu.A0;
        if (!InSpriteArray(element, memory.ReadU32(cpu.GP + 0x18d4)) &&
            !InSpriteArray(element, memory.ReadU32(cpu.GP + 0x18d8))) return false;

        uint shape = HudArt.Templates + cpu.A1 * 20;
        memory.WriteU32(element + 4, memory.ReadU32(cpu.SP + 0x10) & 0x01ffffff);
        memory.WriteU32(element + 8, (cpu.A3 << 16) | cpu.A2);
        memory.WriteU32(element + 12, memory.ReadU32(shape));
        uint width = unchecked((uint)(short)memory.ReadU16(shape + 16));
        uint height = memory.ReadU16(shape + 18);
        memory.WriteU32(element + 16, (height << 16) | width);
        cpu.V0 = (height << 16) | width;
        cpu.V1 = width;
        return true;
    }

    public static void DefinePanel(CpuContext cpu, IMemory memory, bool shaded)
    {
        uint element = cpu.A0, sp = cpu.SP;
        uint left = cpu.A2, top = cpu.A3 << 16;
        uint right = left + memory.ReadU32(sp + 0x10);
        uint bottom = (cpu.A3 + memory.ReadU32(sp + 0x14)) << 16;
        uint tint = memory.ReadU32(sp + 0x18) & 0xffffff;
        if (cpu.A1 != 0) tint |= 0x02000000;
        memory.WriteU32(element + 4, tint);
        memory.WriteU32(element + 8, left | top);
        if (shaded)
        {
            memory.WriteU32(element + 12, memory.ReadU32(sp + 0x1c));
            memory.WriteU32(element + 20, memory.ReadU32(sp + 0x20));
            memory.WriteU32(element + 28, memory.ReadU32(sp + 0x24));
            memory.WriteU32(element + 16, right | top);
            memory.WriteU32(element + 24, left | bottom);
            memory.WriteU32(element + 32, right | bottom);
        }
        else
        {
            memory.WriteU32(element + 12, right | top);
            memory.WriteU32(element + 16, left | bottom);
            memory.WriteU32(element + 20, right | bottom);
        }
        cpu.V0 = right | top;
        cpu.V1 = left | top;
    }

    private static bool InSpriteArray(uint element, uint start) => start != 0 && element - start < 0x80c;

    public static void Sprite(CpuContext cpu, IMemory memory, uint element)
    {
        uint firstPlayer = memory.ReadU32(cpu.GP + 0x18d4);
        uint secondPlayer = memory.ReadU32(cpu.GP + 0x18d8);
        uint sprites = InSpriteArray(element, firstPlayer) ? firstPlayer : secondPlayer;
        uint index = (element - sprites) / 20;
        bool split = memory.ReadU32(0x8011486c) > 1;
        bool police = memory.ReadU32(cpu.GP + 0x13e0) != 0;
        uint tint = memory.ReadU32(element + 4);
        uint uv = memory.ReadU32(element + 12);
        var position = Point(memory, element + 8, tint);
        var rect = new HleRect
        {
            X = position.X, Y = position.Y, R = position.R, G = position.G, B = position.B,
            W = memory.ReadU16(element + 16) & 1023, H = memory.ReadU16(element + 18) & 511,
            U = (byte)uv, V = (byte)(uv >> 8)
        };
        var material = new PrimFlags
        {
            Textured = true, SemiTrans = true, RawTexture = (tint & 0x01000000) != 0,
            Clut = (ushort)(uv >> 16), InsetBounds = index == 1 ? RaceHud.InstrumentInset(memory, sprites) : default
        };
        if (HudArt.Enabled) HudArt.Element(memory, index, uv, rect.W, rect.H, ref material);
        Queue(memory, new NativeDraw(rect, material, RaceHud.SpriteSide(index, split, police)));
    }

    public static void Panel(CpuContext cpu, IMemory memory, uint element, bool shaded, bool clock)
    {
        uint tint = memory.ReadU32(element + 4);
        uint stride = shaded ? 8u : 4u;
        int side = clock ? RaceHud.ClockSide(memory.ReadU32(0x8011486c) > 1,
            memory.ReadU32(cpu.GP + 0x13e0) != 0) : -1;
        var material = new PrimFlags { Gouraud = shaded, SemiTrans = (tint & 0x02000000) != 0 };
        Queue(memory, new NativeDraw(
            Point(memory, element + 8, tint),
            Point(memory, element + 8 + stride, shaded ? memory.ReadU32(element + 12) : tint),
            Point(memory, element + 8 + stride * 2, shaded ? memory.ReadU32(element + 20) : tint),
            Point(memory, element + 8 + stride * 3, shaded ? memory.ReadU32(element + 28) : tint),
            material, side));
    }

    public static void TexturePage(IMemory memory, ushort page) => Queue(memory, new NativeDraw(page));

    private static HleVertex Point(IMemory memory, uint address, uint tint)
    {
        uint xy = memory.ReadU32(address);
        return NativeDrawBuilders.Vertex((short)xy, (short)(xy >> 16), tint);
    }

    private static void Queue(IMemory memory, in NativeDraw draw)
    {
        if (!NativeHudViews.TryRecord(draw)) LibGpu.QueueNativeDraw(memory, memory.ReadU32(CurrentLayer), draw);
    }
}
