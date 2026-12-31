using System.Numerics;
using System.Runtime.InteropServices;
using RecompOne.Runtime.Hle;

namespace RecompOne.Runtime.Interp;

// A frame owns all the references to its effects. Never retain a light
// across a cut, or replay it when the game has switched it off.
internal sealed class LightMotion
{
    private readonly Dictionary<(ulong, GraphOp), int> _parts = new();

    internal bool IsEmpty => _parts.Count == 0;

    internal void Clear() => _parts.Clear();

    internal void Track(ulong key, GraphOp op, int slot)
    {
        // Ambiguous identities are not safe to interpolate.
        if (!_parts.TryAdd((key, op), slot)) _parts[(key, op)] = -1;
    }

    private bool Find(ulong key, GraphOp op, out int slot) =>
        _parts.TryGetValue((key, op), out slot) && slot >= 0;

    internal static HleRect Star(in RectRecord current, FrameGraph old, float t)
    {
        var r = current.Rect;
        if (!old.Lights.Find(current.Flags.LightKey, GraphOp.Rect, out int i)) return r;
        ref var p = ref CollectionsMarshal.AsSpan(old.Rects)[i];
        // The display buffers can be 320 pixels apart in the same frame pair.
        float dx = (p.Rect.X - p.OffsetX) - (r.X - current.OffsetX);
        float dy = (p.Rect.Y - p.OffsetY) - (r.Y - current.OffsetY);
        if (dx * dx + dy * dy < 128 * 128)
        {
            r.X += (1 - t) * dx;
            r.Y += (1 - t) * dy;
        }
        return r;
    }

    internal static void Triangle(ref TriRecord r, FrameGraph graph, FrameGraph old, float t)
    {
        if (r.Flags.LampView != 0)
        {
            if (Lamp(graph, r.Flags.LampView, r.A.Camera, out var pose))
            {
                pose.Apply(ref r.A);
                pose.Apply(ref r.B);
                pose.Apply(ref r.C);
            }
            return;
        }
        if (!old.Lights.Find(r.Flags.LightKey, GraphOp.Tri, out int i)) return;
        ref var p = ref CollectionsMarshal.AsSpan(old.Tris)[i];
        if (r.Flags.Textured != p.Flags.Textured ||
            (r.Flags.Textured && (r.Flags.TPage != p.Flags.TPage || r.Flags.Clut != p.Flags.Clut ||
                                  r.A.U != p.A.U || r.A.V != p.A.V)) ||
            !Near(r.A, p.A) || !Near(r.B, p.B) || !Near(r.C, p.C)) return;
        Blend(ref r.A, p.A, t);
        Blend(ref r.B, p.B, t);
        Blend(ref r.C, p.C, t);
    }

    internal static void Line(ref LineRecord r, FrameGraph graph, FrameGraph old, float t)
    {
        if (r.Flags.LampView != 0)
        {
            if (Lamp(graph, r.Flags.LampView, r.A.Camera, out var pose))
            {
                pose.Apply(ref r.A, r.OffsetX, r.OffsetY);
                pose.Apply(ref r.B, r.OffsetX, r.OffsetY);
            }
            return;
        }
        if (!old.Lights.Find(r.Flags.LightKey, GraphOp.Line, out int i)) return;
        var p = old.Lines[i];
        p.A.X += r.OffsetX - p.OffsetX;
        p.A.Y += r.OffsetY - p.OffsetY;
        p.B.X += r.OffsetX - p.OffsetX;
        p.B.Y += r.OffsetY - p.OffsetY;
        if (!Near(r.A, p.A) || !Near(r.B, p.B)) return;
        Blend(ref r.A, p.A, t);
        Blend(ref r.B, p.B, t);
    }

    private static bool Near(in HleVertex a, in HleVertex b) =>
        MathF.Abs(a.X - b.X) < 96 && MathF.Abs(a.Y - b.Y) < 96;

    private static void Blend(ref HleVertex a, in HleVertex p, float t)
    {
        a.X = float.Lerp(p.X, a.X, t);
        a.Y = float.Lerp(p.Y, a.Y, t);
        a.R = (byte)MathF.Round(float.Lerp(p.R, a.R, t));
        a.G = (byte)MathF.Round(float.Lerp(p.G, a.G, t));
        a.B = (byte)MathF.Round(float.Lerp(p.B, a.B, t));
    }

    // Reproject the actual 3D source with the same camera as the track.
    // Keep its authored, screen-facing rays and halo in a single depth plane,
    // even across a change from the four- to the eight-sided mesh.
    private readonly record struct LampPose(float Scale, float X, float Y, float Depth)
    {
        internal void Apply(ref HleVertex v, int ox = 0, int oy = 0)
        {
            v.X = (v.X - ox) * Scale + X + ox;
            v.Y = (v.Y - oy) * Scale + Y + oy;
            v.Depth = Depth;
            v.WorldDepthBias = MathF.Min(Depth * .005f, 2f);
        }
    }

    private static bool Lamp(FrameGraph graph, byte view, Vector3 center, out LampPose pose)
    {
        pose = default;
        foreach (var scene in graph.Scenes)
        {
            if (scene.ViewId + 1 != view || scene.Weight >= 1) continue;
            var moved = Vector3.Transform(center, scene.Delta);
            if (!(center.Z > 0 && moved.Z > 0)) return false;
            var lens = scene.Camera.Lens;
            float scale = center.Z / moved.Z;
            pose = new(scale,
                160 * ((1 + lens.Z) * (1 - scale) + lens.X * (moved.X - center.X) / moved.Z),
                120 * ((1 - lens.W) * (1 - scale) - lens.Y * (moved.Y - center.Y) / moved.Z),
                moved.Z);
            return true;
        }
        return false;
    }
}
