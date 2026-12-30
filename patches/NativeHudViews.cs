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
            if (IsTrackMap(memory, player))
            {
                Game.Hud_BuildMapMarkers__Fi(cpu, memory);
                bool mirror = memory.ReadU32(FirstHud + 0x2c) != 0;
                view.Commands.Add(NativeDrawBuilders.HudTextureQuad(memory, UiRules.MapShape(), 0, 0, 0x808080, true,
                    mirror ? HudMirror.Map : HudMirror.None));
            }
            else
            {
                Game.Hud_BuildRadar__Fi(cpu, memory);
                uint shape = UiRules.RadarShape(cpu.V0);
                int width = (short)memory.ReadU16(shape + 16);
                view.Commands.Add(NativeDrawBuilders.HudTextureQuad(memory, shape, 0, 0, 0x808080, true, HudMirror.None));
                view.Commands.Add(NativeDrawBuilders.HudTextureQuad(memory, shape, width, 0, 0x808080, true, HudMirror.Image));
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
        uint template = 0x80111f5c + cpu.A1 * 20, tint = memory.ReadU32(cpu.SP + 0x10);
        ushort width = memory.ReadU16(template + 16), height = memory.ReadU16(template + 18);
        NativeDrawBuilders.QueueSprite(memory, (int)cpu.A2, (int)cpu.A3, width, height, tint,
            memory.ReadU8(template), memory.ReadU8(template + 1), memory.ReadU16(template + 2));
        cpu.V0 = (uint)height << 16 | unchecked((uint)(int)(short)width);
        cpu.V1 = (uint)(short)width;
    }

    public static void TachNeedle(CpuContext cpu, IMemory memory)
    {
        int dx = (int)cpu.S7, dy = (int)cpu.S4, angle = (int)cpu.FP;
        uint tint = memory.ReadU32(cpu.SP + 0x28), dial = cpu.S0;
        int x = UiRules.Needle((int)memory.ReadU32(cpu.SP + 0x1c), true);
        int y = UiRules.Needle((int)memory.ReadU32(cpu.SP + 0x18), true);
        var (x1, y1) = NeedleBase(cpu, memory, UiRules.NeedleBaseAngle(angle, false));
        var (x2, y2) = NeedleBase(cpu, memory, UiRules.NeedleBaseAngle(angle, true));
        var transparent = new PrimFlags { SemiTrans = true };

        TryRecord(NativeDraw.Triangle(NativeDrawBuilders.Vertex(x, y, tint),
            NativeDrawBuilders.Vertex(x1, y1, tint), NativeDrawBuilders.Vertex(x2, y2, tint), default));
        uint lineTint = UiRules.NeedleHighlight(tint);
        TryRecord(NativeDraw.Line(NativeDrawBuilders.Vertex(14 - dx, 14 - dy, lineTint),
            NativeDrawBuilders.Vertex(x, y, lineTint), transparent));
        TryRecord(NativeDraw.Triangle(NativeDrawBuilders.Vertex(x, y + 2, 0),
            NativeDrawBuilders.Vertex(x1, y1 + 2, 0), NativeDrawBuilders.Vertex(x2, y2 + 2, 0), default));
        NativeDrawBuilders.QueueSprite(memory, 0, 0, 28, 28, 0x808080, (byte)dial, (byte)(dial >> 8), (ushort)(dial >> 16));
    }

    private static (int X, int Y) NeedleBase(CpuContext cpu, IMemory memory, int angle)
    {
        uint sin = cpu.SP + 0x18, cos = cpu.SP + 0x1c;
        cpu.A0 = (uint)angle;
        cpu.A1 = sin;
        cpu.A2 = cos;
        Game.fixedsincos(cpu, memory);
        return (UiRules.Needle((int)memory.ReadU32(cos), false),
                UiRules.Needle((int)memory.ReadU32(sin), false));
    }

}
