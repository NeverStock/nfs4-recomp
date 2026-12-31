using System.Numerics;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

// Race commands reference the same template table from three places. A
// template may be drawn directly, copied into a player slot or used by a quad.
internal static class HudArt
{
    internal const uint Templates = 0x80111f5c;
    internal static bool Enabled => GlCore.SmoothInterface && GlCore.HdInterface;
    private const int Cell = 148, Columns = 8;
    private const int Gear = 10, Kmh = 18, Mph = 19, Frame = 20, Slash = 21,
        Clock = 22, Lap = 23, Plus = 24, Minus = 25, Player = 26, Opponent = 27,
        Corner = 28, Light = 32, Bar = 34, Position = 35;
    internal static readonly GlyphAtlas Atlas = new(Columns, 5, Cell, Rasterize);

    internal static int Template(uint descriptor)
    {
        uint offset = descriptor - Templates;
        return offset < 175 * 20 && offset % 20 == 0 ? (int)(offset / 20) : -1;
    }

    internal static void Apply(ref PrimFlags material, int id)
    {
        if (MenuArt.Pause(ref material, id)) return;
        int label = HudLabels.Index(id);
        if (label >= 0)
        {
            material.Atlas = HudLabels.Atlas;
            material.Cell = label;
            return;
        }
        int cell = id switch
        {
            >= 14 and <= 17 => Corner + id - 14,
            20 or 21 or 22 or 24 or 25 => Bar,
            26 => Kmh, 27 => Mph,
            >= 28 and <= 35 => Gear + id - 28,
            >= 44 and <= 53 => id - 44,
            >= 54 and <= 59 => id - 53,
            60 or 61 => Light + id - 60,
            62 => Position, 71 => Slash,
            105 => Clock, 107 => Lap,
            118 => Plus, 119 => Minus,
            121 => Player, 122 => Opponent,
            128 => Frame,
            _ => -1
        };
        if (cell < 0) return;
        material.Atlas = Atlas;
        material.Cell = cell;
    }

    // A lap can become a split or best time by copying the packed UV and
    // palette. Use live descriptors for changing digits and both players.
    internal static void Element(IMemory memory, uint slot, uint uv, int w, int h, ref PrimFlags material)
    {
        if (slot is >= 12 and <= 36)
        {
            int code = (w, h) switch
            {
                (3, 5) => ':', (2, 3) => '.', (11, 11) when slot == 21 => '/',
                (10, 9) => TimerDigit(memory, uv),
                _ => -1
            };
            material.FontGlyph = code >= 0 || (w == 10 && h == 9);
            material.Cell = MenuFont.Index(code, 3);
            if (material.Cell >= 0) material.Atlas = MenuFont.Atlas;
            return;
        }
        int id = slot switch
        {
            0 => 77, 1 => 128,
            4 or 6 or 8 => Match(memory, uv, 105, 107),
            5 or 7 or 9 or 11 => Match(memory, uv, 123, 127),
            10 => Match(memory, uv, 118, 119),
            37 => Match(memory, uv, 44, 53),
            38 => 71,
            39 => Match(memory, uv, 54, 59),
            40 => 62,
            >= 41 and <= 48 => (int)slot - 13,
            49 => 26, 50 => 27,
            // Replay commands are copied into fixed sprite slots. The
            // play/pause button, camera and playback rate change in place.
            51 or 52 or 55 => Match(memory, uv, 108, 111),
            53 => 63, 54 => 0,
            56 => Match(memory, uv, 114, 117),
            57 => Match(memory, uv, 1, 13),
            >= 63 and <= 66 => (int)slot - 49,
            67 or 68 => Match(memory, uv, 20, 22), 69 or 70 => Match(memory, uv, 24, 25),
            _ => -1
        };
        if (id < 0) return;
        uint shape = Templates + 20u * (uint)id;
        if (memory.ReadU32(shape) == uv && memory.ReadU16(shape + 16) == w && memory.ReadU16(shape + 18) == h)
            Apply(ref material, id);
    }

    private static int Match(IMemory m, uint uv, int first, int last)
    {
        for (int i = first; i <= last; i++)
            if (m.ReadU32(Templates + 20u * (uint)i) == uv) return i;
        return -1;
    }

    private static int TimerDigit(IMemory memory, uint uv)
    {
        for (int n = 0; n < 10; n++)
            if (memory.ReadU32(0x80111f34u + (uint)n * 4) == uv) return '0' + n;
        return -1;
    }

    // Broad, slanted numerals with a dark keyline. These are deliberately
    // distinct from the lighter stopwatch and the upright tachometer scale.
    // Pairs are percentages of the face box. A negative pair closes a loop.
    private static ReadOnlySpan<int> Figure(int n) => n switch
    {
        0 => [18,0,82,0,100,16,100,84,82,100,18,100,0,84,0,16,-1,-1,
              39,16,61,16,68,24,68,76,61,84,39,84,32,76,32,24],
        1 => [0,20,41,0,100,0,100,100,38,100,38,34,0,43],
        2 => [0,28,0,15,16,0,83,0,100,16,100,34,42,83,100,83,100,100,0,100,0,83,
              66,27,66,21,61,16,39,16,33,22,33,28],
        3 => [0,0,83,0,100,16,100,36,86,49,100,62,100,83,83,100,0,100,0,83,60,83,67,76,
              67,64,60,57,23,57,23,41,60,41,67,34,67,23,60,16,0,16],
        4 => [0,57,46,0,87,0,87,57,100,57,100,74,87,74,87,100,54,100,54,74,0,74,-1,-1,
              20,57,54,57,54,15],
        5 => [0,0,99,0,99,16,34,16,34,38,83,38,100,54,100,84,83,100,0,100,0,83,59,83,
              66,76,66,62,59,55,15,55,0,42],
        6 => [18,0,98,0,98,16,40,16,33,23,33,39,83,39,100,55,100,84,83,100,17,100,0,84,0,16,
              -1,-1,33,55,59,55,67,62,67,76,60,84,40,84,33,76],
        7 => [0,0,100,0,100,17,49,100,11,100,65,17,0,17],
        8 => [17,0,83,0,100,16,100,37,88,49,100,61,100,84,83,100,17,100,0,84,0,61,12,49,0,37,0,16,
              -1,-1,40,16,60,16,67,23,67,34,60,41,40,41,33,34,33,23,
              -1,-1,40,57,60,57,67,64,67,77,60,84,40,84,33,77,33,64],
        9 => [17,0,83,0,100,16,100,84,82,100,2,100,2,84,60,84,67,77,67,61,17,61,0,45,0,16,
              -1,-1,67,45,41,45,33,38,33,24,40,16,60,16,67,24],
        10 => [0,100,0,0,30,0,70,58,70,0,100,0,100,100,70,100,30,42,30,100],
        _ => [0,100,0,0,82,0,100,16,100,43,83,57,100,100,65,100,50,59,33,59,33,100,
              -1,-1,33,17,60,17,67,24,67,36,60,43,33,43]
    };

    private static float Sat(float x) => Math.Clamp(x, 0, 1);
    private static Vector2 Ink(float gray, float alpha = 1) => new(gray * alpha, alpha);

    // Evaluate distance in the destination sprite's aspect ratio. One contour
    // supplies the fill, thin bevel and continuous black rim, including holes.
    private static Vector2 Number(int n, float u, float v, bool gear)
    {
        var path = Figure(n);
        float width = gear ? 13 : n == 1 ? 10 : 18, height = gear ? 5 : 14;
        float rise = gear ? 1.6f : 2.15f;
        float inset = gear ? (n == 1 ? 3.92f : 2.6f) : 1.1f;
        float pad = gear ? .06f : 1.05f;
        float span = width - inset * 2 - rise;
        var point = new Vector2(u * width, v * height);
        Vector2 At(float x, float y) => new(inset + span * x * .01f + rise * (1 - y * .01f),
            pad + (height - pad * 2) * y * .01f);
        float dist = 100;
        bool inside = false;
        int start = 0;
        for (int i = 0; i < path.Length; i += 2)
        {
            if (path[i] < 0) { start = i + 2; continue; }
            int j = i + 2 < path.Length && path[i + 2] >= 0 ? i + 2 : start;
            Vector2 a = At(path[i], path[i + 1]), b = At(path[j], path[j + 1]);
            Vector2 edge = b - a, delta = point - a;
            float t = Sat(Vector2.Dot(delta, edge) / edge.LengthSquared());
            dist = MathF.Min(dist, (delta - t * edge).LengthSquared());
            if ((a.Y > point.Y) != (b.Y > point.Y) && delta.X < delta.Y * edge.X / edge.Y)
                inside = !inside;
        }
        float d = MathF.Sqrt(dist) * (inside ? -1 : 1);
        float scale = (Cell - 4) / width;
        if (gear) return Ink(.81f, .57f * Sat(.5f - d * scale));
        float gray = .59f * Sat(.5f - d * scale) * (.72f + .28f * Sat(-d * 1.8f));
        return Ink(gray, Sat(.5f + (.99f - d) * scale));
    }

    private static float Box(float x, float y, float w, float h, float radius = 0)
    {
        float dx = MathF.Abs(x - w * .5f) - w * .5f + radius;
        float dy = MathF.Abs(y - h * .5f) - h * .5f + radius;
        return MathF.Min(0, MathF.Max(dx, dy)) + float.Hypot(MathF.Max(dx, 0), MathF.Max(dy, 0)) - radius;
    }

    private static Vector2 Units(float x, float y, bool metric)
    {
        // The plate labels use bold lowercase lettering in 19x4 and 21x5 cells.
        float w = metric ? 19 : 21, h = metric ? 4 : 5;
        float a = x * w, b = y * h;
        float Stroke(float left, float top, float right, float bottom) =>
            Box(a - left, b - top, right - left, bottom - top, .055f);
        float m = metric ? 4.8f : 0;
        float d = MathF.Min(Stroke(m, .95f, m + 6.6f, 1.93f),
            MathF.Min(Stroke(m, 1, m + 1.57f, h), MathF.Min(Stroke(m + 2.52f, 1, m + 4.08f, h),
                Stroke(m + 5.04f, 1, m + 6.6f, h))));
        if (metric)
        {
            d = MathF.Min(d, Stroke(0, 0, 1.6f, h));
            float k = MathF.Max(MathF.Max(1 - b, 1 - a), MathF.Abs(a - 1.25f - MathF.Abs(b - 2.46f) * 1.55f) - .84f);
            d = MathF.Min(d, MathF.Min(k, MathF.Abs(a + .42f * b - 13.62f) - .68f));
        }
        else
        {
            d = MathF.Min(d, Stroke(7.5f, .15f, 9.2f, 5));
            d = MathF.Min(d, MathF.Max(Box(a - 7.5f, b - .15f, 5.8f, 3.65f, .66f),
                -Box(a - 9.1f, b - 1.12f, 2.5f, 1.68f, .2f)));
        }
        float start = metric ? 14.1f : 14.85f;
        d = MathF.Min(d, MathF.Min(Stroke(start, 0, start + 1.62f, h),
            MathF.Min(Stroke(start, 1.12f, w, 2.15f), Stroke(w - 1.62f, 1.5f, w, h))));
        return Ink(.54f, Sat(.5f - d * 7));
    }

    private static Vector2 Badge(float x, float y, int id)
    {
        // Match the translucent backing at the ends of the timing strips.
        float px = (x - .46f) * 1.17f, py = y - .5f;
        float r = float.Hypot(px, py);
        float edge = MathF.Max(MathF.Abs(px) - .49f, MathF.Abs(px) + MathF.Abs(py) - .71f);
        float panel = Sat(.5f - 100 * MathF.Min(edge, MathF.Max(-px, y - .625f)));
        float weight;
        if (id is Plus or Minus)
        {
            float d = Box(px + .32f, py + .074f, .64f, .148f, .02f);
            if (id == Plus) d = MathF.Min(d, Box(px + .074f, py + .32f, .148f, .64f, .02f));
            weight = Sat(.5f - d * 100);
        }
        else
        {
            float ring = MathF.Max(MathF.Abs(r - .34f) - .067f,
                .048f - MathF.Min(MathF.Abs(px), MathF.Abs(py)));
            float hands = id == Clock
                ? Box((px + py) * .7071f + .245f, (py - px) * .7071f + .039f, .286f, .078f, .026f)
                : MathF.Max(r - .32f, MathF.Max(.055f - MathF.Abs(px), MathF.Abs(px) * .64f + (px > 0 ? py : -py)));
            weight = Sat(.5f - MathF.Min(ring, hands) * 100);
        }
        return Ink(.48f * weight, .5f * panel);
    }

    private static Vector2 Art(int id, float x, float y)
    {
        if (id < Gear) return Number(id, x, y, false);
        if (id < Kmh) return Number(id < Gear + 6 ? id - Gear + 1 : id - Gear + 4, x, y, true);
        if (id is Kmh or Mph) return Units(x, y, id == Kmh);
        if (id is >= Clock and <= Minus) return Badge(x, y, id);
        if (id == Frame)
        {
            float u = 55 * x, v = 32 * y;
            float ring = MathF.Max(Box(u - 23, v, 32, 32, 2.55f), -Box(u - 25, v - 2, 28, 28, 1));
            float plate = MathF.Max(Box(u, v - 16, 25, 16, 2.4f), -Box(u - 2, v - 23, 21, 7, .5f));
            float face = Sat(.5f - MathF.Min(ring, plate) * 3);
            float socket = .5f * Sat(.5f - 3 * Box(u - 1, v - 22, 23, 9, 1));
            return Ink(.006f, MathF.Max(face, socket));
        }
        if (id == Slash)
        {
            float d = MathF.Abs(x + .59f * y - .8f);
            return Ink(.63f * Sat(.5f + (.123f - d) * 100), Sat(.5f + (.25f - d) * 100));
        }
        if (id == Position) return Ink(0, Sat(.5f - Box(x, y, 1, 1, .092f) * 100));
        if (id == Bar) return Ink(0);
        if (id is >= Corner and < Light)
        {
            if ((id - Corner) % 2 != 0) x = 1 - x;
            if (id >= Corner + 2) y = 1 - y;
            float d = float.Hypot(MathF.Max(.5f - x, 0), MathF.Max(.5f - y, 0));
            return Ink(0, Sat(.5f + (.5f - d) * 100) * Sat(.5f + (d - .2143f) * 100));
        }
        float px = x - .5f, py = y - .5f;
        float r = float.Hypot(px, py);
        if (id is Player or Opponent)
        {
            float lit = Sat(1 - float.Hypot(px + .14f, py + .15f) * 1.58f);
            float face = Sat(.5f + ((id == Player ? .39f : .35f) - r) * 60);
            float rim = id == Player ? .7f * Sat(1 - MathF.Abs(r - .335f) * 34) : 0;
            return Ink(MathF.Max(rim, (.32f + .63f * lit) * face), Sat(.5f + (.49f - r) * 85));
        }
        float shine = Sat(1 - float.Hypot(px + .16f, py + .17f) * 4.5f);
        return Ink(Sat((id == Light ? .04f : .68f) + shine * .53f + .23f * Sat(1 - r * 2)),
            Sat(.5f + (.47f - r) * 90));
    }

    private static byte[] Rasterize()
    {
        int stride = Columns * Cell;
        var pixels = new byte[stride * Atlas.Rows * Cell * 4];
        for (int id = 0; id <= Position; id++)
        {
            int offset = (id % Columns + id / Columns * stride) * Cell;
            for (int y = 2; y < Cell - 2; y++)
            for (int x = 2; x < Cell - 2; x++)
            {
                var sample = Art(id, (x - 1.5f) / (Cell - 4), (y - 1.5f) / (Cell - 4));
                int i = (offset + y * stride + x) * 4;
                pixels[i] = pixels[i + 1] = pixels[i + 2] = (byte)(255 * sample.X + .5f);
                pixels[i + 3] = (byte)(255 * sample.Y + .5f);
            }
        }
        return pixels;
    }
}
