using System.Numerics;
using RecompOne.Runtime;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;
using Game = Recompiled.nfs4_nfs4;

namespace Nfs4Port;

internal static partial class NativeEffects
{
    internal enum LightPart { Disc, Lens, Solid, Ring, Opaque, Quad, Ray, Fan, Spike, Octagon, Beam }

    // Only the simulation thread enters the game builders. The render
    // thread receives values copied into each command, never these fields.
    private static Vector3 lamp;
    private static Vector2 lampScreen;
    private static ulong carLight;
    private static uint carPiece;
    private static readonly uint[] skyPieces = new uint[Enum.GetValues<LightPart>().Length];

    internal static void BeginSkyLights() => Array.Clear(skyPieces);
    private static ulong ViewKey => (ulong)DesktopRace.LightView << 62;
    internal static ulong StarKey(uint index) => ViewKey | 1UL << 60 | (ulong)index << 1;

    public static void CarLight(CpuContext cpu, IMemory memory)
    {
        var previous = carLight;
        var previousPiece = carPiece;
        // Both cars can share a model and both lamps can share a colour.
        // S3 points at the individual lamp definition within that model.
        carLight = ViewKey | 2UL << 60 | (ulong)(PgxpGte.ProjectionOwner & 0x1fffff) << 39 |
                   (ulong)(cpu.S3 & 0x1fffff) << 18 | (ulong)(cpu.A0 & 0x1ff) << 9;
        carPiece = 0;
        try { Game.Flare_CarShapedHalo__FiP7COORD16N21siP15Draw_FlareCache(cpu, memory); }
        finally { carLight = previous; carPiece = previousPiece; }
    }

    internal static PrimFlags TagLight(PrimFlags flags, LightPart part)
    {
        // Bit zero is reserved for the second triangle of a quad.
        if (lamp.Z > 0) flags.LampView = DesktopRace.LightView;
        else if (carLight != 0)
            flags.LightKey = carLight | (ulong)part << 5 | (carPiece++ << 1);
        else if (DesktopRace.BuildingHorizon)
            flags.LightKey = ViewKey | 3UL << 60 | (ulong)part << 48 | (skyPieces[(int)part]++ << 1);
        return flags;
    }

    private static PrimFlags LightMaterial(LightPart part) =>
        TagLight(new PrimFlags { Gouraud = true, SemiTrans = true }, part);

    public static void TrackLight(CpuContext cpu, IMemory memory, Action<CpuContext, IMemory> build)
    {
        uint view = cpu.A0, position = cpu.A3;
        // Keep the unrounded camera-relative coordinates of the light.
        // The legacy halo code truncates each component before rotation.
        double x = 0, y = 0, z = 0;
        for (uint axis = 0; axis < 3; axis++)
        {
            double delta = unchecked((int)(memory.ReadU32(position + 4*axis) - memory.ReadU32(view + 8 + 4*axis)));
            x += delta * (int)memory.ReadU32(view + 0x44 + 12*axis);
            y -= delta * (int)memory.ReadU32(view + 0x48 + 12*axis);
            z += delta * (int)memory.ReadU32(view + 0x4c + 12*axis);
        }
        var previous = lamp;
        var previousScreen = lampScreen;
        lamp = new((float)(x / (65536 * 1024)), (float)(y / (65536 * 1024)), EffectRules.LampDepth(z));
        float f = (Gte.ReadControl(26) & 65535) / lamp.Z;
        lampScreen = new((int)Gte.ReadControl(24) / 65536f + f * lamp.X,
                         (int)Gte.ReadControl(25) / 65536f + f * lamp.Y);
        try { build(cpu, memory); }
        finally { lamp = previous; lampScreen = previousScreen; }
    }

    private static HleVertex LightCenter(IMemory memory, uint address, uint tint)
    {
        var v = MemoryVertex(memory, address, tint);
        if (lamp.Z > 0)
        {
            v.X = lampScreen.X;
            v.Y = lampScreen.Y;
        }
        return v;
    }

    internal static HleVertex LightVertex(HleVertex vertex)
    {
        if (lamp.Z > 0)
        {
            vertex.Camera = lamp;
            vertex.Depth = lamp.Z;
            vertex.WorldDepthScale = 1;
            vertex.WorldDepthBias = EffectRules.LampBias(lamp.Z);
        }
        return vertex;
    }
}
