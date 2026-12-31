using System.Collections.Concurrent;
using System.Numerics;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Host;

namespace Nfs4Port;

// Each distinct physical key gets one immutable tile. Draws queued for a
// previous frame keep their own artwork if the active input changes.
internal static class PromptArt
{
    private static readonly ConcurrentDictionary<InputPrompt, GlyphAtlas> Tiles = new();

    internal static GlyphAtlas For(InputPrompt key) => Tiles.GetOrAdd(key, static k =>
        new GlyphAtlas(1, 1, MenuFont.Cell, () => Rasterize(k), AlwaysVisible: true));

    internal static bool Direction(string s) => s is "LEFT" or "RIGHT" or "UP" or "DOWN";
    internal static bool Face(InputPrompt p) => p.Family != PromptFamily.Keyboard &&
        p.Label is "A" or "B" or "X" or "Y" or "CROSS" or "CIRCLE" or "SQUARE" or "TRIANGLE";

    // Width in 512x240 menu units. The screen scales X and Y differently.
    internal static int Width(InputPrompt p, int height)
    {
        float ratio = Face(p) || Direction(p.Label) ? 1 : p.Label.Length switch
        {
            <= 1 => 1.08f, 2 => 1.55f, 3 => 1.95f, 4 => 2.45f, _ => 2.9f
        };
        return (int)MathF.Round(1.6f * height * ratio);
    }

    private static Vector3 Color(InputPrompt p) => (p.Family, p.Label) switch
    {
        (PromptFamily.Xbox, "A") => new(.46f, .91f, .28f),
        (PromptFamily.Xbox, "B") => new(1, .34f, .27f),
        (PromptFamily.Xbox, "X") => new(.32f, .69f, 1),
        (PromptFamily.Xbox, "Y") => new(1, .84f, .16f),
        (PromptFamily.PlayStation, "CROSS") => new(.43f, .72f, 1),
        (PromptFamily.PlayStation, "CIRCLE") => new(1, .36f, .36f),
        (PromptFamily.PlayStation, "SQUARE") => new(1, .56f, .83f),
        (PromptFamily.PlayStation, "TRIANGLE") => new(.25f, .93f, .74f),
        (PromptFamily.Keyboard, _) => new(.77f, .94f, 1),
        _ => new(.94f, .96f, 1)
    };

    private static byte[] Rasterize(InputPrompt p)
    {
        const int cell = MenuFont.Cell, span = cell - 4;
        var pixels = new byte[cell * cell * 4];
        string text = p.Label;
        bool face = Face(p);
        bool special = text is "RETURN" or "SPACEBAR" or "DELETELEFT" || Direction(text) || (face && p.Family == PromptFamily.PlayStation);
        int length = special ? 1 : Math.Max(1, text.Length);
        float letter = (length == 1 ? .51f : .76f / (length * 1.2f - .2f));
        float height = length == 1 ? .52f : .54f;
        var edges = new List<(Vector2 A, Vector2 B)>();
        for (int i = 0; i < length; i++)
        {
            float center = .5f + (i - (length - 1) * .5f) * letter * 1.2f;
            var path = special ? Symbol(text) : Letter(text.Length == 0 ? '-' : text[i]);
            Vector2 Point(int x, int y) => new(2 + (center + (x - 50) * letter * .01f) * span,
                2 + (.5f + (y - 50) * height * .01f) * span);
            while (!path.IsEmpty)
            {
                int end = path.IndexOf(-1);
                var loop = end < 0 ? path : path[..end];
                for (int j = 0; j < loop.Length; j += 2)
                {
                    int k = (j + 2) % loop.Length;
                    var a = Point(loop[j], loop[j + 1]);
                    var b = Point(loop[k], loop[k + 1]);
                    if (a.Y != b.Y) edges.Add((a, b));
                }
                if (end < 0) break;
                path = path[(end + 1)..];
            }
        }
        MenuFont.Fill(edges, pixels, 0, cell);
        var color = Color(p);
        float radius = face ? .49f : p.Family == PromptFamily.Keyboard ? .12f : .21f;
        for (int y = 2; y < cell - 2; y++)
        for (int x = 2; x < cell - 2; x++)
        {
            float dx = MathF.Abs((x + .5f - cell / 2) / span) - .49f + radius;
            float dy = MathF.Abs((y + .5f - cell / 2) / span) - .49f + radius;
            float distance = radius - MathF.Min(0, MathF.Max(dx, dy)) - float.Hypot(MathF.Max(dx, 0), MathF.Max(dy, 0));
            float alpha = Math.Clamp(.5f + distance * span, 0, 1);
            float fill = Math.Clamp(.5f + (distance - .055f) * span, 0, 1);
            int offset = 4 * (y * cell + x);
            float ink = pixels[offset + 3] / 255f;
            var rgb = Vector3.Lerp(new Vector3(.018f, .036f, .06f), color, fill * (1 - ink));
            pixels[offset] = (byte)MathF.Round(rgb.X * alpha * 255);
            pixels[offset + 1] = (byte)MathF.Round(rgb.Y * alpha * 255);
            pixels[offset + 2] = (byte)MathF.Round(rgb.Z * alpha * 255);
            pixels[offset + 3] = (byte)MathF.Round(alpha * 255);
        }
        return pixels;
    }

    private static ReadOnlySpan<int> Symbol(string s) => s switch
    {
        "RETURN" => [0,57,38,18,54,33,42,45,78,45,78,4,100,4,100,67,42,67,55,80,39,96],
        "DELETELEFT" => [0,50,30,9,100,9,100,91,30,91,-1,24,50,40,27,82,27,82,73,40,73],
        "SPACEBAR" => [0,28,19,28,19,56,81,56,81,28,100,28,100,78,0,78],
        "CROSS" => [0,14, 14,0, 50,36, 86,0, 100,14, 64,50, 100,86, 86,100, 50,64, 14,100, 0,86, 36,50],
        "CIRCLE" => [50,0,69,4,85,15,96,31,100,50,96,69,85,85,69,96,50,100,31,96,15,85,4,69,0,50,4,31,15,15,31,4,-1,
                     50,18,62,20,73,27,80,38,82,50,80,62,73,73,62,80,50,82,38,80,27,73,20,62,18,50,20,38,27,27,38,20],
        "SQUARE" => [4,4, 96,4, 96,96, 4,96, -1, 22,22, 78,22, 78,78, 22,78],
        "TRIANGLE" => [50,0, 103,94, -3,94, -1, 50,35, 73,77, 27,77],
        "UP" => [0,50,50,0,100,50,82,67,62,46,62,100,38,100,38,46,18,67],
        "DOWN" => [0,50,50,100,100,50,82,33,62,54,62,0,38,0,38,54,18,33],
        "LEFT" => [50,0,0,50,50,100,67,82,46,62,100,62,100,38,46,38,67,18],
        "RIGHT" => [50,0,100,50,50,100,33,82,54,62,0,62,0,38,54,38,33,18],
        _ => []
    };

    private static ReadOnlySpan<int> Letter(char c) => c switch
    {
        >= 'A' and <= 'Z' => HudLabels.Outline(c - 'A'),
        >= '0' and <= '9' => HudLabels.Outline(c - '0' + 26),
        '+' => [0,38,38,38,38,0,62,0,62,38,100,38,100,62,62,62,62,100,38,100,38,62,0,62],
        '=' => [0,20,100,20,100,40,0,40,-1,0,60,100,60,100,80,0,80],
        '/' => [0,100,72,0,100,0,28,100],
        '\\' => [0,0,28,0,100,100,72,100],
        '[' => [23,0,77,0,77,18,46,18,46,82,77,82,77,100,23,100],
        ']' => [77,0,23,0,23,18,54,18,54,82,23,82,23,100,77,100],
        '.' => [36,70,64,70,64,98,36,98],
        ',' => [36,65,64,65,64,84,45,100,36,100],
        ';' => [36,12,64,12,64,38,36,38,-1,36,65,64,65,64,84,45,100,36,100],
        '\'' => [42,5,68,5,50,47,32,47],
        '`' => [32,5,58,5,68,47,50,47],
        '*' => [0,31,13,10,39,29,39,0,61,0,61,29,87,10,100,31,72,50,100,69,87,90,61,71,61,100,39,100,39,71,13,90,0,69,28,50],
        _ => HudLabels.Outline(36)
    };
}
