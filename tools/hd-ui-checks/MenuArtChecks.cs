using Nfs4Port;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;

internal static class MenuArtChecks
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }

    private static (double X, double Y)[] VerifyAtlas(GlyphAtlas atlas)
    {
        byte[] pixels = atlas.Rasterize();
        int size = atlas.CellSize, width = size * atlas.Columns;
        var centers = new (double X, double Y)[atlas.Columns * atlas.Rows];
        Check(pixels.Length == width * size * atlas.Rows * 4, "Invalid UI atlas size");
        for (int i = 0; i < centers.Length; i++)
        {
            double sum = 0, sumX = 0, sumY = 0;
            for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
            {
                int p = 4 * ((i / atlas.Columns * size + y) * width + i % atlas.Columns * size + x);
                int alpha = pixels[p + 3];
                if (x < 2 || y < 2 || x >= size - 2 || y >= size - 2)
                    Check(alpha == 0, "UI art leaked into a neighboring cell");
                Check(pixels[p] <= alpha && pixels[p + 1] <= alpha && pixels[p + 2] <= alpha,
                    "UI artwork must use premultiplied alpha");
                sum += alpha;
                sumX += alpha * (x + .5);
                sumY += alpha * (y + .5);
            }
            Check(sum > 0, $"Blank UI tile {i}");
            centers[i] = (sumX / sum / size, sumY / sum / size);
        }
        return centers;
    }

    // The seven independently queued sprites meet edge to edge. A valid
    // control silhouette alone does not guarantee that the strip survived.
    private static void Replay(PSMemory memory)
    {
        var atlas = HudExtras.Atlas;
        var pixels = atlas.Rasterize();
        int size = atlas.CellSize;
        int Alpha(int cell, float x, float y)
        {
            int u = cell % atlas.Columns * size + 2 + (int)((size - 4) * x);
            int v = cell / atlas.Columns * size + 2 + (int)((size - 4) * y);
            return pixels[4 * (v * size * atlas.Columns + u) + 3];
        }
        int Copy(uint slot, int id, ushort width, ushort height)
        {
            uint address = HudArt.Templates + (uint)id * 20;
            uint uv = 0x24070000u + (uint)id;
            memory.WriteU32(address, uv);
            memory.WriteU16(address + 16, width);
            memory.WriteU16(address + 18, height);
            PrimFlags flags = default;
            HudArt.Element(memory, slot, uv, width, height, ref flags);
            Check(flags.Atlas == atlas, $"Replay slot {slot} missed template {id}");
            return flags.Cell;
        }

        foreach (var (slot, id, w, h) in new (uint, int, ushort, ushort)[] {
            (55,111,18,10), (51,108,19,10), (52,109,21,10), (52,110,21,10), (53,63,16,9),
            (56,114,35,12), (56,115,35,12), (56,117,35,12), (56,116,35,12)
        })
        {
            int cell = Copy(slot, id, w, h);
            for (float x = .5f; x < w; x++)
                Check(Alpha(cell, x / w, 3f / h) >= 120, $"Broken replay strip in template {id}");
            if (slot == 56)
                Check(Alpha(cell, .95f, .82f) == 0 && Alpha(cell, .95f, .25f) is >= 120 and <= 135,
                    $"Incorrect speed backing in template {id}");
        }
        int camera = Copy(54, 0, 31, 19);
        Check(Alpha(camera, .02f, 10f / 19) >= 120 && Alpha(camera, .95f, .98f) == 0 &&
            Alpha(camera, .54f, 13f / 19) == 0, "Camera blocked its counter or lost its backing");
        for (int id = 2; id <= 13; id++)
            Check(Alpha(Copy(57, id, 17, 5), .5f, .5f) >= 128, $"Missing camera number {id - 1}");
    }

    internal static void Run()
    {
        var memory = new PSMemory();
        const uint permanent = 0x80091400, screen = 0x800a0000;
        memory.WriteU32(ButtonPrompts.HelpShapes, permanent);
        memory.WriteU32(MenuArt.ScreenShapes, screen);
        var centers = VerifyAtlas(MenuArt.Atlas);

        int Cell(uint address)
        {
            PrimFlags flags = new() { Gouraud = true, SemiTrans = true, Clut = 318 };
            MenuArt.Apply(memory, address, ref flags);
            Check(flags.Gouraud && flags.SemiTrans && flags.Clut == 318, "Menu material changed");
            return flags.Atlas == MenuArt.Atlas ? flags.Cell : -1;
        }
        int Global(int id) => Cell(permanent + (uint)id * 32);
        int Local(int id, ushort w, ushort h)
        {
            uint address = screen + (uint)id * 32;
            memory.WriteU16(address + 16, w);
            memory.WriteU16(address + 18, h);
            return Cell(address);
        }

        foreach (int id in new[] { 8, 10, 46 })
            Check(centers[Global(id)].X > .6 && centers[Global(id + 1)].X < .4, $"Selector {id} orientation");
        Check(centers[Global(57)].Y > .6 && centers[Global(58)].Y < .4, "List scroll orientation");
        Check(Local(270, 7, 6) == Global(57) && Local(271, 7, 6) == Global(58), "Main menu scroll arrows");
        Check(Local(0, 6, 12) >= 0 && Local(56, 6, 12) >= 0 && Local(39, 3, 5) >= 0 &&
            Local(40, 3, 5) >= 0, "Options or standings markers");
        foreach (int id in Enumerable.Range(1, 7).Concat([21, 30, 31, 32, 33]).Concat(Enumerable.Range(38, 15)))
            Check(Global(id) >= 0, $"Menu decoration {id}");
        // Scrolling labels need a dark center and transparent corners.
        foreach (int id in new[] { 30, 31, 32, 33, 40, 43, 45, 49, 50 })
            Check(centers[Global(id)].X < .48, $"Right menu cap {id} is inverted");
        foreach (int id in new[] { 39, 41, 42, 44, 48 })
            Check(centers[Global(id)].X > .52, $"Left menu cap {id} is inverted");
        Check(Global(12) < 0 && Global(26) < 0 && Global(59) < 0 && Cell(permanent + 257) < 0 &&
            Local(8, 14, 7) < 0 && Local(270, 7, 9) < 0, "Unrelated menu shape replaced");

        PrimFlags left = default, right = default;
        HudArt.Apply(ref left, 18);
        HudArt.Apply(ref right, 19);
        Check(left.Atlas == MenuArt.Atlas && left.Cell == Global(46) && right.Atlas == left.Atlas &&
            right.Cell == Global(47), "Pause menu arrows");
        var prompt = new PrimFlags { Atlas = MenuFont.Atlas, Cell = 3 };
        MenuArt.Apply(memory, permanent + 32 * 8, ref prompt);
        Check(prompt.Atlas == MenuFont.Atlas && prompt.Cell == 3, "Device prompt was overwritten");

        Replay(memory);
        var extras = VerifyAtlas(HudExtras.Atlas);
        var seen = new HashSet<int>();
        foreach (int id in Enumerable.Range(0, 14).Concat(Enumerable.Range(36, 8))
            .Concat(Enumerable.Range(63, 8)).Concat([77, 80, 84, 90, 95, 97, 98, 104, 106])
            .Concat(Enumerable.Range(108, 4)).Concat(Enumerable.Range(114, 4)).Concat(Enumerable.Range(123, 5)))
        {
            PrimFlags flags = default;
            HudArt.Apply(ref flags, id);
            Check(flags.Atlas == HudExtras.Atlas && (uint)flags.Cell < extras.Length, $"Missing HUD tile {id}");
            seen.Add(flags.Cell);
        }
        Check(seen.Count == extras.Length, "Unreachable replay or pause artwork");
        Check(extras[33].X > extras[36].X && extras[34].X > extras[35].X, "Playback speed fractions");
        Check(extras[37].X < .5 && extras[38].X > .5, "Slider cap orientation");

        var labels = VerifyAtlas(HudLabels.Atlas);
        var labelCells = new HashSet<int>();
        foreach (int id in Enumerable.Range(72, 33).Concat(Enumerable.Range(132, 43)))
        {
            if (id is 77 or 80 or 84 or 90 or 95 or 97 or 98 or 104)
            {
                Check(HudLabels.Index(id) < 0, $"Warning slot {id} used as an accent");
                continue;
            }
            PrimFlags label = default;
            HudArt.Apply(ref label, id);
            Check(label.Atlas == HudLabels.Atlas && (uint)label.Cell < labels.Length, $"Missing HUD letter {id}");
            labelCells.Add(label.Cell);
        }
        Check(labelCells.Count == labels.Length && HudLabels.Index(79) == HudLabels.Index(103),
            "Missing accent or duplicate ringed A");
        Check(HudLabels.Index(171) == HudLabels.Index(132) && HudLabels.Index(172) == HudLabels.Index(133)
            && HudLabels.Index(175) < 0, "Controller caption range");

        bool modern = GlCore.ModernInterface;
        try
        {
            GlCore.ModernInterface = false;
            PrimFlags classic = default;
            Check(Global(8) < 0 && Local(270, 7, 6) < 0 && !MenuArt.Pause(ref classic, 18) &&
                !MenuArt.Pause(ref classic, 109), "Classic art replaced");
        }
        finally { GlCore.ModernInterface = modern; }
        memory.WriteU32(ButtonPrompts.HelpShapes, permanent + 0x1000);
        Check(Global(8) < 0 && Cell(permanent + 0x1000 + 8 * 32) >= 0, "Stale arrow after menu reload");
        Console.WriteLine("Verified HD menu selectors, scrolling, frames, indicators and pause controls.");
    }
}
