using System.Runtime.CompilerServices;
using RecompOne.Runtime;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;
using RecompOne.Runtime.Sdk;
using Game = Recompiled.nfs4_nfs4;

namespace Nfs4Port;

internal static partial class NativeEffects
{
    public static bool DrawingSpikeBelt { get; private set; }

    public static void BuildSpikeBelt(CpuContext cpu, IMemory memory)
    {
        const uint TrackMaterials = 0x8011f448;
        uint descriptor = cpu.A0 + 0xfcu;
        uint previous = memory.ReadU32(descriptor);
        // The native terrain pass does not populate the legacy quad builder's material cache.
        memory.WriteU32(descriptor, TrackMaterials);
        DrawingSpikeBelt = true;
        try { Game.func_800C7BC8(cpu, memory); }
        finally
        {
            DrawingSpikeBelt = false;
            memory.WriteU32(descriptor, previous);
        }
    }

    public static void WeatherBlend(IMemory memory) =>
        Queue(memory, new NativeDraw(0x20, 0, 0, 0, 0, afterScene: true));

    public static void SpikeBeltQuad(CpuContext cpu, IMemory memory)
    {
        uint cache = cpu.S0, texture = cpu.S2, sp = cpu.SP;
        int depth = (int)memory.ReadU32(cache + 0x94);
        if (depth == 0 || !EffectRules.InRange(depth, (int)memory.ReadU32(0x8013ea98))) return;

        Gte.Write(8, memory.ReadU32(sp + 0x54));
        uint colors = memory.ReadU32(0x8013db0c);
        uint last = Color(0x2e);
        Gte.Write(6, last);
        Gte.Dpcs(12, false);
        uint d = Gte.Read(22);
        Gte.Write(20, Color(0x1e));
        Gte.Write(21, Color(0x26));
        uint third = Color(0x36);
        Gte.Write(22, third);
        Gte.Write(6, third);
        Gte.Dpct(12, false);

        var material = TexturedEffect(memory, texture);
        material.Gouraud = true;
        byte flags = memory.ReadU8(texture + 0x0e);
        material.SemiTrans = (flags & 2) != 0;
        material.RawTexture = (flags & 1) != 0;
        if (material.Clut == ushort.MaxValue)
        {
            uint palette = EffectRules.Palette(memory.ReadU16(texture + 0x0a), (int)cpu.S3,
                (short)memory.ReadU16(cache + 0xdc), (short)memory.ReadU16(cache + 0xde));
            material.Clut = memory.ReadU16(palette);
        }
        var draw = new NativeDraw(Vertex(0x40, 0, Gte.Read(20)), Vertex(0x44, 4, Gte.Read(21)),
            Vertex(0x4c, 8, Gte.Read(22)), Vertex(0x48, 12, d), material, afterScene: true);
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(cache) + 4u * (uint)depth, draw);

        uint Color(uint offset) => memory.ReadU32(colors + 4u * unchecked((uint)(short)memory.ReadU16(sp + offset)));
        HleVertex Vertex(uint xy, uint uv, uint tint) =>
            NativeDrawBuilders.ProjectedVertex(memory, sp + xy, tint, memory.ReadU16(texture + uv));
    }

    public static void Rain(CpuContext cpu, IMemory memory)
    {
        uint particle = cpu.A0, previous = cpu.A1, visible = cpu.A2;
        LoadVertex(memory, particle, 0);
        Gte.Rtps(12, false);
        uint xy = Gte.Read(14);
        int x = (short)xy, y = (short)(xy >> 16);
        var from = memory.ReadU8(visible) != 0
            ? NativeDrawBuilders.Vertex(EffectRules.RainX(x, (short)memory.ReadU16(previous)),
                EffectRules.RainY(y, (short)memory.ReadU16(previous + 2)), 0)
            : NativeDrawBuilders.Vertex(x, y, 0);
        // Weather stores integer screen coordinates for the next frame. Both
        // ends must use that same grid. A subpixel endpoint otherwise draws a
        // short bright streak even when the particle has just been reset.
        var to = NativeDrawBuilders.Vertex(x, y, EffectRules.RainColor());
        if (EffectRules.DrawRain(to.X - from.X, to.Y - from.Y))
            Queue(memory, NativeDraw.Line(from, to, new PrimFlags { Gouraud = true, SemiTrans = true }, afterScene: true));
        memory.WriteU32(previous, xy);
        memory.WriteU8(visible, 1);
        cpu.V0 = xy;
    }

    public static void Snow(CpuContext cpu, IMemory memory)
    {
        uint Shade = EffectRules.SnowColor();
        uint texture = memory.ReadU32(0x80113e34 + (cpu.A0 & 4));
        var a = ProjectedVertex(12, Shade, memory.ReadU16(texture));
        var b = ProjectedVertex(13, Shade, memory.ReadU16(texture + 4));
        var c = ProjectedVertex(14, Shade, memory.ReadU16(texture + 8));
        LoadVertex(memory, cpu.T2, 0);
        Gte.Rtps(12, false);
        var d = ProjectedVertex(14, Shade, memory.ReadU16(texture + 12));
        Queue(memory, new NativeDraw(a, b, c, d, TexturedEffect(memory, texture), afterScene: true));
        cpu.V0 = memory.ReadU32(texture + 12);
    }

    public static void RainSplash(CpuContext cpu, IMemory memory)
    {
        uint info = cpu.A0;
        int x = (short)memory.ReadU16(info), y = (short)memory.ReadU16(info + 2);
        int size = EffectRules.SplashSize(x);
        int age = unchecked((int)(memory.ReadU32(0x8011f368) - memory.ReadU32(info + 4)));
        int spread = EffectRules.SplashSpread(age);
        uint tint = EffectRules.SplashColor((uint)age);
        uint texture = memory.ReadU32(0x80113e3c);
        Queue(memory, TexturedQuad(memory, texture, x - spread, y, x + size + spread, y + size + 3 * spread,
            tint, afterScene: true));
        cpu.V0 = memory.ReadU32(texture + 12);
    }

    public static void LightningGlow(CpuContext cpu, IMemory memory)
    {
        int x = (short)memory.ReadU16(cpu.A0), y = (short)memory.ReadU16(cpu.A0 + 2);
        uint texture = memory.ReadU32(0x80113e4c + 4u * (byte)cpu.A1);
        uint tint = EffectRules.Intensity(cpu.A2);
        Queue(memory, TexturedQuad(memory, texture, x, y, x + 16, y + 16, tint, afterScene: false),
            memory.ReadU32(cpu.A3 + 0x94));
        cpu.V0 = memory.ReadU32(texture + 12);
    }

    public static void SkyDither(CpuContext cpu, IMemory memory)
    {
        Queue(memory, new NativeDraw(cpu.A0 != 0 ? (ushort)0x300 : (ushort)0x100), cpu.A1);
        cpu.V0 = 0;
    }

    private static NativeDraw TexturedQuad(IMemory memory, uint texture, int x, int y, int right, int bottom,
        uint tint, bool afterScene) =>
        new(TextureVertex(memory, texture, x, y, tint), TextureVertex(memory, texture + 4, right, y, tint),
            TextureVertex(memory, texture + 8, x, bottom, tint), TextureVertex(memory, texture + 12, right, bottom, tint),
            TexturedEffect(memory, texture), afterScene: afterScene);

    private static PrimFlags TexturedEffect(IMemory memory, uint texture) =>
        new() { Textured = true, SemiTrans = true, TPage = memory.ReadU16(texture + 6), Clut = memory.ReadU16(texture + 2) };

    private static HleVertex TextureVertex(IMemory memory, uint uv, int x, int y, uint tint) =>
        NativeDrawBuilders.Vertex(x, y, tint, memory.ReadU8(uv), memory.ReadU8(uv + 1));

    private static void Queue(IMemory memory, in NativeDraw draw, uint layer = 0,
        [CallerMemberName] string caller = "")
    {
        if (!NativeHudViews.TryRecord(draw))
            LibGpu.QueueNativeDraw(memory, memory.ReadU32(0x1f800000) + 4 * layer, draw, caller);
    }

    public static void FlareSpike(CpuContext cpu, IMemory memory)
    {
        uint Corner(uint index) => cpu.SP + 4 * unchecked((uint)(short)memory.ReadU16(index));
        var material = LightMaterial(LightPart.Spike);
        var draw = new NativeDraw(MemoryVertex(memory, Corner(cpu.A2), 0),
            MemoryVertex(memory, cpu.T5, memory.ReadU32(cpu.GP + 0x131c)),
            MemoryVertex(memory, Corner(cpu.A3), 0), MemoryVertex(memory, Corner(cpu.T0), 0),
            material, afterScene: true);
        Queue(memory, draw, cpu.T6);
    }

    public static void FlareTriangle(CpuContext cpu, IMemory memory)
    {
        var draw = NativeDraw.Triangle(MemoryVertex(memory, cpu.A2, 0),
            LightCenter(memory, cpu.A0, memory.ReadU32(cpu.GP + 0x1318)), MemoryVertex(memory, cpu.A1, 0),
            LightMaterial(LightPart.Quad), afterScene: true);
        Queue(memory, draw, cpu.A3);
        cpu.V0 = memory.ReadU32(cpu.A1);
    }

    public static void FlareRay(CpuContext cpu, IMemory memory)
    {
        var draw = NativeDraw.Line(MemoryVertex(memory, cpu.A0, memory.ReadU32(cpu.GP + 0x131c)),
            MemoryVertex(memory, cpu.A1, 0), LightMaterial(LightPart.Ray), afterScene: true);
        Queue(memory, draw, cpu.A2);
        cpu.V0 = memory.ReadU32(cpu.A1);
    }

    public static void FlareMode(IMemory memory, ushort mode, uint layer)
    {
        Queue(memory, new NativeDraw(mode, 0, 0, 0, 0, afterScene: FlareAfterScene), layer);
    }

    private static bool FlareAfterScene => EffectRules.AfterSky(DesktopRace.BuildingHorizon);

    public static void FlareFan(CpuContext cpu, IMemory memory, uint origin, uint tint, uint layer)
    {
        Queue(memory, NativeDraw.Triangle(MemoryVertex(memory, IndexedCorner(memory, cpu.SP, cpu.A2), 0),
            LightCenter(memory, origin, tint), MemoryVertex(memory, IndexedCorner(memory, cpu.SP, cpu.A3), 0),
            LightMaterial(LightPart.Fan), afterScene: FlareAfterScene), layer);
    }

    public static void FlareOctagonSpikes(CpuContext cpu, IMemory memory)
    {
        uint layer = cpu.T9 / 4;
        Queue(memory, new NativeDraw(
            MemoryVertex(memory, IndexedCorner(memory, cpu.SP, cpu.T4), 0),
            LightCenter(memory, cpu.A0, cpu.S1),
            MemoryVertex(memory, IndexedCorner(memory, cpu.SP, cpu.T6), 0),
            MemoryVertex(memory, IndexedCorner(memory, cpu.SP, cpu.T5), 0),
            LightMaterial(LightPart.Octagon), afterScene: FlareAfterScene), layer);
        uint index = 2 * cpu.T3;
        Queue(memory, NativeDraw.Triangle(
            MemoryVertex(memory, IndexedCorner(memory, cpu.SP, 0x80121100 + index), 0),
            LightCenter(memory, cpu.A0, cpu.S2),
            MemoryVertex(memory, IndexedCorner(memory, cpu.SP, 0x80121110 + index), 0),
            LightMaterial(LightPart.Octagon), afterScene: FlareAfterScene), layer);
    }

    public static void FlareBeam(CpuContext cpu, IMemory memory)
    {
        var start = LightCenter(memory, cpu.A0, memory.ReadU32(cpu.GP + 0x131c));
        for (uint vertex = 0x80121158; vertex < 0x80121198; vertex += 8)
        {
            Interrupts.Poll(cpu, memory);
            LoadVertex(memory, vertex, 0);
            Gte.Rtps(12, false);
            Queue(memory, NativeDraw.Line(start, LightVertex(ProjectedVertex(14, 0, 0)), LightMaterial(LightPart.Beam),
                afterScene: FlareAfterScene), cpu.A1);
        }
        cpu.V0 = 0;
    }

    public static void FlareOpaqueQuad(CpuContext cpu, IMemory memory)
    {
        uint corners = cpu.A0, color = memory.ReadU32(cpu.A1);
        Queue(memory, new NativeDraw(MemoryVertex(memory, corners, color), MemoryVertex(memory, corners + 4, color),
            MemoryVertex(memory, corners + 8, color), MemoryVertex(memory, corners + 12, color),
            TagLight(default, LightPart.Opaque), afterScene: FlareAfterScene), cpu.A2);
        cpu.V0 = memory.ReadU32(corners + 12);
    }

    public static void FlareRingQuad(CpuContext cpu, IMemory memory)
    {
        uint corners = cpu.A0, color = memory.ReadU32(cpu.A1);
        HleVertex Corner(int i) => MemoryVertex(memory, corners + 4u * (uint)i, EffectRules.RingColor(color, i));
        Queue(memory, new NativeDraw(Corner(0), Corner(1), Corner(2), Corner(3),
            TagLight(new PrimFlags { Gouraud = true, SemiTrans = true, Additive = true }, LightPart.Ring), afterScene: true), cpu.A2);
        cpu.V0 = memory.ReadU32(corners + 12);
    }

    public static void HaloMode(CpuContext cpu, IMemory memory, bool restore) =>
        FlareMode(memory, (ushort)EffectRules.HaloPage(restore, cpu.S3),
            memory.ReadU32(cpu.SP + 0xc0));

    // World-space smoke, collision sparks and ribbons use the same 1/1024
    // transform as the road. Test their actual depths, including both ends.
    private static HleVertex ParticleVertex(int register, uint tint, ushort uv)
    {
        var vertex = ProjectedVertex(register, tint, uv);
        vertex.WorldDepthScale = 1;
        return vertex;
    }

    public static void AdditiveEffect(CpuContext cpu, IMemory memory)
    {
        uint cache = memory.ReadU32(cpu.SP + 0x10), texture = cpu.A0, vertices = cpu.A1;
        if (memory.ReadU32(cache + 4) >= memory.ReadU32(cache + 8)) return;

        uint tint = EffectRules.ParticleColor(cpu.A2, (cpu.A2 & 2) == 0 && memory.ReadU32(0x801144f8) != 0);
        LoadVertex(memory, vertices, 0);
        Gte.Rtps(12, false);
        var a = ParticleVertex(14, tint, memory.ReadU16(texture));
        LoadVertex(memory, vertices + 8, 0);
        LoadVertex(memory, vertices + 16, 2);
        LoadVertex(memory, vertices + 24, 4);
        Gte.Rtpt(12, false);
        var b = ParticleVertex(12, tint, memory.ReadU16(texture + 4));
        var c = ParticleVertex(14, tint, memory.ReadU16(texture + 8));
        var d = ParticleVertex(13, tint, memory.ReadU16(texture + 12));
        Gte.Avsz4();
        int depth = EffectRules.ParticleLayer((int)Gte.Read(7), (int)cpu.A3);
        memory.WriteU32(cache + 0x14, unchecked((uint)depth));
        if (!EffectRules.InRange(depth, (int)memory.ReadU32(0x8013ea98))) return;

        var material = TexturedEffect(memory, texture);
        material.TPage = (ushort)EffectRules.BlendPage(material.TPage, EffectRules.ParticleBlend(cpu.A2));
        Queue(memory, new NativeDraw(a, b, c, d, material, afterScene: true), (uint)depth);
    }

    public static void SouffleRibbon(CpuContext cpu, IMemory memory, uint third, uint fourth, uint tint, int blend)
    {
        int frame = 6 - memory.ReadU8(cpu.S2 + 3);
        uint texture = memory.ReadU32(0x80113e0c + 4 * (uint)frame);
        var b = ParticleVertex(14, tint, memory.ReadU16(texture + 4));
        LoadVertex(memory, cpu.S1, 0);
        LoadVertex(memory, third, 2);
        LoadVertex(memory, fourth, 4);
        Gte.Rtpt(12, false);
        var material = TexturedEffect(memory, texture);
        material.TPage = (ushort)EffectRules.BlendPage(material.TPage, blend);
        FinishSouffle(cpu, memory, new NativeDraw(ParticleVertex(12, tint, memory.ReadU16(texture)), b,
            ParticleVertex(14, tint, memory.ReadU16(texture + 8)),
            ParticleVertex(13, tint, memory.ReadU16(texture + 12)), material, afterScene: true), 50);
    }

    public static void SouffleQuad(CpuContext cpu, IMemory memory)
    {
        uint texture = memory.ReadU32(0x8013e4f0), tint = memory.ReadU32(cpu.S2 + 0x40);
        var a = ParticleVertex(14, tint, memory.ReadU16(texture));
        LoadVertex(memory, cpu.SP + 0x30, 0);
        LoadVertex(memory, cpu.SP + 0x38, 2);
        LoadVertex(memory, cpu.SP + 0x40, 4);
        Gte.Rtpt(12, false);
        var material = TexturedEffect(memory, texture);
        material.SemiTrans = (tint & 0x02000000) != 0;
        material.RawTexture = (tint & 0x01000000) != 0;
        FinishSouffle(cpu, memory, new NativeDraw(a, ParticleVertex(12, tint, memory.ReadU16(texture + 4)),
            ParticleVertex(14, tint, memory.ReadU16(texture + 8)),
            ParticleVertex(13, tint, memory.ReadU16(texture + 12)), material, afterScene: true), 15);
    }

    private static void FinishSouffle(CpuContext cpu, IMemory memory, in NativeDraw draw, int depthBias)
    {
        Gte.Avsz4();
        int depth = EffectRules.ParticleLayer((int)Gte.Read(7), depthBias);
        memory.WriteU32(cpu.S3 + 0x14, unchecked((uint)depth));
        if (EffectRules.InRange(depth, (int)memory.ReadU32(0x8013ea98)))
            Queue(memory, draw, (uint)depth);
    }

    // Skid strips are projected at 16 times the road mesh precision.
    // Convert depth to road units before applying the ground bias. Keep
    // the original projection Z for perspective-correct texture coordinates.
    private static HleVertex SkidVertex(int register, uint tint, ushort uv) =>
        GroundVertex(register, tint, uv, PgxpGte.Data(register).WorldDepthScale);

    public static HleVertex CaptureSkidStart() => SkidVertex(14, 0, 0);

    public static bool Skidmark(CpuContext cpu, IMemory memory, HleVertex a)
    {
        uint scratch = cpu.S1, segment = cpu.T1, flags = memory.ReadU32(segment + 0x24);
        Gte.Avsz4();
        int rawDepth = (int)Gte.Read(7) >> 5;
        int depth = EffectRules.SkidLayer(rawDepth);
        memory.WriteU32(scratch + 0x94, (uint)depth);
        if (depth == 0 || !EffectRules.InRange(depth, (int)memory.ReadU32(0x8013ea98))) return false;

        uint texture = memory.ReadU32(0x8013e4c4 + (flags & 1) * 4);
        uint start = flags == 0 ? memory.ReadU32(segment + 0x20) : cpu.S3;
        uint end = flags == 0 ? memory.ReadU32(memory.ReadU32(segment + 0x28) + 0x10) : cpu.S3;
        var material = TexturedEffect(memory, texture);
        material.Gouraud = true;
        if (material.Clut == ushort.MaxValue)
        {
            uint palette = EffectRules.Palette(memory.ReadU16(texture + 0x0a), rawDepth,
                (short)memory.ReadU16(scratch + 0xdc), (short)memory.ReadU16(scratch + 0xde));
            material.Clut = memory.ReadU16(palette);
        }
        NativeDrawBuilders.SetColor(ref a, start);
        a.U = memory.ReadU8(texture);
        a.V = memory.ReadU8(texture + 1);
        var draw = new NativeDraw(a, SkidVertex(12, start, memory.ReadU16(texture + 4)),
            SkidVertex(14, end, memory.ReadU16(texture + 8)),
            SkidVertex(13, end, memory.ReadU16(texture + 12)), material, afterScene: true);
        Queue(memory, draw, (uint)depth);
        return true;
    }

    private static uint IndexedCorner(IMemory memory, uint first, uint index) =>
        first + 4 * unchecked((uint)(short)memory.ReadU16(index));

    public static void CarShadow(CpuContext cpu, IMemory memory)
    {
        uint mesh = cpu.S1, cache = cpu.S0, texture = cpu.S2;
        uint tint = memory.ReadU32(cache + 0x8c);
        var a = ShadowVertex(14, tint, memory.ReadU16(texture));
        LoadVertex(memory, mesh + 8, 0);
        LoadVertex(memory, mesh + 24, 2);
        LoadVertex(memory, mesh + 16, 4);
        Gte.Rtpt(12, false);
        var b = ShadowVertex(12, tint, memory.ReadU16(texture + 4));
        var c = ShadowVertex(14, tint, memory.ReadU16(texture + 8));
        var d = ShadowVertex(13, tint, memory.ReadU16(texture + 12));
        Gte.Avsz4();
        int depth = SurfaceRules.ShadowLayer((int)Gte.Read(7), false);
        memory.WriteU32(cache + 0x3c, unchecked((uint)depth));
        if (!EffectRules.InRange(depth, (int)memory.ReadU32(0x8013ea98))) return;
        var draw = new NativeDraw(a, b, c, d, TexturedEffect(memory, texture), afterScene: true);
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(cache) + 4u * (uint)depth, draw);
    }

    public static void StampImage(CpuContext cpu, IMemory memory)
    {
        uint mode = memory.ReadU32(cpu.GP + 0xe70), buffer = memory.ReadU32(0x8013ea9c);
        bool current = ((mode & 2) != 0 ? buffer : 1 - buffer) != 0;
        int x = (mode & 4) != 0 ? (int)cpu.A0 : 0;
        const uint Tint = 0x808080;
        ushort page = current ? (ushort)0x110 : (ushort)0x115;
        for (int tile = 0; tile < 5; tile++, x += 64)
        {
            Interrupts.Poll(cpu, memory);
            var material = new PrimFlags { Textured = true, SemiTrans = true, TPage = (ushort)(page + tile) };
            Queue(memory, new NativeDraw(NativeDrawBuilders.Vertex(x, 0, Tint, 0, 0),
                NativeDrawBuilders.Vertex(x + 64, 0, Tint, 64, 0),
                NativeDrawBuilders.Vertex(x, 240, Tint, 0, 240),
                NativeDrawBuilders.Vertex(x + 64, 240, Tint, 64, 240), material, afterScene: true), cpu.A1);
        }
        cpu.V0 = 0;
    }

    public static void DepthOfFieldBlend(CpuContext cpu, IMemory memory)
    {
        uint layer = memory.ReadU32(cpu.GP + 0xe68);
        Queue(memory, new NativeDraw(NativeDrawBuilders.Vertex(0, 0, 0), NativeDrawBuilders.Vertex(320, 0, 0),
            NativeDrawBuilders.Vertex(0, 240, 0), NativeDrawBuilders.Vertex(320, 240, 0),
            new PrimFlags { SemiTrans = true }, afterScene: true), layer);
        Queue(memory, NativeDraw.WriteMask(set: true, check: false, afterScene: true), layer);
        Queue(memory, new NativeDraw(0x130, 0, 0, 0, 0, afterScene: true), layer);
    }

    public static void DividedShadow(CpuContext cpu, IMemory memory)
    {
        uint cache = memory.ReadU32(cpu.SP + 0x24);
        if (memory.ReadU32(cache + 4) >= memory.ReadU32(cache + 8)) return;

        uint a = cpu.A0, b = cpu.A1, c = cpu.A2, d = cpu.A3;
        uint tint = memory.ReadU32(cache + 0x8c);
        LoadVertex(memory, a, 0);
        Gte.Rtps(12, false);
        float scale = SurfaceRules.ShadowScale(true);
        var first = ShadowVertex(14, tint, memory.ReadU16(memory.ReadU32(cpu.SP + 0x10)), scale);
        LoadVertex(memory, b, 0);
        LoadVertex(memory, c, 2);
        LoadVertex(memory, d, 4);
        Gte.Rtpt(12, false);
        var second = ShadowVertex(12, tint, memory.ReadU16(memory.ReadU32(cpu.SP + 0x14)), scale);
        var third = ShadowVertex(14, tint, memory.ReadU16(memory.ReadU32(cpu.SP + 0x1c)), scale);
        var fourth = ShadowVertex(13, tint, memory.ReadU16(memory.ReadU32(cpu.SP + 0x18)), scale);

        int depth = 0;
        if (memory.ReadU32(0x8013e608) == 0)
        {
            Gte.Avsz4();
            depth = SurfaceRules.ShadowLayer((int)Gte.Read(7), true);
            if (!EffectRules.InRange(depth, (int)memory.ReadU32(0x8013ea98))) return;
        }
        memory.WriteU32(cache + 0x3c, (uint)depth);
        if ((short)memory.ReadU16(a + 4) < 0 && (short)memory.ReadU16(b + 4) < 0 &&
            (short)memory.ReadU16(c + 4) < 0 && (short)memory.ReadU16(d + 4) < 0) return;

        uint texture = memory.ReadU32(cpu.SP + 0x20);
        var material = new PrimFlags
        {
            Textured = true, SemiTrans = true,
            TPage = memory.ReadU16(texture + 6), Clut = memory.ReadU16(texture + 2)
        };
        var draw = new NativeDraw(first, second, third, fourth, material,
            afterScene: Display.RaceActive && !Display.MenuModelFrame);
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(cache) + 4u * (uint)depth, draw);
    }

    public static void ShowroomQuad(CpuContext cpu, IMemory memory)
    {
        uint cache = cpu.S0, uv = cpu.S1;
        uint tint = cpu.A3 == 0 ? 0x00300a00u :
            memory.ReadU32(cpu.T5 + 4 * unchecked((uint)(sbyte)memory.ReadU8(cpu.T1)));
        var first = ProjectedVertex(14, tint, memory.ReadU16(uv));
        LoadVertex(memory, cpu.T7, 0);
        LoadVertex(memory, cpu.T6, 2);
        LoadVertex(memory, cache + 0xbc, 4);
        Gte.Rtpt(12, false);
        var material = new PrimFlags { Textured = true, SemiTrans = true,
            TPage = memory.ReadU16(uv + 6), Clut = memory.ReadU16(uv + 2) };
        var draw = new NativeDraw(first, ProjectedVertex(12, tint, memory.ReadU16(uv + 4)),
            ProjectedVertex(14, tint, memory.ReadU16(uv + 8)), ProjectedVertex(13, tint, memory.ReadU16(uv + 12)),
            material);
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(cache) + 4 * memory.ReadU32(cache + 0x3c), draw);
    }

    public static void Spotlight(CpuContext cpu, IMemory memory)
    {
        uint cache = cpu.S2;
        var draw = NativeDraw.Triangle(ProjectedVertex(12, memory.ReadU32(cache + 0x8c), 0),
            ProjectedVertex(13, 0, 0), ProjectedVertex(14, 0, 0), new PrimFlags { Gouraud = true, SemiTrans = true });
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(cache) + 4 * memory.ReadU32(cache + 0x3c), draw);
    }

    public static void SpotlightMode(CpuContext cpu, IMemory memory, bool dither)
    {
        memory.WriteU32(cpu.S2 + 0x3c, 0);
        LibGpu.QueueNativeDraw(memory, memory.ReadU32(cpu.S2), new NativeDraw(dither ? (ushort)0x320 : (ushort)0x120));
    }

    private static void LoadVertex(IMemory memory, uint address, int register)
    {
        uint xy = memory.ReadU32(address), z = memory.ReadU32(address + 4);
        Gte.Write(register, xy);
        PgxpCpu.Lwc2(register, address, xy);
        Gte.Write(register + 1, z);
        PgxpCpu.Lwc2(register + 1, address + 4, z);
    }

    private static HleVertex MemoryVertex(IMemory memory, uint address, uint tint)
    {
        uint xy = memory.ReadU32(address);
        var vertex = NativeDrawBuilders.Vertex((short)xy, (short)(xy >> 16), tint);
        if (PgxpMemory.TryProjected(address, xy, out var projection))
        {
            vertex.X = projection.X;
            vertex.Y = projection.Y;
        }
        return LightVertex(vertex);
    }

    internal static HleVertex ProjectedVertex(int register, uint tint, ushort uv)
    {
        uint xy = Gte.Read(register);
        var vertex = NativeDrawBuilders.Vertex((short)xy, (short)(xy >> 16), tint, (byte)uv, (byte)(uv >> 8));
        ref readonly var projection = ref PgxpGte.Data(register);
        if (PgxpFlags.Matches(projection, xy) && float.IsFinite(projection.Z) && projection.Z > 0)
        {
            if (Pgxp.Enabled)
            {
                vertex.X = projection.X;
                vertex.Y = projection.Y;
            }
            vertex.Depth = projection.Z;
            vertex.HasGteZ = Pgxp.Enabled && Pgxp.TextureCorrection;
            vertex.Z = vertex.HasGteZ ? projection.Z : 1;
            vertex.Transform = projection.Transform;
        }
        return vertex;
    }

    private static HleVertex ShadowVertex(int register, uint tint, ushort uv, float scale = 1f)
    {
        var vertex = GroundVertex(register, tint, uv, scale);
        if (vertex.Depth > 0)
        {
            // GXM applies the contact offset after the general decal offset.
            // OpenGL subtracts the combined bias once, before inverse depth.
            float z = System.MathF.Max(1, vertex.Depth * scale - vertex.WorldDepthBias);
            vertex.WorldDepthBias += SurfaceRules.ContactBias(z);
        }
        return vertex;
    }

    private static HleVertex GroundVertex(int register, uint tint, ushort uv, float scale)
    {
        var vertex = ProjectedVertex(register, tint, uv);
        vertex.WorldDepthScale = scale;
        // Shadows and tyre marks follow the collision surface. Its height can
        // differ from the road mesh even on a straight, by more than the
        // rasterizer's half-pixel slope allowance. Limit the offset both near
        // the camera and in the distance. Car pixels remain stencil protected.
        vertex.WorldDepthBias = SurfaceRules.GroundBias(vertex.Depth * scale);
        vertex.SurfaceDecal = true;
        return vertex;
    }
}
