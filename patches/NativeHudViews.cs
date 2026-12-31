using System.Numerics;
using System.Runtime.InteropServices;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Sdk;
using Game = Recompiled.nfs4_nfs4;

namespace Nfs4Port;

internal static class NativeHudViews
{
    private const uint HudViewIds = 0x8013ec30, MapViewIds = 0x8013ec38, TachViewIds = 0x8013ec40;
    private const uint Players = 0x801139e8, FirstHud = 0x801144a4;
    private const uint DrawViews = 0x8011ff44, DrawViewStride = 0xc8;
    private const ushort InstrumentPage = 3;
    private static readonly Dictionary<uint, View> Views = [];
    private static View capturing;

    private sealed class View
    {
        public readonly List<NativeDraw> Commands = [];
        public NativeViewEnvironment Environment;
        public ReadOnlyMemory<Vector2> Route;
        public HudRadar.Projection Radar;
        public bool Mirror;
        public bool Native, Ready;
    }

    private static bool IsTrackMap(IMemory memory, uint player) =>
        memory.ReadU32(FirstHud + player * 0xb4 + 0x450) == 1;

    public static void BeginFrame()
    {
        capturing = null;
        foreach (var view in Views.Values)
        {
            view.Commands.Clear();
            view.Native = view.Ready = false;
        }
    }

    public static bool OwnsView(IMemory memory, uint id)
    {
        if (!Display.RaceActive || id == 0) return false;
        uint last = Math.Min(1u, memory.ReadU32(Players));
        for (uint player = 0; player <= last; player++)
        {
            if (id == memory.ReadU32(TachViewIds + player * 4) || id == memory.ReadU32(MapViewIds + player * 4) ||
                id == memory.ReadU32(HudViewIds + player * 4))
            {
                if (!Views.TryGetValue(id, out var view)) Views.Add(id, view = new View());
                view.Native = true;
                return true;
            }
        }
        return false;
    }

    private static View Start(CpuContext cpu, IMemory memory, uint id)
    {
        var view = Views[id];
        view.Commands.Clear();
        view.Route = default;
        view.Radar = default;
        view.Environment = ReadEnvironment(cpu, memory, id);
        capturing = view;
        return view;
    }

    public static void QueueViewSetup(CpuContext cpu, IMemory memory)
    {
        uint view = cpu.A0;
        if (capturing != null && Views.TryGetValue(view, out var activeView) && activeView == capturing)
        {
            activeView.Environment = ReadEnvironment(cpu, memory, view);
            activeView.Ready = true;
            capturing = null;
            return;
        }
        uint count = memory.ReadU32(DrawViews + view * DrawViewStride);
        if (count == 0) return;
        uint entry = memory.ReadU32(0x1f800000) + (count - 1) * 4;
        LibGpu.QueueNativeDraw(memory, entry, new NativeDraw(ReadEnvironment(cpu, memory, view)));
    }

    public static void BeginHud(CpuContext cpu, IMemory memory)
    {
        uint id = cpu.T0;
        if (Views.TryGetValue(id, out var view) && view.Native &&
            (id == memory.ReadU32(HudViewIds) || id == memory.ReadU32(HudViewIds + 4)))
            Start(cpu, memory, id);
    }

    private static NativeViewEnvironment ReadEnvironment(CpuContext cpu, IMemory memory, uint id)
    {
        uint buffer = memory.ReadU32(cpu.GP + 0x1260);
        return NativeViewEnvironment.Read(memory, DrawViews + id * DrawViewStride + 8 + buffer * 92);
    }

    public static bool TryRenderMap(CpuContext cpu, IMemory memory)
    {
        uint id = cpu.A0, player = cpu.S3;
        if (!Views.TryGetValue(id, out var view) || !view.Native) return false;
        Start(cpu, memory, id);
        try
        {
            cpu.A0 = player;
            view.Mirror = memory.ReadU32(FirstHud + 0x2c) != 0;
            if (IsTrackMap(memory, player))
            {
                uint shape = UiRules.MapShape();
                GlyphAtlas route = null;
                if (HudArt.Enabled) HudMap.TryGet(memory, cpu.GP, shape, out route, out view.Route);
                Game.Hud_BuildMapMarkers__Fi(cpu, memory);
                view.Commands.Add(NativeDrawBuilders.HudTextureQuad(memory, shape, 0, 0, 0x808080, true,
                    view.Mirror ? HudMirror.Map : HudMirror.None, route));
            }
            else
            {
                if (HudArt.Enabled) view.Radar = HudRadar.Projection.Read(memory, player, view.Mirror);
                Game.Hud_BuildRadar__Fi(cpu, memory);
                uint shape = UiRules.RadarShape(cpu.V0);
                int width = (short)memory.ReadU16(shape + 16);
                var radar = HudArt.Enabled ? HudRadar.For(cpu.V0, width, memory.ReadU16(shape + 18)) : null;
                view.Commands.Add(NativeDrawBuilders.HudTextureQuad(memory, shape, 0, 0, 0x808080, true, HudMirror.None, radar));
                view.Commands.Add(NativeDrawBuilders.HudTextureQuad(memory, shape, width, 0, 0x808080, true, HudMirror.Image, radar));
            }
            view.Commands.Add(new NativeDraw(InstrumentPage));
            view.Ready = true;
        }
        finally { capturing = null; }
        return true;
    }

    public static bool TryRenderTach(CpuContext cpu, IMemory memory)
    {
        uint id = cpu.A0, player = cpu.S1;
        if (!Views.TryGetValue(id, out var view) || !view.Native) return false;
        Start(cpu, memory, id);
        try
        {
            cpu.A0 = player;
            Game.DashHUD_HUDCalc__Fi(cpu, memory);
            cpu.A0 = player;
            Game.Hud_BuildTach__Fi(cpu, memory);
            view.Commands.Add(new NativeDraw(InstrumentPage));
            view.Ready = true;
        }
        finally { capturing = null; }
        return true;
    }

    public static bool Capturing => capturing != null;

    public static bool TryRecord(in NativeDraw draw)
    {
        if (capturing == null) return false;
        capturing.Commands.Add(draw);
        return true;
    }

    public static bool TryDraw(uint id)
    {
        if (!Views.TryGetValue(id, out var view) || !view.Native) return false;
        if (view.Ready)
            LibGpu.DrawNativeView(view.Environment, CollectionsMarshal.AsSpan(view.Commands));
        return true;
    }

    public static void DrawMarker(CpuContext cpu, IMemory memory)
    {
        uint template = HudArt.Templates + cpu.A1 * 20, tint = memory.ReadU32(cpu.SP + 0x10);
        ushort width = memory.ReadU16(template + 16), height = memory.ReadU16(template + 18);
        int x = (int)cpu.A2, y = (int)cpu.A3;
        Vector2 position = default;
        if (HudArt.Enabled && MarkerCenter(cpu, memory) is Vector2 center)
        {
            x = y = 0;
            position = center - new Vector2(width, height) * .5f;
        }
        NativeDrawBuilders.QueueSprite(memory, x, y, width, height, tint,
            memory.ReadU8(template), memory.ReadU8(template + 1), memory.ReadU16(template + 2),
            hud: (int)cpu.A1, offsetX: position.X, offsetY: position.Y);
        cpu.V0 = (uint)height << 16 | unchecked((uint)(int)(short)width);
        cpu.V1 = (uint)(short)width;
    }

    private static Vector2? MarkerCenter(CpuContext cpu, IMemory memory)
    {
        // These four draw sites iterate different vehicle lists. Keep their
        // original color, visibility and ordering, replacing only the origin.
        if (capturing == null) return null;
        if (cpu.RA is 0x800d7ca4 or 0x800d7de0)
            return capturing.Radar.Project(memory, memory.ReadU32(cpu.S1), cpu.S6);
        if (cpu.RA is not (0x800d6900 or 0x800d6b4c) || capturing.Route.IsEmpty) return null;
        uint car = memory.ReadU32(cpu.RA == 0x800d6900 ? cpu.S4 : cpu.S6);
        if (car == 0) return null;
        return HudMap.Marker(capturing.Route.Span, (short)memory.ReadU16(car + 8), capturing.Mirror);
    }

    public static void TachNeedle(CpuContext cpu, IMemory memory)
    {
        int angle = (int)cpu.FP;
        bool hd = HudArt.Enabled;
        uint tint = memory.ReadU32(cpu.SP + 0x28), dial = cpu.S0;
        // Save the fixed-point direction before the two base calculations
        // overwrite it. The dial crop and pointer must move together.
        int cos = (int)memory.ReadU32(cpu.SP + 0x1c), sin = (int)memory.ReadU32(cpu.SP + 0x18);
        float dx = hd ? 29f * cos / 65536 : (int)cpu.S7, dy = hd ? 29f * sin / 65536 : (int)cpu.S4;
        float x = hd ? 14 + 10f * cos / 65536 : UiRules.Needle(cos, true);
        float y = hd ? 14 + 10f * sin / 65536 : UiRules.Needle(sin, true);
        var (x1, y1) = NeedleBase(cpu, memory, UiRules.NeedleBaseAngle(angle, false), hd);
        var (x2, y2) = NeedleBase(cpu, memory, UiRules.NeedleBaseAngle(angle, true), hd);
        var transparent = new PrimFlags { SemiTrans = true };
        static HleVertex Point(float x, float y, uint color) => new()
        {
            X = x, Y = y, Z = 1, R = (byte)color, G = (byte)(color >> 8), B = (byte)(color >> 16)
        };
        TryRecord(NativeDraw.Triangle(Point(x, y, tint), Point(x1, y1, tint), Point(x2, y2, tint), default));
        uint lineTint = UiRules.NeedleHighlight(tint);
        TryRecord(NativeDraw.Line(Point(14 - dx, 14 - dy, lineTint), Point(x, y, lineTint), transparent));
        TryRecord(NativeDraw.Triangle(Point(x, y + 2, 0), Point(x1, y1 + 2, 0), Point(x2, y2 + 2, 0), default));
        if (hd)
        {
            float u = (29f + dx) / 86, v = (29f + dy) / 86;
            var rect = new HleRect
            {
                W = 28, H = 28, U = (byte)dial, V = (byte)(dial >> 8), R = 128, G = 128, B = 128,
                AtlasWindow = new(u, v, u + 28f / 86, v + 28f / 86)
            };
            TryRecord(new NativeDraw(rect, new PrimFlags { Textured = true, SemiTrans = true, Atlas = HudDial.Atlas, Clut = (ushort)(dial >> 16) },
                RaceHud.NativeAnchor));
        }
        else NativeDrawBuilders.QueueSprite(memory, 0, 0, 28, 28, 0x808080, (byte)dial, (byte)(dial >> 8), (ushort)(dial >> 16));
    }

    private static (float X, float Y) NeedleBase(CpuContext cpu, IMemory memory, int angle, bool hd)
    {
        uint sin = cpu.SP + 0x18, cos = cpu.SP + 0x1c;
        cpu.A0 = (uint)angle;
        cpu.A1 = sin;
        cpu.A2 = cos;
        Game.fixedsincos(cpu, memory);
        float Scale(int value) => hd ? 14 - 32f * value / 65536 : UiRules.Needle(value, false);
        return (Scale((int)memory.ReadU32(cos)), Scale((int)memory.ReadU32(sin)));
    }

}
