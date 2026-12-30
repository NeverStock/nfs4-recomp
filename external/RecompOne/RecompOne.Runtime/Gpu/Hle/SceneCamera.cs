using System.Numerics;

namespace RecompOne.Runtime.Hle;

// World units and projection agree with scene_geometry::track_transform and
// clip_basis. Each view owns its camera, independently of the active game camera.
public readonly record struct SceneCamera(int X, int Y, int Z, Matrix4x4 Axes, Vector4 Lens, int Generation)
{
    internal bool CanBlend(in SceneCamera prior)
    {
        if (Generation == 0 || Generation != prior.Generation || Lens != prior.Lens ||
            Lens.X == 0 || Lens.Y == 0 || Displacement(prior).LengthSquared() > 512 * 512) return false;
        if (!Matrix4x4.Invert(Axes, out var inverse)) return false;
        var turn = inverse * prior.Axes;
        // Reject camera cuts, reversed bases and degenerate snapshots.
        if (turn.GetDeterminant() is not (> .9f and < 1.1f)) return false;
        float trace = turn.M11 + turn.M22 + turn.M33;
        if (trace > 2.88f) return true;
        // A wall can move the chase camera sideways by almost two metres in
        // one tick. Allow up to 30 degrees only if the two forward rays still
        // track the same nearby subject. Keep cuts and in-place turns instant.
        if (!(trace > 2.73205f)) return false;
        static Vector3 Forward(in Matrix4x4 axes) =>
            Vector3.Normalize(new Vector3(axes.M13, axes.M23, axes.M33));
        var shift = Displacement(prior);
        var change = Forward(Axes) - Forward(prior.Axes);
        const float unitsPerMetre = 64f;
        // Minimise the separation of the two points at equal distance d
        // along the old and new rays. Reject parallel or divergent views.
        float norm = change.LengthSquared();
        if (norm < 1e-6f) return false;
        float d = -Vector3.Dot(shift, change) / norm;
        return d >= 2 * unitsPerMetre && d <= 7 * unitsPerMetre &&
            (shift + d * change).LengthSquared() <= (.75f * unitsPerMetre) * (.75f * unitsPerMetre);
    }

    private Vector3 Displacement(in SceneCamera old) =>
        new(((long)X - old.X) / 1024f, ((long)Y - old.Y) / 1024f, ((long)Z - old.Z) / 1024f);

    // The game's view contains nonuniform projection scale, a flipped
    // axis and sometimes a small shear. Only the orthonormal part is a
    // rotation. Keep the remaining linear map in camera coordinates.
    private static Quaternion Orientation(in Matrix4x4 axes, out Matrix4x4 stretch)
    {
        var forward = Vector3.Normalize(new Vector3(axes.M13, axes.M23, axes.M33));
        var right = Vector3.Normalize(Vector3.Cross(new Vector3(axes.M12, axes.M22, axes.M32), forward));
        var up = Vector3.Cross(forward, right);
        var rotation = new Matrix4x4(right.X, up.X, forward.X, 0,
                                     right.Y, up.Y, forward.Y, 0,
                                     right.Z, up.Z, forward.Z, 0,
                                     0, 0, 0, 1);
        stretch = Matrix4x4.Transpose(rotation) * axes;
        return Quaternion.Normalize(Quaternion.CreateFromRotationMatrix(rotation));
    }

    internal Matrix4x4 Relative(in SceneCamera previous, float weight)
    {
        if (weight >= 1f) return Matrix4x4.Identity;
        var pose = Axes;
        var delta = Matrix4x4.Identity;
        if (Axes != previous.Axes)
        {
            if (!Matrix4x4.Invert(Axes, out var inverse)) return Matrix4x4.Identity;
            if (weight <= 0f) pose = previous.Axes;
            else
            {
                var from = Orientation(previous.Axes, out var a);
                var to = Orientation(Axes, out var b);
                var turn = Quaternion.Normalize(Quaternion.Slerp(from, to, weight));
                pose = Matrix4x4.CreateFromQuaternion(turn) * Matrix4x4.Lerp(a, b, weight);
            }
            delta = inverse * pose;
        }
        delta.Translation = Vector3.TransformNormal(Displacement(previous) * (1 - weight), pose);
        return delta;
    }

    internal Matrix4x4 Reproject(in Matrix4x4 basis, in Matrix4x4 delta)
    {
        // Preserve the exact slope and constant bias used by each depth layer,
        // including the slight offset of road markings.
        float slope = MathF.Abs(basis.M14) > MathF.Abs(basis.M24)
            ? (MathF.Abs(basis.M14) > MathF.Abs(basis.M34) ? basis.M13 / basis.M14 : basis.M33 / basis.M34)
            : (MathF.Abs(basis.M24) > MathF.Abs(basis.M34) ? basis.M23 / basis.M24 : basis.M33 / basis.M34);
        if (!float.IsFinite(slope)) return basis;
        var result = basis;
        for (int i = 0; i < 4; ++i)
        {
            float z = basis[i, 3];
            var v = new Vector3((basis[i, 0] - Lens.Z * z) / Lens.X, (basis[i, 1] - Lens.W * z) / Lens.Y, z);
            v = i == 3 ? Vector3.Transform(v, delta) : Vector3.TransformNormal(v, delta);
            result[i, 0] = v.X * Lens.X + Lens.Z * v.Z;
            result[i, 1] = v.Y * Lens.Y + Lens.W * v.Z;
            result[i, 2] = basis[i, 2] + (v.Z - z) * slope;
            result[i, 3] = v.Z;
        }
        return result;
    }
}
