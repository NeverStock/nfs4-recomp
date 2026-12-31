using System.Numerics;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Host;
using StbImageSharp;

namespace Nfs4Port;

// Keep one immutable image per device. A queued frame may still refer to it
// while the input thread selects another device. Only the active device is
// decoded, and the renderer caches the upload for later visits to the menu.
internal static class ControllerArt
{
    private static readonly GlyphAtlas[] Views = Enum.GetValues<PromptFamily>()
        .Select(f => new GlyphAtlas(1, 1, Width(f) + 4, () => Decode(f), AlwaysVisible: true)).ToArray();

    internal static GlyphAtlas For(PromptFamily family) => Views[(int)family];
    private static int Width(PromptFamily family) => family == PromptFamily.Keyboard ? 1774 : 1536;
    private static int Height(PromptFamily family) => family == PromptFamily.Keyboard ? 887 : 1024;

    internal static HleRect Bounds(PromptFamily family)
    {
        int w = family == PromptFamily.Keyboard ? 258 : 236;
        int h = (int)Math.Round(w * (.625 * Height(family) / Width(family)));
        return new HleRect
        {
            X = 351 - w / 2, Y = 66 - h / 2, W = w, H = h, R = 128, G = 128, B = 128,
            AtlasWindow = new Vector4(0, 0, 1, (float)Height(family) / Width(family))
        };
    }

    private static byte[] Decode(PromptFamily family)
    {
        using var stream = typeof(ControllerArt).Assembly.GetManifestResourceStream($"Controllers.{family}.png");
        var image = ImageResult.FromStream(stream, ColorComponents.RedGreenBlueAlpha);
        if (image.Width != Width(family) || image.Height != Height(family))
            throw new InvalidDataException($"Unexpected dimensions for the {family} controller image.");
        int cell = For(family).CellSize;
        var data = new byte[cell * cell * 4];
        for (int y = 0; y < image.Height; y++)
        {
            int src = y * image.Width * 4;
            int dst = ((y + 2) * cell + 2) * 4;
            for (int x = 0; x < image.Width; x++, src += 4, dst += 4)
            {
                byte alpha = image.Data[src + 3];
                for (int channel = 0; channel < 3; channel++)
                    data[dst + channel] = (byte)((image.Data[src + channel] * alpha + 127) / 255);
                data[dst + 3] = alpha;
            }
        }
        return data;
    }
}
