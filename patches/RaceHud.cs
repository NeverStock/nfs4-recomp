using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using System.Numerics;

namespace Nfs4Port;

internal static class RaceHud
{
    private const uint RamMask = 0x1fffff;
    private static uint sprites, flatPanels, shadedPanels;
    private static bool split, police;
    private static uint rangeStart;
    private static readonly List<(uint Start, uint End, int Side)> dynamicGroups = new(8);

    public static int NativeAnchor { get; private set; }

    public static void BeginHud()
    {
        NativeAnchor = 0;
        dynamicGroups.Clear();
    }

    public static void SetNativeAnchor(int side) => NativeAnchor = side;

    public static void BeginGroup(IMemory m) => rangeStart = m.ReadU32(0x1f800004) & RamMask;
    public static void EndGroup(IMemory m, int side)
    {
        NativeAnchor = 0;
        uint end = m.ReadU32(0x1f800004) & RamMask;
        if (rangeStart < end) dynamicGroups.Add((rangeStart, end, side));
    }

    public static void SelectView(CpuContext c, IMemory m, uint view)
    {
        split = m.ReadU32(0x8011486c) > 1;
        for (uint player = 0; player < (split ? 2u : 1u); player++)
        {
            uint slot = 4 * player;
            if (view == m.ReadU32(c.GP + 0x13fc + slot) ||
                (split && view == m.ReadU32(c.GP + 0x1404 + slot)))
            {
                Display.HudAnchor = 1; // The map/radar has a separate, clipped view.
                return;
            }
            if (view != m.ReadU32(c.GP + 0x13f4 + slot)) continue;
            sprites = m.ReadU32(c.GP + 0x18d4 + slot) & RamMask;
            SetInstrumentInset(m, sprites);
            if (Display.RaceAspect <= GpuHle.BaseAspect) return;
            flatPanels = (0x13f758 + player * 7 * 24);
            shadedPanels = (0x13fa38 + player * 4 * 36);
            police = m.ReadU32(c.GP + 0x13e0) != 0;
            Display.HudPacketAnchor = PacketSide;
            return;
        }
    }

    private static void SetInstrumentInset(IMemory m, uint spriteArray)
    {
        var inset = InstrumentInset(m, spriteArray);
        if (inset != default) Display.HudInset = (spriteArray + 24, inset);
    }

    internal static Vector4 InstrumentInset(IMemory m, uint spriteArray)
    {
        if (spriteArray == 0) return default;
        uint gauge = spriteArray + 20, digit = spriteArray + 41 * 20;
        // R, N and the six gear sprites all occupy the same rectangular socket.
        int x = (short)m.ReadU16(digit + 8) - (short)m.ReadU16(gauge + 8);
        int y = (short)m.ReadU16(digit + 10) - (short)m.ReadU16(gauge + 10);
        int w = m.ReadU16(digit + 16), h = m.ReadU16(digit + 18);
        if (w == 0 || h == 0 || x < 1 || y < 1 ||
            x + w >= m.ReadU16(gauge + 16) || y + h >= m.ReadU16(gauge + 18)) return default;
        x += m.ReadU8(gauge + 12);
        y += m.ReadU8(gauge + 13);
        return new(x, y, x + w, y + h);
    }

    internal static int ClockSide(bool splitScreen, bool pursuit) => pursuit ? -1 : splitScreen ? 0 : 1;

    internal static int SpriteSide(uint id, bool splitScreen, bool pursuit) => id switch
    {
        0 or (>= 4 and <= 9) or (>= 12 and <= 29) => -1,
        10 or 11 or (>= 30 and <= 36) => ClockSide(splitScreen, pursuit),
        (>= 37 and <= 40) or (>= 63 and <= 70) => 1,
        1 or (>= 41 and <= 50) => splitScreen ? 1 : 0,
        _ => 0
    };

    private static int PacketSide(uint command)
    {
        uint packet = (command - 4) & RamMask;
        int splitTimeSide = ClockSide(split, police);
        if (packet - sprites < 0x47 * 20) return SpriteSide((packet - sprites) / 20, split, police);
        if (packet - flatPanels < 4 * 24) return (packet - flatPanels) / 24 == 3 ? splitTimeSide : -1;
        if (packet - shadedPanels < 4 * 36) return (packet - shadedPanels) / 36 == 2 ? splitTimeSide : -1;
        foreach (var group in dynamicGroups)
            if (packet >= group.Start && packet < group.End) return group.Side;
        return 0;
    }
}
