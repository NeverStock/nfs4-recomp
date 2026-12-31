using System.Numerics;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

// Both DrawShape and ScaleShape receive the live 32-byte FE descriptors.
// Keep the game's geometry, tint, fade, mirroring and draw order.
internal static class MenuArt
{
    internal const uint ScreenShapes = 0x80051c54;
    private const int Cell = MenuFont.Cell, Span = Cell - 4;
    private enum Tile
    {
        Left, Right, Up, Down, SlimLeft, SlimRight,
        Dot, Spark, Focus, Tick, RailLeft, Rail,
        RailRight, Notch, BlueLeft, Blue, BlueRight, Cutout,
        CutoutTop, CutoutBottom, FrameLeft, FrameRight, OpenRight, Panel,
        TopLeft, TopRight, BottomLeft, BottomRight, Highlight, Tail,
        None
    }
    internal static readonly GlyphAtlas Atlas = new(6, 5, Cell, Rasterize);

    internal static void Apply(IMemory memory, uint shape, ref PrimFlags material)
    {
        if (!HudArt.Enabled || material.Atlas != null || shape == 0) return;

        // The front end loads the first 59 ZPERM entries. The D-pad and
        // action buttons in this table are handled by ButtonPrompts.
        uint table = memory.ReadU32(ButtonPrompts.HelpShapes);
        uint offset = shape - table;
        Tile tile;
        if (table != 0 && offset < 59 * 32 && offset % 32 == 0)
        {
            tile = (offset / 32) switch
            {
                1 => Tile.RailLeft, 2 => Tile.Rail, 3 => Tile.Notch, 4 => Tile.RailRight,
                5 => Tile.BlueLeft, 6 => Tile.Blue, 7 => Tile.BlueRight,
                8 or 10 => Tile.Left, 9 or 11 => Tile.Right,
                21 => Tile.Dot,
                30 or 33 => Tile.Cutout, 31 => Tile.CutoutTop, 32 => Tile.CutoutBottom,
                38 => Tile.Spark,
                39 or 48 => Tile.FrameLeft, 40 or 49 => Tile.FrameRight, 50 => Tile.OpenRight,
                41 => Tile.Panel, 42 => Tile.TopLeft, 43 => Tile.TopRight,
                44 => Tile.BottomLeft, 45 => Tile.BottomRight,
                46 => Tile.SlimLeft, 47 => Tile.SlimRight,
                51 => Tile.Highlight, 52 => Tile.Tail,
                57 => Tile.Up, 58 => Tile.Down,
                _ => Tile.None
            };
        }
        else
        {
            // The second table changes with the screen. Check both the
            // index and sprite dimensions to exclude unrelated textures.
            table = memory.ReadU32(ScreenShapes);
            offset = shape - table;
            if (table == 0 || offset > 271 * 32 || offset % 32 != 0) return;
            tile = (offset / 32, memory.ReadU16(shape + 16), memory.ReadU16(shape + 18)) switch
            {
                (0 or 56, 6, 12) => Tile.Focus,     // Audio, display, pink slips
                (39 or 40, 3, 5) => Tile.Tick,      // Records and tournament standings
                (270, 7, 6) => Tile.Up,             // Main menu scroll controls
                (271, 7, 6) => Tile.Down,
                _ => Tile.None
            };
        }
        if (tile == Tile.None) return;
        material.Atlas = Atlas;
        material.Cell = (int)tile;
    }

    internal static bool Pause(ref PrimFlags material, int id)
    {
        if (!HudArt.Enabled || material.Atlas != null) return false;
        if (id is not (18 or 19)) return HudExtras.Apply(ref material, id);
        material.Atlas = Atlas;
        material.Cell = (int)(id == 18 ? Tile.SlimLeft : Tile.SlimRight);
        return true;
    }

    private static float Clamp(float x) => Math.Clamp(x, 0f, 1f);
    private static float Cover(float distance) => Clamp(.5f + distance * Span);
    private static Vector4 Gray(float value, float alpha = 1f) => new(value, value, value, alpha);

    private static Vector4 Sample(Tile tile, float x, float y)
    {
        float dx = MathF.Abs(2 * x - 1), dy = MathF.Abs(2 * y - 1);
        switch (tile)
        {
            case Tile.Left or Tile.Right or Tile.SlimLeft or Tile.SlimRight or Tile.Up or Tile.Down:
                float along = tile switch
                {
                    Tile.Left or Tile.SlimLeft => x, Tile.Up => y, Tile.Down => 1 - y, _ => 1 - x
                };
                float across = tile is Tile.Up or Tile.Down ? dx : dy;
                float value = tile is Tile.SlimLeft or Tile.SlimRight ? .52f : .60f;
                return Gray(value, Cover((along - across) * .4472f));
            case Tile.Dot:
                return Gray(.52f, Cover(.47f - .5f * float.Hypot(dx, dy)));
            case Tile.Spark:
                return Gray(.98f, Clamp(1.3f - 1.45f * (dx + dy)));
            case Tile.Focus:
                float light = Clamp(1.18f - dx * 1.12f - dy * dy * .68f);
                return new(.62f * light, .62f * light, 0, Cover(.5f - .5f * float.Hypot(dx, MathF.Max(0, dy * 2 - 1))));
            case Tile.Tick:
                return Gray(.34f + .15f * x);
            case Tile.Notch:
                return Gray(.085f + .08f * dy, Cover(.54f - x));
            case Tile.RailLeft or Tile.Rail or Tile.RailRight or Tile.BlueLeft or Tile.Blue or Tile.BlueRight:
                float end = tile switch
                {
                    Tile.RailLeft or Tile.BlueLeft => x, Tile.RailRight or Tile.BlueRight => 1 - x, _ => 1
                };
                float edge = float.Hypot(MathF.Max(0, 1 - 4 * end), dy);
                float alpha = Cover(.5f - .5f * edge);
                float bevel = Clamp(edge * 3 - 2);
                return tile is Tile.BlueLeft or Tile.Blue or Tile.BlueRight
                    ? new(.03f * bevel, .09f * bevel, .22f + .19f * bevel, alpha)
                    : Gray(.17f + .17f * y + .10f * bevel, alpha);
            // Index zero is dark ink in these palettes. The transparent
            // texels are outside the rounded ends of the scrolling labels.
            case Tile.Cutout or Tile.CutoutTop or Tile.CutoutBottom:
                float height = tile == Tile.CutoutTop ? 1 - y : tile == Tile.CutoutBottom ? y : dy;
                return Gray(0, Cover(1 - float.Hypot(x, height)));
            case Tile.FrameLeft or Tile.FrameRight or Tile.OpenRight:
                // The right edge is straight above the midpoint. One
                // version joins the preceding item without a top rule.
                float radius = tile == Tile.FrameLeft ? float.Hypot(1 - x, dy)
                    : y >= .5f ? float.Hypot(x, dy) : tile == Tile.OpenRight ? x : MathF.Max(x, dy);
                return Gray(.52f * Cover(radius - .85f), Cover(1 - radius));
            case Tile.Highlight:
                return Gray(.52f * Clamp((1 - float.Hypot(x, dy)) * 8));
            case Tile.Tail:
                return Gray(.52f * Clamp(1 + (1 - float.Hypot(1 - x, MathF.Max(0, y * 2 - 1))) * 8));
            default:
                // Popup ends come as both whole and split semicircles.
                float u = tile is Tile.TopRight or Tile.BottomRight ? x : 1 - x;
                float v = tile switch
                {
                    Tile.TopLeft or Tile.TopRight => y * .5f,
                    Tile.BottomLeft or Tile.BottomRight => .5f + y * .5f,
                    _ => y
                };
                float r = float.Hypot(u, 2 * v - 1);
                float rim = Clamp(1 - MathF.Abs(r - .92f) * 10) * (.22f + .35f * v);
                return new(.055f * rim, .225f * rim, rim, Cover(1 - r));
        }
    }

    private static byte[] Rasterize() => Rasterize(Atlas, static (i, x, y) => Sample((Tile)i, x, y));

    internal static byte[] Rasterize(GlyphAtlas atlas, Func<int, float, float, Vector4> sample)
    {
        int width = atlas.Columns * Cell;
        var pixels = new byte[width * atlas.Rows * Cell * 4];
        for (int i = 0; i < atlas.Columns * atlas.Rows; i++)
        for (int y = 0; y < Span; y++)
        for (int x = 0; x < Span; x++)
        {
            Vector4 color = sample(i, (x + .5f) / Span, (y + .5f) / Span);
            int p = 4 * ((i / atlas.Columns * Cell + y + 2) * width + i % atlas.Columns * Cell + x + 2);
            float a = 255 * color.W;
            pixels[p] = (byte)(color.X * a + .5f);
            pixels[p + 1] = (byte)(color.Y * a + .5f);
            pixels[p + 2] = (byte)(color.Z * a + .5f);
            pixels[p + 3] = (byte)(a + .5f);
        }
        return pixels;
    }
}
