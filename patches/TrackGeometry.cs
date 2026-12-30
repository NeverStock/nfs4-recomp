using System.Numerics;
using RecompOne.Runtime;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;

namespace Nfs4Port;

public static class TrackGeometry
{
    private static readonly Vector3[] corners = new Vector3[4];
    private static readonly Dictionary<uint, Vector3> vertices = new();
    private static int nextCorner, transform;
    private static float scale, depthBias, projection, centerX, centerY;
    private static (int X, int Y, int Z) meshOrigin;

    public static void SetMeshOrigin(IMemory memory, uint position, uint camera, int shift)
    {
        int Offset(uint axis) => unchecked((int)(memory.ReadU32(position + axis) - memory.ReadU32(camera + axis))) >> shift;
        meshOrigin = (Offset(0), Offset(4), Offset(8));
    }

    public static void ClearMeshOrigin() => meshOrigin = default;

    public static float WorldScale(IMemory memory, uint cache) =>
        memory.ReadU32(cache + 0xEC) == memory.ReadU32(0x8013EAA4) ? 4f : 1f;

    // All parts of a car share its ordering table, including lens overlays,
    // body panels and wheel-arch shadows. The CPU's S3 holds the Car_tObj pointer.
    public static void DrawCarPart(CpuContext cpu, IMemory memory, Action<CpuContext, IMemory> draw)
    {
        uint previous = PgxpGte.ProjectionOwner;
        try
        {
            PgxpGte.ProjectionOwner = cpu.S3;
            draw(cpu, memory);
        }
        finally
        {
            PgxpGte.ProjectionOwner = previous;
        }
    }

    public static void ProjectCorner(ref int index, float worldScale, float bias = 0f)
    {
        Gte.Rtps(12, false, worldScale);
        CaptureCorner(ref index, worldScale, bias);
    }

    // Each mesh vertex is local and signed. The extended draw distance can put
    // its origin or the sum outside the original 16-bit GTE input registers.
    public static void ProjectMeshCorner(ref int index, float worldScale, uint xy, uint z)
    {
        Gte.Rtps(12, false, worldScale, meshOrigin.X + (short)xy,
            meshOrigin.Y + (short)(xy >> 16), meshOrigin.Z + (short)z);
        CaptureCorner(ref index, worldScale, 0f);
    }

    private static void CaptureCorner(ref int index, float worldScale, float bias)
    {
        if (!Pgxp.MemoryTracking) return;
        if (bias != 0f) PgxpGte.SetLastSurfaceDecal(bias);
        int corner = index++ & 3;
        corners[corner] = Gte.ProjectedCamera;
        if (corner == 0)
        {
            nextCorner = 0;
            scale = worldScale;
            depthBias = bias;
            transform = PgxpGte.Sxy2.Transform;
        }
    }

    public static void LoadCorner(uint address)
    {
        if (!Pgxp.MemoryTracking || nextCorner >= 4) return;
        if (nextCorner == 0)
        {
            vertices.Clear();
            projection = Gte.ReadControl(26) & 0xFFFF;
            centerX = (int)Gte.ReadControl(24) / 65536f;
            centerY = (int)Gte.ReadControl(25) / 65536f;
        }
        vertices[address] = corners[nextCorner++];
    }

    public static void Midpoint(uint dest, uint a, uint b)
    {
        if (Pgxp.MemoryTracking && vertices.TryGetValue(a, out var p) && vertices.TryGetValue(b, out var q))
            vertices[dest] = (p + q) * .5f;
    }

    // License text is a separate mesh recessed behind the body panel by several model units.
    // The original car ordering table deliberately paints it over that panel.
    public static void LicensePlate(IMemory memory, uint packet)
    {
        if (!Pgxp.MemoryTracking) return;
        for (uint offset = 8; offset <= 24; offset += 8)
        {
            uint address = packet + offset, word = memory.ReadU32(address);
            if (!PgxpMemory.TryProjected(address, word, out var v)) continue;
            v.WorldDepthBias = 6f;
            PgxpMemory.Store(address, in v, word);
        }
    }

    public static void PrepareFace(CpuContext cpu, IMemory memory, bool quad)
    {
        if (!Pgxp.MemoryTracking) return;
        Store(memory, cpu.A1);
        Store(memory, cpu.A2);
        Store(memory, cpu.A3);
        if (quad) Store(memory, memory.ReadU32(cpu.SP + 16));
    }

    private static void Store(IMemory memory, uint vertex)
    {
        if (!vertices.TryGetValue(vertex, out var camera)) return;
        uint address = vertex + 8;
        uint word = memory.ReadU32(address);
        PgxpMemory.TryProjected(address, word, out var p);
        // Subdivision runs its second projection at four times the original coordinate scale.
        // Project the unrounded midpoint directly, using the same near limit in original units.
        float w = MathF.Max(projection * .125f, camera.Z);
        if (w <= 0f) return;
        float factor = projection / w;
        p.X = centerX + camera.X * factor;
        p.Y = centerY + camera.Y * factor;
        p.Z = w;
        p.Transform = transform;
        p.WorldDepthScale = scale;
        p.Camera = camera;
        p.ScreenSpace = false;
        p.WorldDepthBias = depthBias;
        p.DepthOwner = 0;
        p.SurfaceDecal = depthBias != 0f;
        p.Value = p.ProjectedWord = word;
        p.Flags = PgxpFlags.ValidAll;
        PgxpMemory.Store(address, in p, word);
    }
}
