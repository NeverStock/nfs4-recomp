using System.Numerics;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class HudRadar
{
    // The second 23-unit half is mirrored by the HUD. Use the same origin
    // for the player arrow, the range rings and the moving contacts.
    private const int HalfWidth = 23, Height = 48;
    private const int Scale = 8, Pad = 2, Inner = Height * Scale, Size = Inner + 2 * Pad;
    private static readonly GlyphAtlas Near = new(1, 1, Size, () => Rasterize(true));
    private static readonly GlyphAtlas Wide = new(1, 1, Size, () => Rasterize(false));

    internal static GlyphAtlas For(uint variant, int width, int height) =>
        width == HalfWidth && height == Height ? (variant == 1 ? Near : Wide) : null;

    // Hud_BuildRadar selects the range and the contacts, including police
    // indicators. Use the same X/-Z basis without the guest's integer shifts.
    internal readonly record struct Projection(int X, int Z, Vector2 Across, Vector2 Along)
    {
        public static Projection Read(IMemory memory, uint player, bool mirror)
        {
            uint car = memory.ReadU32(0x80110570 + player * 0x110);
            if (car == 0) return default;
            int Field(uint offset) => (int)memory.ReadU32(car + offset);
            return new(Field(0xa0), Field(0xa8),
                new Vector2(Field(0xf0), Field(0x108)) / (mirror ? -65536f : 65536f),
                new Vector2(Field(0xf8), Field(0x110)) / 131072f);
        }

        public Vector2? Project(IMemory memory, uint car, uint variant)
        {
            if (car == 0 || Across == default && Along == default) return null;
            long x = (int)memory.ReadU32(car + 0xa0), z = (int)memory.ReadU32(car + 0xa8);
            var delta = new Vector2(x - X, Z - z) / (variant == 1 ? 65536f : 262144f);
            return new Vector2(HalfWidth + Vector2.Dot(delta, Across), Height / 2 + Vector2.Dot(delta, Along));
        }
    }

    private static byte[] Rasterize(bool near)
    {
        static float Coverage(float inside) => Math.Clamp(.5f + inside * Scale, 0, 1);
        var pixels = new byte[Size * Size * 4];
        for (int row = 0; row < Inner; ++row)
        for (int col = 0; col < Inner; ++col)
        {
            float x = HalfWidth * (1 - (col + .5f) / Inner);
            float y = (row + .5f) / Scale - Height / 2;
            float r = MathF.Sqrt(x * x + y * y);
            float outer = Coverage(.39f - MathF.Abs(r - 20));
            float ringDistance = near ? MathF.Abs(r - 12) :
                MathF.Abs(r - 5 * Math.Clamp(MathF.Round(r / 5), 1, 3));
            float rings = Coverage(.29f - ringDistance);
            float axis = MathF.Min(x, MathF.Abs(y));
            float crosshair = Coverage(.21f - axis) * Coverage(20 - r);
            float ticks = Coverage(.4f - MathF.Min(axis, MathF.Abs(x - MathF.Abs(y)) * .707107f))
                * Coverage(1.2f - MathF.Abs(r - 20));
            float grid = MathF.Max(MathF.Max(.45f * crosshair, .57f * rings), MathF.Max(.8f * outer, ticks));
            float glow = Math.Clamp(1 - r / 22, 0, 1);
            var color = new Vector4(3, 8, 12, 148) + glow * new Vector4(1, 8, 10, 20)
                + grid * new Vector4(88, 121, 136, 86);

            // Mirroring this half forms a small, outlined heading chevron.
            float arrow = MathF.Min((y + 3.8f - x * 2.05f) * .438f, (.85f + .54f * x - y) * .88f);
            color = Vector4.Lerp(color, new Vector4(1, 9, 9, 249), Coverage(arrow + .53f));
            color = Vector4.Lerp(color, new Vector4(104, 250, 174, 255), Coverage(arrow));
            int offset = ((row + Pad) * Size + col + Pad) * 4;
            pixels[offset] = (byte)MathF.Round(color.X);
            pixels[offset + 1] = (byte)MathF.Round(color.Y);
            pixels[offset + 2] = (byte)MathF.Round(color.Z);
            pixels[offset + 3] = (byte)MathF.Round(color.W);
        }
        return pixels;
    }
}
