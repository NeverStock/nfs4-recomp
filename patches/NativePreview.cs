using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Sdk;
using Game = Recompiled.nfs4_nfs4;

namespace Nfs4Port;

internal static class NativePreview
{
    private static NativeDraw setup, restore, secondarySetup, secondaryRestore;
    private static uint raceOwner;
    private static byte racePart;
    private static System.Numerics.Vector4 partDepth, archPlane;
    private static uint wheelVertices, wheelFace;
    internal static bool RecessLiner { get; private set; }

    // A few models reuse slot 3 for paint. Match the resident mesh check
    // before changing the projector's scratch copy of the coordinates.
    private static bool IsLiner(IMemory memory, uint mesh)
    {
        int count = memory.ReadU16(mesh + 2);
        uint faces = memory.ReadU32(mesh + 24);
        if (faces == 0 || count is 0 or > 4096) return false;
        for (int i = 0; i < count; ++i, faces += 12)
            if (!SurfaceRules.LinerMaterial(memory.ReadU8(faces + 2))) return false;
        return true;
    }
    private static bool InRace => raceOwner != 0;
    public static bool Capturing { get; private set; }

    public static void ResetMaterialState(bool afterScene) =>
        setup = restore = secondarySetup = secondaryRestore = new NativeDraw(0, afterScene);

    public static void Render(CpuContext cpu, IMemory memory)
    {
        NativeDrawBuilders.CheckFrameBackend();
        Capturing = true;
        ResetMaterialState(false);
        try { Game.R3DCar_InsertCarFacetMenuII__FP8Car_tObji(cpu, memory); }
        finally { Capturing = false; }
    }

    public static void RenderRacePart(CpuContext cpu, IMemory memory, uint owner)
    {
        // S4 is the byte offset in the 57-entry array of 3x3 part matrices.
        // Wheels can share both a texture and an origin, even on the same car.
        racePart = cpu.S4 % 36 == 0 && cpu.S4 / 36 < 57 ? (byte)(1 + cpu.S4 / 36) : (byte)0;
        // The translated projector consumes the two scratch arrays. Keep
        // the adjustment scoped to this draw, including a failed projection.
        uint axes = cpu.A0, origin = cpu.A1;
        Span<uint> part = stackalloc uint[12];
        bool changed = racePart != 0 && DesktopRace.PresentCarPart(cpu, memory, owner, part, out partDepth, out archPlane);
        wheelVertices = racePart is >= 48 and <= 57 ? memory.ReadU32(cpu.A2 + 16) : 0;
        raceOwner = owner;
        int replaced = 0;
        try
        {
            RecessLiner = racePart == 4 && IsLiner(memory, cpu.A2);
            if (changed)
                for (; replaced < 12; ++replaced)
                {
                    uint ptr = replaced < 9 ? axes + 4u * (uint)replaced : origin + 4u * (uint)(replaced - 9);
                    uint original = memory.ReadU32(ptr);
                    memory.WriteU32(ptr, part[replaced]);
                    part[replaced] = original;
                }
            Game.DrawC_PrimMenu__FP10matrixtdefP8coorddefP16Transformer_zObjP20Transformer_zOverlayiP13Draw_CarCache(cpu, memory);
        }
        finally
        {
            RecessLiner = false;
            raceOwner = 0; racePart = 0; partDepth = archPlane = default; wheelVertices = wheelFace = 0;
            for (int i = replaced - 1; i >= 0; --i)
                memory.WriteU32(i < 9 ? axes + 4u * (uint)i : origin + 4u * (uint)(i - 9), part[i]);
        }
    }

    public static void KeepMaterialState(CpuContext cpu, IMemory memory)
    {
        ushort page = (ushort)((cpu.A3 & 0x9ffu) | (cpu.A2 == 0 ? 0u : 0x200u));
        uint window = memory.ReadU32(cpu.SP + 0x10);
        bool afterScene = DesktopRace.CapturingCarEffects;
        var draw = window == 0 ? new NativeDraw(page, afterScene) : new NativeDraw(page,
            (byte)((-(short)memory.ReadU16(window + 4) & 255) >> 3),
            (byte)((-(short)memory.ReadU16(window + 6) & 255) >> 3),
            (byte)(memory.ReadU8(window) >> 3), (byte)(memory.ReadU8(window + 2) >> 3), afterScene);
        bool begin = cpu.A0 == cpu.S3 + 0x48;
        if (afterScene && (cpu.RA == 0x800c0758 || cpu.RA == 0x800c0780))
        {
            if (begin) secondarySetup = draw;
            else secondaryRestore = draw;
        }
        else if (begin) setup = draw;
        else restore = draw;
    }

    public static void SubmitGroup(CpuContext cpu, IMemory memory)
    {
        uint cache = cpu.T1;
        uint layer = memory.ReadU32(cache) + 4 * cpu.A0;
        LibGpu.MergeNativeSubpass(memory, memory.ReadU32(cache + 0x38), layer);
    }

    public static bool TryDrawFace(CpuContext cpu, IMemory memory)
    {
        if (!Capturing && !InRace) return false;
        uint cache = cpu.S1, face = cpu.T0, flags = cpu.T3;
        if (wheelVertices != 0) wheelFace = face;
        uint group = memory.ReadU32(cache + 0x38), depth = memory.ReadU32(cache + 0x3c);
        if ((cpu.S4 & 1) != 0)
        {
            uint tint = memory.ReadU32(cache + UiRules.ReflectionTintOffset(flags));
            // The race cache can carry a second environment map with its own texture window.
            if (InRace && memory.ReadU32(cache + 0x74) != 0)
            {
                uint normals = memory.ReadU32(cpu.S3 + 0x14);
                int column = memory.ReadU8(cache + 0x74), row = memory.ReadU8(cache + 0x75);
                int scroll = memory.ReadU8(cache + 0x84);
                HleVertex NormalVertex(uint screen, uint corner)
                {
                    uint normal = normals + (uint)memory.ReadU8(face + corner) * 6;
                    return Vertex(memory, cache, screen, tint, SurfaceRules.SecondaryU(column, (short)memory.ReadU16(normal + 2)),
                        SurfaceRules.SecondaryV(row, scroll, (short)memory.ReadU16(normal + 4)), depthBias: 0.25f);
                }
                QueueReflection(memory, group, depth, cache + 0x74, secondarySetup, secondaryRestore,
                    NormalVertex(0xc4, 3), NormalVertex(0xc8, 4), NormalVertex(0xcc, 5));
            }
            if (!InRace || memory.ReadU32(cache + 0x64) != 0)
            {
                int u = memory.ReadU8(cache + 0x64) + 64, v = memory.ReadU8(cache + 0x65);
                HleVertex NormalVertex(uint screen, uint normal) => Vertex(memory, cache, screen, tint,
                    InRace ? SurfaceRules.PrimaryU(u, u & 128, (sbyte)memory.ReadU8(normal + 0xd6))
                           : UiRules.PreviewUV(u, memory.ReadU8(normal + 0xd6)),
                    InRace ? SurfaceRules.PrimaryV(v, memory.ReadU8(normal + 0xd7)) : UiRules.PreviewUV(v, memory.ReadU8(normal + 0xd7)), depthBias: 0.25f);
                QueueReflection(memory, group, depth, cache + 0x64, setup, restore,
                    NormalVertex(0xc4, cpu.T2), NormalVertex(0xc8, cpu.T1), NormalVertex(0xcc, cpu.A2));
            }
        }

        uint materialIndex = memory.ReadU8(face + 2);
        // DrawC_Prim dispatches on options & 9. Only cases 8 and 9
        // have an overlay table. The menu helper also reads it for the
        // traffic skins (0x22), replacing their atlas row with zero.
        uint variant = InRace ? 0 : UiRules.PreviewVariant(cpu.A1);
        if (InRace && SurfaceRules.HasOverlays(cpu.S4) && cpu.S5 != 0)
            variant = SurfaceRules.Variant(memory.ReadU16(0x801207f8 + 2 * materialIndex), memory.ReadU16(face), flags);
        bool skin = SurfaceRules.UseSkin(InRace ? SurfaceRules.HasSkinShift(cpu.S4) : (cpu.S4 & 2) != 0, flags);
        int uOffset = 0, vOffset = 0;
        if (variant != 0)
        {
            uint overlay = cpu.S5 + SurfaceRules.OverlayOffset(materialIndex, variant);
            materialIndex += unchecked((uint)(short)memory.ReadU16(overlay));
            uOffset = memory.ReadU8(overlay + 2);
            vOffset = memory.ReadU8(overlay + 3);
        }
        else if (skin)
        {
            uOffset = memory.ReadU8(cache + 0x3ee);
            vOffset = memory.ReadU8(cache + 0x3ef);
        }

        uint material = memory.ReadU32(cache + 0x60) + materialIndex * 16;
        uint color = memory.ReadU32(cache + 0x8c);
        bool arch = InRace && racePart != 0 && SurfaceRules.ArchShade((uint)(racePart - 1), materialIndex, flags);
        if (arch) color = (color & 0xff000000u) | ((color & 0xfefefeu) >> 1);
        ushort materialFlags = memory.ReadU16(material + 0x0e);
        // The original face branches select damage, livery or a plate, in that order.
        bool licensePlate = InRace && SurfaceRules.UsePlate(variant, skin, materialFlags);
        if (licensePlate)
        {
            uint uv = cache + SurfaceRules.PlateOffset(materialFlags);
            uOffset = memory.ReadU8(uv);
            vOffset = memory.ReadU8(uv + 1);
        }
        HleVertex BaseVertex(uint screen, uint uv) => Vertex(memory, cache, screen, color,
            uOffset + memory.ReadU8(face + uv), vOffset + memory.ReadU8(face + uv + 1), arch ? partDepth.X : licensePlate ? 6f : 0f);
        QueueFace(memory, group, depth, Face(BaseVertex(0xc4, 6), BaseVertex(0xc8, 8), BaseVertex(0xcc, 10),
            memory.ReadU16(material + 2), memory.ReadU16(material + 6), (flags & 1) != 0));
        return true;
    }

    private static void QueueReflection(IMemory memory, uint group, uint depth, uint texture,
        in NativeDraw begin, in NativeDraw end, in HleVertex a, in HleVertex b, in HleVertex c)
    {
        QueueFace(memory, group, depth, end);
        QueueFace(memory, group, depth, Face(a, b, c, memory.ReadU16(texture + 2), memory.ReadU16(texture + 6), true));
        QueueFace(memory, group, depth, begin);
    }

    private static void QueueFace(IMemory memory, uint group, uint depth, in NativeDraw draw)
    {
        if (!InRace) LibGpu.QueueNativeDraw(memory, group + 4 * depth, draw);
        else if (!LibGpu.TryQueueNativeSubpass(group, depth, draw))
            DesktopRace.QueueCarEffectWithoutGroup(memory, draw);
    }

    private static NativeDraw Face(HleVertex a, HleVertex b, HleVertex c, ushort palette, ushort page, bool blended)
    {
        bool perspective = a.HasGteZ && b.HasGteZ && c.HasGteZ;
        a.HasGteZ = b.HasGteZ = c.HasGteZ = perspective;
        if (!perspective) a.Z = b.Z = c.Z = 1;
        var material = new PrimFlags { Textured = true, SemiTrans = blended, TPage = page, Clut = palette };
        return NativeDraw.Triangle(a, b, c, material, afterScene: InRace);
    }

    private static HleVertex Vertex(IMemory memory, uint cache, uint screen, uint color, int u, int v, float depthBias = 0)
    {
        ushort uv = (ushort)((byte)u | (byte)v << 8);
        if (!InRace) return NativeDrawBuilders.ProjectedVertex(memory, cache + screen, color, uv);

        int register = 12 + (int)(screen - 0xc4) / 4;
        var vertex = NativeEffects.ProjectedVertex(register, color, uv);
        vertex.WorldDepthScale = 0.25f;
        vertex.DepthOwner = raceOwner;
        vertex.ModelPart = racePart;
        vertex.WorldDepthBias = depthBias + (racePart == 6 ? 0 : partDepth.X);
        if (wheelVertices != 0)
        {
            // Base colour and both reflection layers must agree on the
            // depth of each vertex, including the rotating tyre shoulder.
            uint point = wheelVertices + 6u * memory.ReadU8(wheelFace + (uint)(register - 9));
            float x = (short)memory.ReadU16(point), y = (short)memory.ReadU16(point + 2), z = (short)memory.ReadU16(point + 4);
            vertex.WorldDepthBias += partDepth.Y * x + partDepth.Z * y + partDepth.W * z;
            vertex.ClipDistance = archPlane.X * x + archPlane.Y * y + archPlane.Z * z + archPlane.W;
        }
        return vertex;
    }
}
