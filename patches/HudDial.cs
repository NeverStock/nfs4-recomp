using RecompOne.Runtime.Hle;

namespace Nfs4Port;

// The game moves a 28-unit window across this dial. Keep the type upright
// and the two circular rules continuous as the needle sweeps across them.
internal static class HudDial
{
    private const int Scale = 8, Size = 86 * Scale + 4;
    internal static readonly GlyphAtlas Atlas = new(1, 1, Size, Rasterize);

    private static byte[] Rasterize()
    {
        var pixels = new byte[Size * Size * 4];
        const float zero = 22937f / 65536, step = 1000f / 10800;
        // Offset the numerals from the pointer so their centers remain
        // visible at each whole thousand RPM.
        const float origin = zero - .03f;
        Span<(float X, float Y)> centers = stackalloc (float, float)[10];
        for (int i = 0; i < centers.Length; i++)
        {
            float angle = (origin + i * step) * MathF.Tau;
            centers[i] = (27 * MathF.Cos(angle), 27 * MathF.Sin(angle));
        }

        for (int y = 2; y < Size - 2; y++)
        for (int x = 2; x < Size - 2; x++)
        {
            float dx = (x - 1.5f) / Scale - 43, dy = (y - 1.5f) / Scale - 43;
            float radius = float.Hypot(dx, dy - 1.6f);
            float light = 1 - .04f * Math.Clamp((radius - 25) / 15, 0, 1);
            float ink = Coverage(39.6f - radius);
            if (radius is > 30 and < 40)
            {
                float t = (MathF.Atan2(dy, dx) / MathF.Tau + 1 - origin + step / 2) % 1 / step - .5f;
                float distance = MathF.Abs(t - MathF.Round(t)) * step * MathF.Tau * radius;
                float band = MathF.Abs(radius - 35.5f);
                float rails = Coverage(MathF.Abs(band - 2.25f) - .58f);
                if (t is >= -.5f and <= 9.5f)
                {
                    float triangle = MathF.Max(distance - .34f * (radius - 31), band - 3.4f);
                    float half = MathF.Abs(t - MathF.Floor(t) - .5f) * step * MathF.Tau * radius;
                    float marks = MathF.Min(triangle, MathF.Max(half - .55f, band - 2.6f));
                    rails *= Coverage(3.3f - distance);
                    ink = MathF.Max(ink, Coverage(marks));
                }
                ink = MathF.Max(ink, rails * .84f);
            }
            if (radius is > 18 and < 35)
            {
                for (int i = 0; i < centers.Length; i++)
                {
                    float u = dx - centers[i].X, v = dy - centers[i].Y;
                    if (MathF.Abs(u) <= 3.4f && MathF.Abs(v) <= 4.6f)
                        ink = MathF.Max(ink, Coverage(Digit(i, u, v)));
                }
            }

            // The original face is averaged with the scene. Store its
            // half-opacity in premultiplied form, including the dark rim.
            int offset = 4 * (y * Size + x);
            byte gray = (byte)MathF.Round(128 * float.Lerp(light, .025f, ink));
            pixels[offset] = pixels[offset + 1] = pixels[offset + 2] = gray;
            pixels[offset + 3] = 128;
        }
        return pixels;
    }

    private static float Coverage(float d) => Math.Clamp(.5f - d * Scale, 0, 1);

    // Condensed, straight-sided numerals in the dial's own coordinate system.
    private static float Digit(int n, float x, float y)
    {
        static float Box(float x, float y, float w, float h) => MathF.Max(MathF.Abs(x) - w, MathF.Abs(y) - h);
        static float Ring(float x, float y, float halfStem) =>
            MathF.Abs(float.Hypot(x, MathF.Max(0, MathF.Abs(y) - halfStem)) - 1.67f) - .84f;

        if (n == 9) return Digit(6, -x, -y);
        float bar = Box(x, y + 3.44f, 2.5f, .79f);
        return n switch
        {
            0 => Ring(x, y, 1.74f),
            1 => MathF.Min(Box(x - .48f, y, .96f, 4.24f),
                MathF.Max(MathF.Abs(y + 3.34f + .64f * x) - .98f, MathF.Abs(x + .86f) - .94f)),
            2 => MathF.Min(MathF.Max(Ring(x, y + 1.73f, 0), y + 1.64f - x * .21f),
                MathF.Min(MathF.Max(MathF.Abs(x + .78f * y - .36f) - 1.09f,
                    Box(x, y - .82f, 2.48f, 2.68f)), Box(x, y - 3.44f, 2.5f, .79f))),
            3 => MathF.Max(MathF.Min(Ring(x, y - 1.78f, 0), Ring(x, y + 1.78f, 0)),
                MathF.Min(-x - .17f, 2.52f - MathF.Abs(y))),
            4 => MathF.Min(Box(x - 1.1f, y, .86f, 4.24f), MathF.Min(Box(x, y - 1.38f, 2.81f, .8f),
                MathF.Max(MathF.Abs(x + .59f * y + 1.35f) - .97f, Box(x, y + 1.37f, 2.81f, 2.87f)))),
            5 => MathF.Min(MathF.Min(bar, Box(x + 1.64f, y + 1.76f, .84f, 2.35f)),
                MathF.Max(Ring(x, y - 1.45f, .32f), MathF.Min(-x - .4f, 1.01f - MathF.Abs(y - 1.38f)))),
            6 => MathF.Min(MathF.Max(Ring(x, y, 1.74f), MathF.Min(y + 2, x + .5f)),
                Ring(x, y - 1.5f, .27f)),
            7 => MathF.Min(bar, MathF.Max(MathF.Abs(x + .43f * y - .07f) - 1, MathF.Abs(y - .5f) - 3.74f)),
            8 => MathF.Min(Ring(x, y + 1.77f, 0), Ring(x, y - 1.77f, 0)),
            _ => float.PositiveInfinity
        };
    }
}
