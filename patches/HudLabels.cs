using System.Numerics;
using RecompOne.Runtime.Hle;

namespace Nfs4Port;

// Hud_BuildString draws the radio, map and replay captions from small
// sprite templates. The game positions each sprite and advances the pen.
internal static class HudLabels
{
    private const int AccentStart = 38, SymbolStart = 60;
    internal static readonly GlyphAtlas Atlas = new(13, 5, MenuFont.Cell, Rasterize);

    // The HUD loads a subset of Latin-1 as separate templates. The gaps
    // point to the warning icon, and the lower-case ringed A uses the
    // same capital letter as the rest of the radio alphabet.
    private static ReadOnlySpan<byte> Accents =>
        [192, 193, 194, 196, 197, 199, 200, 201, 203, 204, 205, 206, 207, 209, 210, 211, 212, 214, 217, 218, 219, 220];

    private static int AccentIndex(int template)
    {
        int index = Accents.IndexOf((byte)(template == 103 ? 197 : template - 74 + 192));
        return index < 0 ? -1 : AccentStart + index;
    }

    internal static int Index(int template) => template switch
    {
        >= 132 and <= 167 => template - 132, // A-Z followed by 0-9
        72 => 36,
        73 => 37,
        >= 74 and <= 104 => AccentIndex(template),
        // Sprites get the active device's binding first. Other draw
        // routes retain the original face symbols and neGcon A, B and II.
        >= 168 and <= 170 => SymbolStart + template - 168,
        171 => 0, 172 => 1,
        173 => SymbolStart + 3, 174 => SymbolStart + 4,
        _ => -1
    };

    // Upright block lettering with squared counters and short corner cuts.
    // Each pair is a percentage of the original sprite. A negative value
    // closes a contour and starts another one for the even-odd fill.
    internal static ReadOnlySpan<int> Outline(int glyph) => glyph switch
    {
        0 => [0,100, 35,0, 65,0, 100,100, 73,100, 68,81, 32,81, 27,100, -1,
              38,60, 62,60, 50,22], // A
        1 => [0,0, 88,0, 98,10, 98,41, 89,49, 100,58, 100,90, 90,100, 0,100, -1,
              24,20, 74,20, 74,40, 24,40, -1, 24,60, 76,60, 76,80, 24,80], // B
        2 => [100,0, 100,21, 30,21, 30,79, 100,79, 100,100, 8,100, 0,94, 0,6, 8,0], // C
        3 => [0,0, 81,0, 100,18, 100,82, 81,100, 0,100, -1,
              24,21, 68,21, 76,29, 76,71, 68,79, 24,79], // D
        4 => [0,0, 100,0, 100,21, 30,21, 30,40, 92,40, 92,60, 30,60, 30,79, 100,79, 100,100, 0,100], // E
        5 => [0,0, 100,0, 100,21, 30,21, 30,40, 86,40, 86,61, 30,61, 30,100, 0,100], // F
        6 => [100,0, 100,21, 29,21, 29,79, 72,79, 72,61, 52,61, 52,41,
              100,41, 100,100, 8,100, 0,94, 0,6, 8,0], // G
        7 => [0,0, 24,0, 24,40, 76,40, 76,0, 100,0, 100,100, 76,100, 76,60, 24,60, 24,100, 0,100], // H
        8 => [12,0, 88,0, 88,100, 12,100], // I
        9 => [70,0, 100,0, 100,88, 85,100, 15,100, 0,88, 0,64, 29,64, 29,79, 70,79], // J
        10 => [0,0, 29,0, 29,40, 39,40, 70,0, 100,0, 59,49,
               100,100, 68,100, 38,60, 29,60, 29,100, 0,100], // K
        11 => [0,0, 30,0, 30,79, 100,79, 100,100, 0,100], // L
        12 => [0,100, 0,0, 26,0, 50,32, 74,0, 100,0, 100,100, 77,100,
               77,34, 50,68, 23,34, 23,100], // M
        13 => [0,100, 0,0, 24,0, 77,62, 77,0, 100,0, 100,100, 76,100, 23,38, 23,100], // N
        14 or 26 => [6,0, 94,0, 100,5, 100,95, 94,100, 6,100, 0,95, 0,5, -1,
                     29,21, 71,21, 71,79, 29,79], // O, 0
        15 => [0,0, 90,0, 100,10, 100,51, 90,61, 24,61, 24,100, 0,100, -1,
               24,20, 76,20, 76,41, 24,41], // P
        16 => [8,0, 90,0, 98,7, 98,76, 90,83, 83,83, 100,100, 73,100,
               56,83, 8,83, 0,76, 0,7, -1, 24,18, 74,18, 74,65, 24,65], // Q
        17 => [0,0, 90,0, 100,10, 100,51, 90,61, 74,61, 100,100, 71,100,
               47,61, 24,61, 24,100, 0,100, -1, 24,20, 76,20, 76,41, 24,41], // R
        18 => [100,0, 100,21, 29,21, 29,38, 90,42, 100,50, 100,92, 90,100,
               0,100, 0,79, 71,79, 71,62, 10,58, 0,50, 0,8, 10,0], // S
        19 => [0,0, 100,0, 100,21, 62,21, 62,100, 38,100, 38,21, 0,21], // T
        20 => [0,0, 29,0, 29,79, 71,79, 71,0, 100,0, 100,94, 92,100, 8,100, 0,94], // U
        21 => [0,0, 26,0, 50,73, 74,0, 100,0, 65,100, 35,100], // V
        22 => [0,0, 23,0, 23,66, 50,32, 77,66, 77,0, 100,0, 100,100,
               74,100, 50,68, 26,100, 0,100], // W
        23 => [0,0, 29,0, 50,31, 71,0, 100,0, 65,49, 100,100,
               71,100, 50,69, 29,100, 0,100, 35,49], // X
        24 => [0,0, 28,0, 50,38, 72,0, 100,0, 62,59, 62,100, 38,100, 38,59], // Y
        25 => [0,0, 100,0, 100,20, 37,79, 100,79, 100,100, 0,100, 0,80, 63,21, 0,21], // Z
        27 => [6,18, 41,0, 82,0, 82,100, 41,100, 41,27, 6,43], // 1
        28 => [0,0, 90,0, 100,8, 100,52, 90,60, 29,60, 29,79, 100,79,
               100,100, 0,100, 0,48, 10,40, 71,40, 71,21, 0,21], // 2
        29 => [0,0, 90,0, 100,8, 100,41, 90,49, 100,57, 100,92, 90,100, 0,100,
               0,79, 71,79, 71,60, 25,60, 25,40, 71,40, 71,21, 0,21], // 3
        30 => [0,56, 47,0, 82,0, 82,56, 100,56, 100,76, 82,76, 82,100, 58,100,
               58,76, 0,76, -1, 25,56, 58,56, 58,18], // 4
        31 => [0,0, 100,0, 100,21, 29,21, 29,40, 90,40, 100,48, 100,92, 90,100,
               0,100, 0,79, 71,79, 71,60, 0,60], // 5
        32 => [10,0, 100,0, 100,21, 29,21, 29,40, 90,40, 100,48, 100,92, 90,100,
               10,100, 0,92, 0,8, -1, 29,60, 71,60, 71,80, 29,80], // 6
        33 => [0,0, 100,0, 100,20, 48,100, 15,100, 69,21, 0,21], // 7
        34 => [10,0, 90,0, 100,8, 100,41, 90,50, 100,59, 100,92, 90,100, 10,100,
               0,92, 0,59, 10,50, 0,41, 0,8, -1, 29,20, 71,20, 71,40, 29,40, -1,
               29,60, 71,60, 71,80, 29,80], // 8
        35 => [10,0, 90,0, 100,8, 100,92, 90,100, 0,100, 0,79, 71,79, 71,60,
               10,60, 0,52, 0,8, -1, 29,20, 71,20, 71,40, 29,40], // 9
        36 => [0,40, 100,40, 100,60, 0,60], // Hyphen
        37 => [15,18, 85,18, 85,41, 15,41, -1, 15,59, 85,59, 85,82, 15,82], // Colon
        SymbolStart => [50,1, 100,94, 0,94, -1, 50,29, 20,78, 80,78], // Triangle
        SymbolStart + 1 => [50,0, 66,4, 79,15, 88,31, 91,50, 88,69, 79,85, 66,96, 50,100,
                            34,96, 21,85, 12,69, 9,50, 12,31, 21,15, 34,4, -1,
                            50,17, 61,20, 70,27, 76,37, 78,50, 76,63, 70,73, 61,80, 50,83,
                            39,80, 30,73, 24,63, 22,50, 24,37, 30,27, 39,20], // Circle
        SymbolStart + 2 => [13,4, 87,4, 87,96, 13,96, -1, 25,21, 75,21, 75,79, 25,79], // Square
        SymbolStart + 3 => [1,0, 99,0, 99,17, 84,17, 84,83, 99,83, 99,100, 1,100,
                            1,83, 16,83, 16,17, 1,17, -1, 34,17, 66,17, 66,83, 34,83], // II
        SymbolStart + 4 => [50,0, 100,67, 67,67, 67,100, 33,100, 33,67, 0,67], // Up
        _ => []
    };

    private static ReadOnlySpan<int> Accent(byte code) => code switch
    {
        192 or 200 or 204 or 210 or 217 => [19,0, 45,0, 65,22, 43,22], // Grave
        193 or 201 or 205 or 211 or 218 => [55,0, 81,0, 57,22, 35,22], // Acute
        194 or 206 or 212 or 219 => [10,22, 39,0, 61,0, 90,22, 66,22, 50,11, 34,22],
        196 or 203 or 207 or 214 or 220 => [11,3, 35,3, 35,20, 11,20, -1, 65,3, 89,3, 89,20, 65,20],
        197 => [37,0, 63,0, 72,6, 72,17, 63,23, 37,23, 28,17, 28,6, -1,
                41,7, 59,7, 59,16, 41,16], // Ring
        199 => [45,78, 63,78, 72,85, 72,94, 64,100, 35,100, 35,92, 55,92, 55,89, 45,86], // Cedilla
        209 => [7,21, 7,10, 20,2, 38,2, 64,10, 73,10, 79,2, 93,2,
                93,13, 80,21, 62,21, 36,13, 27,13, 21,21], // Tilde
        _ => []
    };

    private static byte[] Rasterize()
    {
        const int cell = MenuFont.Cell;
        int width = Atlas.Columns * cell;
        var pixels = new byte[width * Atlas.Rows * cell * 4];
        var edges = new List<(Vector2 A, Vector2 B)>();
        for (int i = 0; i < Atlas.Columns * Atlas.Rows; i++)
        {
            edges.Clear();
            if (i is >= AccentStart and < SymbolStart)
            {
                byte code = Accents[i - AccentStart];
                char letter = code switch
                {
                    <= 197 => 'A', 199 => 'C', <= 203 => 'E', <= 207 => 'I',
                    209 => 'N', <= 214 => 'O', _ => 'U'
                };
                if (letter == 'C') Draw(Outline(letter - 'A'), 0, .78f);
                else Draw(Outline(letter - 'A'), 29, .71f);
                Draw(Accent(code));
            }
            else Draw(Outline(i));
            MenuFont.Fill(edges, pixels, (i % Atlas.Columns + i / Atlas.Columns * width) * cell, width);
        }

        void Draw(ReadOnlySpan<int> points, int top = 0, float height = 1)
        {
            Vector2 Point(int x, int y) => new Vector2(x, top + height * y) * ((cell - 4) * .01f) + new Vector2(2);
            while (!points.IsEmpty)
            {
                int end = points.IndexOf(-1);
                var contour = end < 0 ? points : points[..end];
                for (int n = 0; n < contour.Length; n += 2)
                {
                    int next = (n + 2) % contour.Length;
                    var a = Point(contour[n], contour[n + 1]);
                    var b = Point(contour[next], contour[next + 1]);
                    if (a.Y != b.Y) edges.Add((a, b));
                }
                if (end < 0) break;
                points = points[(end + 1)..];
            }
        }

        // The caption ink is neutral gray before the draw command applies
        // white, yellow or animated tints. RGB is premultiplied by coverage.
        for (int i = 0; i < pixels.Length; i += 4)
            pixels.AsSpan(i, 3).Fill((byte)MathF.Round(pixels[i + 3] * .64f));
        return pixels;
    }
}
