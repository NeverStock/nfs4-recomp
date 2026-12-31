using System.Numerics;
using Nfs4Port;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;

internal static class RadarChecks
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }

    internal static void Run()
    {
        var near = HudRadar.For(1, 23, 48);
        var wide = HudRadar.For(2, 23, 48);
        Check(near != null && wide != null && near != wide && wide == HudRadar.For(0, 23, 48),
            "Incorrect radar zoom artwork");
        Check(HudRadar.For(1, 24, 48) == null && HudRadar.For(2, 23, 49) == null, "Unsupported radar shape");
        foreach (var atlas in new[] { near, wide })
        {
            var rgba = atlas.Rasterize();
            int size = atlas.CellSize;
            Check(rgba.Length == size * size * 4 && size >= 384, "Low-resolution radar");
            for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                int i = 4 * (y * size + x);
                byte alpha = rgba[i + 3];
                bool border = x < 2 || y < 2 || x >= size - 2 || y >= size - 2;
                Check(border == (alpha == 0), "Radar gutter or interior gap");
                Check(rgba[i] <= alpha && rgba[i + 1] <= alpha && rgba[i + 2] <= alpha,
                    "Radar must be premultiplied");
            }
            byte Green(float dx, float dy)
            {
                int x = (int)((23 - dx) * (size - 4) / 23);
                int y = (int)((24 + dy) * (size - 4) / 48);
                return rgba[4 * ((y + 2) * size + x + 2) + 1];
            }
            Check(Green(.1f, -2) > 200 && Green(.1f, 2) < 100, "Radar heading is missing or inverted");
            Check((Green(6, 8) > 55) == (atlas == wide) && (Green(7.2f, 9.6f) > 55) == (atlas == near)
                && Green(12, 16) > 80, "Incorrect range rings");
        }

        PrimFlags large = default, small = default;
        HudArt.Apply(ref large, 121);
        HudArt.Apply(ref small, 122);
        Check(large.Atlas != null && small.Atlas != null && large.Cell != small.Cell, "Car markers");

        var ram = new PSMemory();
        const uint player = 0x80010000, target = 0x80011000;
        ram.WriteU32(0x80110570 + 0x110, player);
        ram.WriteU32(player + 0xf0, 65536);
        ram.WriteU32(player + 0x110, 65536);
        ram.WriteU32(player + 0xa0, 1000 << 16);
        ram.WriteU32(target + 0xa0, (1008 << 16) + 32768);
        ram.WriteU32(target + 0xa8, 5 << 16);
        var projection = HudRadar.Projection.Read(ram, 1, false);
        Check(projection.Project(ram, target, 1) == new Vector2(31.5f, 21.5f) &&
            projection.Project(ram, target, 2) == new Vector2(25.125f, 23.375f), "Radar zoom or rounding");
        Check(HudRadar.Projection.Read(ram, 1, true).Project(ram, target, 1) == new Vector2(14.5f, 21.5f),
            "Mirrored radar");
        ram.WriteU32(player + 0xf0, 0);
        ram.WriteU32(player + 0x110, 0);
        ram.WriteU32(player + 0x108, 65536);
        ram.WriteU32(player + 0xf8, unchecked((uint)-65536));
        Check(HudRadar.Projection.Read(ram, 1, false).Project(ram, target, 1) == new Vector2(18, 19.75f),
            "Radar rotation");
        Check(HudRadar.Projection.Read(ram, 0, false).Project(ram, target, 1) == null, "Missing radar car");
        Vector2[] points = [new(10.75f, 22.5f)];
        Check(HudMap.Marker(points, 0, false) == points[0] && HudMap.Marker(points, 0, true) == new Vector2(34.25f, 22.5f)
            && HudMap.Marker(points, -1, true) == null && HudMap.Marker(points, 1, false) == null,
            "Course marker projection or bounds");
        Console.WriteLine("Verified radar ranges, heading, rotation, subpixel markers, split-screen and mirrored courses.");
    }
}
