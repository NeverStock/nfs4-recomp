using System.Numerics;
using RecompOne.Runtime.Hle;
using static System.MathF;

namespace Nfs4Port;

// The HUD template order is defined by HudPmx_InitTextures. Replay
// numbers share the radio alphabet, with a slant and reversed contrast.
internal static class HudExtras
{
    internal static readonly GlyphAtlas Atlas = new(7, 6, MenuFont.Cell, Rasterize);
    private const int Corner = 14, Edge = 18, Symbol = 19, Stop = 27, Clock = 28,
        Eject = 29, Play = 30, Pause = 31, Restart = 32, Rate = 33, Bar = 37;

    internal static bool Apply(ref PrimFlags material, int id)
    {
        int cell = id switch
        {
            >= 0 and <= 13 => id,
            >= 36 and <= 39 => Corner + id - 36,
            >= 40 and <= 43 => Edge,
            >= 63 and <= 70 => Symbol + id - 63,
            77 or 80 or 84 or 90 or 95 or 97 or 98 or 104 => Stop,
            106 => Clock,
            >= 108 and <= 111 => Eject + id - 108,
            >= 114 and <= 117 => Rate + id - 114,
            >= 123 and <= 127 => Bar + id - 123,
            _ => -1
        };
        if (cell < 0) return false;
        material.Atlas = Atlas;
        material.Cell = cell;
        return true;
    }

    private static float Cover(float distance) => Math.Clamp(.5f + distance * (MenuFont.Cell - 4), 0, 1);
    private static Vector4 Ink(float value, float alpha = 1) => new(value, value, value, alpha);
    private static float Box(float x, float y, float halfWidth, float halfHeight, float radius = 0)
    {
        float a = Abs(x) - halfWidth + radius, b = Abs(y) - halfHeight + radius;
        return radius - Min(0, Max(a, b)) - float.Hypot(Max(0, a), Max(0, b));
    }

    // Each replay sprite includes part of the same six-unit dark strip.
    // Keep the ends rounded, the joints flush and the entire camera window
    // open for the independent camera-number sprite underneath.
    private static Vector4 Replay(float face, float strip)
    {
        float fill = Cover(face * .065f);
        float outline = Cover((face + .73f) * .065f);
        float plate = .5f * Cover(strip * .065f);
        return Ink(.65f * fill, Max(plate, .67f * outline + .12f * fill));
    }

    private static Vector4 Camera(float x, float y)
    {
        float u = x * 31, v = y * 19;
        float strip = Box(Min(0, 27 - u), v - 10, 4, 3, 3);
        float reels = 3.52f - float.Hypot(Abs(u - 16.5f) - 5, v - 4.35f);
        float body = Box(u - 16.5f, v - 13.5f, 8.5f, 4.65f, 1.28f);
        float window = Box(u - 16.5f, v - 13.5f, 8.5f, 2.5f);
        float cone = Min(Box(u - 3.4f, v - 13.5f, 2.5f, 4.55f), 5.4f - Abs(v - 13.5f) - .58f * u);
        var camera = Replay(Max(Max(reels, cone), Min(body, -window)), strip);
        camera.W *= Cover(-window * .06f);
        return camera;
    }

    private static Vector4 Control(int id, float x, float y)
    {
        float u = x * (id == Eject ? 19 : id == Restart ? 18 : id == Symbol ? 16 : 21);
        float v = y * (id == Symbol ? 9 : 10);
        float strip = id == Restart ? Box(Min(0, u - 4), v - 3, 4, 3, 3) : 3 - Abs(v - 3);
        float face = id switch
        {
            Eject => Max(Min((v - 1.1f - Abs(u - 13) * .94f) * .71f, 5.85f - v),
                Box(u - 13, v - 8, 5, 1, .12f)),
            Play => Min(u - 8, (18.9f - u) * .31f - Abs(v - 5.5f)),
            Pause => Box(Abs(u - 13) - 2.75f, v - 5.5f, 1.9f, 3.5f, .13f),
            Restart => Max(Box(u - 8.4f, v - 5.5f, 1.35f, 3.5f, .12f),
                Min(17 - u, (u - 10.5f) * .54f - Abs(v - 5.5f))),
            _ => Min(.83f - Abs(Abs(u - 11) - Abs(v - 5.5f) * 1.22f) * .64f,
                2.65f - Abs(v - 5.5f)) // Playback multiplier
        };
        return Replay(face, strip);
    }

    private static Vector4 Sample(int id, float x, float y)
    {
        if (id == 0) return Camera(x, y);
        if (id < Corner || id is >= Rate and < Bar) return default; // Filled from outlines below.
        if (id == Symbol || id is >= Eject and < Rate) return Control(id, x, y);
        if (id < Edge)
        {
            if ((id - Corner) % 2 == 1) x = 1 - x;
            if (id >= Corner + 2) y = 1 - y;
            float r = float.Hypot(1 - x, 1 - y);
            return Ink(.58f * Cover(r - .78f), Cover(1 - r) * Cover(r - .62f));
        }
        if (id == Edge) return Ink(0);
        if (id < Stop) return Mark(id - Symbol, x, y);
        if (id == Stop) return Warning(x, y);
        if (id == Clock)
        {
            float u = (x - .46f) * 1.2f, v = y - .5f;
            float r = float.Hypot(u, v);
            float ring = Min(.077f - Abs(.355f - r), Min(Abs(u), Abs(v)) - .05f);
            float hands = Box((u + v) * .707f + .124f, (u - v) * .707f, .16f, .038f, .02f);
            float plate = Max(.476f - r, Min(u, .13f - v));
            return Ink(.51f * (1 - Cover(Max(hands, ring))), .53f * Cover(plate));
        }
        // Rounded slider ends. The inner pair masks the unfilled portion.
        int bar = id - Bar;
        if (bar is 1 or 2 or 4) x = 1 - x;
        float radius = float.Hypot(1 - x, Max(0, 1 - y * (bar >= 3 ? 1.85f : 1)));
        return bar == 2 ? Ink(.45f, .5f * Cover(1 - radius)) :
            Ink(bar >= 3 ? 0 : .115f * Cover(radius - .93f), .5f * Cover(radius - 1));
    }

    private static Vector4 Warning(float x, float y)
    {
        float u = x - .5f, v = y - .5f;
        float rim = .03f - Abs(Box(u, v, .44f, .44f, .18f));
        rim = Min(rim, Min(Abs(u), Abs(v)) - .032f);
        float palm = Box(u, v - .103f, .266f, .229f, .177f);
        float hand = Max(palm, Box(u - .219f, v + .001f, .047f, .109f, .045f));
        for (int i = 0; i < 4; i++)
        {
            float tip = i switch { 0 => .227f, 1 => .156f, 2 => .112f, _ => .155f };
            hand = Max(hand, Box(x - (.277f + i * .112f), y - (tip + .60f) * .5f,
                .046f, (.60f - tip) * .5f, .045f));
        }
        float ink = Max(rim, hand);
        return Ink(.54f * Cover(ink), Cover(ink + .02f));
    }

    private static Vector4 Mark(int id, float x, float y)
    {
        float u = x - .5f, v = y - .5f;
        float ink = id switch
        {
            1 => Max(Box(u, v, .31f, .085f), Box(u, v, .089f, .315f)), // +
            2 => Box(u, v + .038f, .34f, .065f), // -
            3 => Box(u, Abs(v - .065f) - .22f, .236f, .105f, .026f), // :
            4 => Box(Abs(u) - .215f, y - .294f, .127f, .158f, .035f), // "
            5 => Box(u, y - .3f, .218f, .165f, .062f), // '
            6 => Box(u + .55f * (y - .65f), y - .693f, .2f, .177f, .031f), // ,
            _ => Box(u, y - .65f, .229f, .105f, .033f) // .
        };
        return Ink(.635f * Cover(ink), Cover(ink + .088f));
    }

    private static byte[] Rasterize()
    {
        var pixels = MenuArt.Rasterize(Atlas, Sample);
        var edges = new List<(Vector2 A, Vector2 B)>();
        const int cell = MenuFont.Cell;
        int width = cell * Atlas.Columns;

        void Digit(int number, float start, float span, float top, float height)
        {
            Vector2 Point(int x, int y) => new Vector2(2) + (cell - 4) *
                new Vector2(start + span * (.01f * x + .20f * (1 - .01f * y)), top + height * .01f * y);
            var outline = HudLabels.Outline(26 + number);
            while (!outline.IsEmpty)
            {
                int end = outline.IndexOf(-1);
                var path = end < 0 ? outline : outline[..end];
                for (int i = 0; i < path.Length; i += 2)
                {
                    int j = (i + 2) % path.Length;
                    edges.Add((Point(path[i], path[i + 1]), Point(path[j], path[j + 1])));
                }
                if (end < 0) break;
                outline = outline[(end + 1)..];
            }
        }

        for (int i = 1; i < Bar; i++)
        {
            edges.Clear();
            bool camera = i < Corner;
            if (camera)
            {
                int n = i - 1;
                if (n >= 10) Digit(1, .037f, .31f, .02f, .96f);
                Digit(n % 10, n >= 10 ? .415f : .24f, .435f, .02f, .96f);
            }
            else if (i >= Rate)
            {
                // The 35x12 replay cells are ordered 1/4, 1/2, 2, 1.
                Digit(i == Rate + 2 ? 2 : 1, .056f, i == Rate + 2 ? .295f : .161f, .205f, .61f);
                if (i < Rate + 2)
                {
                    Digit(i == Rate ? 4 : 2, .506f, .274f, .205f, .61f);
                    Vector2 a = new(.46f, .205f), b = new(.235f, .815f), d = new(.056f, 0);
                    edges.Add((new Vector2(2) + (cell - 4) * a, new Vector2(2) + (cell - 4) * b));
                    edges.Add((new Vector2(2) + (cell - 4) * (a + d), new Vector2(2) + (cell - 4) * (b + d)));
                }
            }
            else continue;

            int offset = (i % Atlas.Columns + i / Atlas.Columns * width) * cell;
            MenuFont.Fill(edges, pixels, offset, width);
            for (int y = 2; y < cell - 2; y++)
            for (int x = 2; x < cell - 2; x++)
            {
                int p = (offset + y * width + x) * 4;
                float coverage = pixels[p + 3] / 255f;
                float alpha = .79f;
                float light = .65f * (camera ? 1 - coverage : coverage);
                if (!camera)
                {
                    // The rate glyphs share the strip and dark keyline of
                    // the controls. Measure the outline in game units.
                    float distance = 1;
                    var center = new Vector2(x + .5f, y + .5f);
                    var scale = new Vector2(35, 12) / (cell - 4);
                    foreach (var (a, b) in edges)
                    {
                        Vector2 point = (center - a) * scale, span = (b - a) * scale;
                        float t = Math.Clamp(Vector2.Dot(point, span) / span.LengthSquared(), 0, 1);
                        distance = Min(distance, (point - t * span).Length());
                    }
                    float outline = Cover((.73f - distance) * .04f);
                    alpha = Max(y < cell / 2 ? .5f : 0, Max(outline * .67f, coverage * .79f));
                }
                pixels[p] = pixels[p + 1] = pixels[p + 2] = (byte)Round(255 * alpha * light);
                pixels[p + 3] = (byte)Round(255 * alpha);
            }
        }
        return pixels;
    }
}
