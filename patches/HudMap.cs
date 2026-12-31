using System.Numerics;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

// The 48-unit map texture is clipped to a 45-unit view. The HUD applies
// mirroring, the three-unit offset and the player's viewport at draw time.
internal static class HudMap
{
    private const int Scale = 8, Pad = 2, Size = 48 * Scale + 2 * Pad;
    private const int SectionWords = 8;

    internal readonly record struct Projection(int DivX, int DivZ, int Cos, int Sin, int X, int Y)
    {
        // Hud_BuildMapMarkers uses the road section's X/Z coordinates and a
        // 16.16 rotation. Keep the fractions until the stroke is rasterized.
        public Vector2 Project(int x, int z)
        {
            float u = (float)x / DivX, v = (float)z / DivZ;
            return new(22.5f + X + (Cos * u - Sin * v) / 65536,
                       25.5f - Y - (Sin * u + Cos * v) / 65536);
        }
    }

    // The renderer retains each uploaded atlas. Bound the total number of
    // distinct layouts, including reversed courses and modified road data.
    private const int MaxLayouts = 64;
    private static readonly List<Layout> Layouts = [];

    private sealed record Layout(uint Course, Projection Transform, (uint X, uint Z)[] Road,
        Vector2[] Points, GlyphAtlas Atlas)
    {
        public bool Matches(ReadOnlySpan<uint> sections)
        {
            if (Road.Length * SectionWords != sections.Length) return false;
            for (int i = 0; i < Road.Length; ++i)
                if (Road[i].X != sections[i * SectionWords] || Road[i].Z != sections[i * SectionWords + 2])
                    return false;
            return true;
        }
    }

    internal static bool TryGet(IMemory m, uint gp, uint shape, out GlyphAtlas route) =>
        TryGet(m, gp, shape, out route, out _);

    internal static bool TryGet(IMemory m, uint gp, uint shape, out GlyphAtlas route,
        out ReadOnlyMemory<Vector2> points)
    {
        route = null;
        points = default;
        if (m.ReadU16(shape + 16) != 48 || m.ReadU16(shape + 18) != 48) return false;
        uint road = m.ReadU32(0x8013dab4), count = m.ReadU32(0x8013dabc);
        if (road == 0 || count is < 3 or > 8192 || m is not PSMemory ram ||
            !ram.TryWords(road, (int)count * SectionWords, out var sections)) return false;

        uint course = m.ReadU32(0x801144e0);
        int Param(uint offset) => (int)m.ReadU32(gp + offset);
        var projection = new Projection(Param(0x1418), Param(0x141c), Param(0x13ec), Param(0x13f0),
            Param(0x1420), Param(0x1424));
        if (projection.DivX == 0 || projection.DivZ == 0 || (projection.Cos | projection.Sin) == 0) return false;

        // A race transition may reuse the same RAM for different geometry.
        // Check only the coordinates that affect the map, without allocating.
        foreach (var layout in Layouts)
        {
            if (layout.Course != course || layout.Transform != projection || !layout.Matches(sections)) continue;
            route = layout.Atlas;
            points = layout.Points;
            return true;
        }
        if (Layouts.Count >= MaxLayouts || !IsUsable(projection, sections)) return false;
        var created = Create(course, projection, sections);
        Layouts.Add(created);
        route = created.Atlas;
        points = created.Points;
        return true;
    }

    internal static Vector2? Marker(ReadOnlySpan<Vector2> points, int section, bool mirror)
    {
        if ((uint)section >= (uint)points.Length) return null;
        var center = points[section];
        // The mirrored 48-unit texture also shifts three units to the left.
        if (mirror) center.X = 45 - center.X;
        return center;
    }

    // Avoid populating the cache or allocating arrays for partially loaded
    // sections. A usable route must have at least one drawable segment.
    private static bool IsUsable(Projection transform, ReadOnlySpan<uint> sections)
    {
        Vector2 previous = default;
        bool visible = false;
        for (int i = 0; i < sections.Length; i += SectionWords)
        {
            var point = transform.Project((int)sections[i], (int)sections[i + 2]);
            if (point.X is < -2 or > 50 || point.Y is < -2 or > 50) return false;
            if (i > 0 && Drawable(Vector2.DistanceSquared(point, previous))) visible = true;
            previous = point;
        }
        return visible;
    }

    private static bool Drawable(float lengthSquared) => lengthSquared is >= 1e-8f and <= 16;

    private static Layout Create(uint course, Projection transform, ReadOnlySpan<uint> sections)
    {
        // Copy the geometry on the simulation thread. Texture upload can run
        // after the next course has already started loading into game memory.
        var points = new Vector2[sections.Length / SectionWords];
        var road = new (uint X, uint Z)[points.Length];
        for (int i = 0; i < points.Length; ++i)
        {
            uint x = sections[i * SectionWords], z = sections[i * SectionWords + 2];
            road[i] = (x, z);
            points[i] = transform.Project((int)x, (int)z);
        }
        return new Layout(course, transform, road, points, new GlyphAtlas(1, 1, Size, () => Rasterize(points)));
    }

    internal static byte[] Rasterize(Vector2[] points)
    {
        // Accumulate the nearest segment before adding the dark outline so
        // adjacent sections and crossings don't draw over each other's edges.
        var distance = new float[Size * Size];
        Array.Fill(distance, 4f);
        const int radius = 2 * Scale;
        for (int i = 0; i < points.Length; ++i)
        {
            Vector2 a = points[i], b = points[(i + 1) % points.Length];
            if (Drawable(Vector2.DistanceSquared(a, b))) Stroke(a, b);
        }

        void Stroke(Vector2 a, Vector2 b)
        {
            Vector2 d = b - a;
            float length2 = d.LengthSquared();
            Vector2 lo = Vector2.Min(a, b) * Scale, hi = Vector2.Max(a, b) * Scale;
            for (int y = Math.Max(0, (int)lo.Y - radius); y <= Math.Min(48 * Scale - 1, (int)hi.Y + radius); ++y)
            for (int x = Math.Max(0, (int)lo.X - radius); x <= Math.Min(48 * Scale - 1, (int)hi.X + radius); ++x)
            {
                var delta = new Vector2(x + .5f, y + .5f) / Scale - a;
                float t = Math.Clamp(Vector2.Dot(delta, d) / length2, 0, 1);
                ref float sample = ref distance[(y + Pad) * Size + x + Pad];
                sample = MathF.Min(sample, (delta - t * d).LengthSquared());
            }
        }

        // The timing line crosses the road at the lap boundary. Derive its
        // normal from the adjacent sections so the same projection handles
        // track rotation, reverse direction and the mirrored display.
        if (points.Length >= 3 && Drawable(Vector2.DistanceSquared(points[^1], points[0])) &&
            Drawable(Vector2.DistanceSquared(points[0], points[1])))
        {
            Vector2 tangent = points[1] - points[^1];
            if (tangent.LengthSquared() > 1e-8f)
            {
                Vector2 normal = Vector2.Normalize(new Vector2(-tangent.Y, tangent.X));
                Stroke(points[0] - 2.36f * normal, points[0] + 2.36f * normal);
            }
        }

        // The original grid has a seven-unit pitch, with different horizontal
        // and vertical origins. Keep the grid behind the outlined route.
        var pixels = new byte[Size * Size * 4];
        for (int y = 0; y < 48 * Scale; ++y)
        for (int x = 0; x < 48 * Scale; ++x)
        {
            int index = (y + Pad) * Size + x + Pad;
            float d = MathF.Sqrt(distance[index]);
            float line = Math.Clamp((.87f - d) * Scale + .5f, 0, 1);
            float edge = Math.Clamp((1.75f - d) * Scale + .5f, 0, 1);
            float gridX = MathF.Abs((x + 4 * Scale) % (7 * Scale) + .5f - 3.5f * Scale);
            float gridY = MathF.Abs((y + 3 * Scale) % (7 * Scale) + .5f - 3.5f * Scale);
            float grid = Math.Clamp(.21f * Scale + .5f - MathF.Min(gridX, gridY), 0, 1);
            int offset = 4 * index;
            pixels[offset] = (byte)MathF.Round(float.Lerp(3 + grid * 12, 2, edge) + line * 211);
            pixels[offset + 1] = (byte)MathF.Round(float.Lerp(8 + grid * 19, 4, edge) + line * 218);
            pixels[offset + 2] = (byte)MathF.Round(float.Lerp(12 + grid * 23, 5, edge) + line * 224);
            pixels[offset + 3] = (byte)MathF.Round(float.Lerp(148, 255, edge));
        }
        return pixels;
    }
}
