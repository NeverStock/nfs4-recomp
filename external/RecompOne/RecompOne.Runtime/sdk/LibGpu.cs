using System.Runtime.CompilerServices;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Events;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;

namespace RecompOne.Runtime.Sdk;

public static class LibGpu
{
    private static readonly DrawEnvEvent _drawEnvEvent = new();
    private static readonly DispEnvEvent _dispEnvEvent = new();
    private static readonly List<NativePass> _nativePasses = [];
    private static readonly Dictionary<uint, NativePass> _nativeSubpasses = [];
    private static readonly Stack<NativePass> _spareSubpasses = [];

    private sealed class NativePass
    {
        public uint Start, Count;
        public bool Prepared;
        // A car can move through hundreds of depth buckets. Grow only the
        // small index lists when that happens. Store each large command once.
        public readonly SortedList<uint, List<int>> Layers = [];
        private readonly Stack<List<int>> _spareLayers = [];
        private const int PageShift = 7;
        private const int PageSize = 1 << PageShift;
        private readonly List<NativeDraw[]> _pages = [];
        private int _used;

        public ref readonly NativeDraw Command(int index) =>
            ref _pages[index >> PageShift][index & (PageSize-1)];

        public void Clear()
        {
            foreach (var draws in Layers.Values)
            {
                draws.Clear();
                _spareLayers.Push(draws);
            }
            Layers.Clear();
            _used = 0;
            Count = 0;
            Prepared = false;
        }

        public void Add(uint depth, in NativeDraw draw)
        {
            if (!Layers.TryGetValue(depth, out var draws))
            {
                draws = _spareLayers.TryPop(out var spare) ? spare : [];
                Layers.Add(depth, draws);
            }
            int page = _used >> PageShift;
            if (page == _pages.Count) _pages.Add(new NativeDraw[PageSize]);
            _pages[page][_used & (PageSize-1)] = draw;
            draws.Add(_used++);
        }
    }

    public static void BeginNativeFrame()
    {
        foreach (var pass in _nativePasses) pass.Clear();
        foreach (var pass in _nativeSubpasses.Values)
        {
            pass.Clear();
            _spareSubpasses.Push(pass);
        }
        _nativeSubpasses.Clear();
    }

    public static void PrepareNativePass(uint id, uint start, uint count)
    {
        while (_nativePasses.Count <= id) _nativePasses.Add(new NativePass());
        var pass = _nativePasses[(int)id];
        pass.Start = start & Runtime.RamWordMask;
        pass.Count = count;
        pass.Prepared = true;
    }

    public static void PrepareNativeSubpass(uint address, uint count)
    {
        uint start = address & Runtime.RamWordMask;
        if (_nativeSubpasses.TryGetValue(start, out var pass)) pass.Clear();
        else
        {
            pass = _spareSubpasses.TryPop(out var spare) ? spare : new NativePass();
            _nativeSubpasses.Add(start, pass);
        }
        pass.Start = start;
        pass.Count = count;
    }

    public static void MergeNativeSubpass(IMemory memory, uint child, uint destination)
    {
        if (!_nativeSubpasses.Remove(child & Runtime.RamWordMask, out var pass)) return;
        foreach (var commands in pass.Layers.Values)
            foreach (var index in commands)
                QueueNativeDraw(memory, destination, pass.Command(index));
        pass.Clear();
        _spareSubpasses.Push(pass);
    }

    public static bool TryQueueNativeSubpass(uint start, uint depth, in NativeDraw draw)
    {
        if (!_nativeSubpasses.TryGetValue(start & Runtime.RamWordMask, out var pass) || depth >= pass.Count)
            return false;
        pass.Add(depth, draw);
        return true;
    }

    public static void QueueNativePassDraw(uint id, uint depth, in NativeDraw draw)
    {
        if (id >= _nativePasses.Count || !_nativePasses[(int)id].Prepared || depth >= _nativePasses[(int)id].Count)
            throw new InvalidOperationException($"Native pass {id} has no layer {depth}.");
        _nativePasses[(int)id].Add(depth, draw);
    }

    public static void QueueNativeDraw(IMemory m, uint layer, in NativeDraw draw, [CallerMemberName] string caller = "")
    {
        uint address = layer & Runtime.RamWordMask;
        foreach (var pass in _nativeSubpasses.Values)
        {
            uint depth = (address - pass.Start) >> 2;
            if (depth >= pass.Count) continue;
            pass.Add(depth, draw);
            return;
        }
        foreach (var pass in _nativePasses)
        {
            uint depth = (address - pass.Start) >> 2;
            if (depth >= pass.Count) continue;
            pass.Add(depth, draw);
            return;
        }

        // A native draw must belong to a prepared view or subpass. Never
        // splice it into an unrelated guest draw list at the same address.
        (m as PSMemory)?.DrawAudit?.RecordUnregisteredLayer(caller, m.ReadU32(0x1f800000), layer);
        throw new InvalidOperationException($"No native layer {layer:X8} was prepared for {caller}.");
    }

    public static void CountLegacyClear() => Runtime.Gpu?.CountLegacyOrderClear();

    public static bool SubmitScenePass(uint id, IndexedScene scene)
    {
        if (Runtime.Gpu is not { } gpu || id >= _nativePasses.Count || !_nativePasses[(int)id].Prepared)
        {
            scene.Retire();
            return false;
        }
        var pass = _nativePasses[(int)id];
        SubmitPass(gpu, pass, filter: true, afterScene: false);
        gpu.DrawIndexedScene(scene);
        SubmitPass(gpu, pass, filter: true, afterScene: true);
        return true;
    }

    public static bool TryDrawNativePass(uint id, IndexedDraw[]? scene = null, bool clipToView = false,
        bool reverseWinding = false, uint[]? vertexLights = null)
    {
        if (Runtime.Gpu is not { } gpu || id >= _nativePasses.Count || !_nativePasses[(int)id].Prepared)
            return false;

        var pass = _nativePasses[(int)id];
        SubmitPass(gpu, pass, filter: scene != null, afterScene: false);
        if (scene != null)
        {
            gpu.DrawIndexedScene(scene, clipToView, reverseWinding, vertexLights);
            SubmitPass(gpu, pass, filter: true, afterScene: true);
        }
        return true;
    }

    private static void SubmitPass(Gpu gpu, NativePass pass, bool filter, bool afterScene)
    {
        var layers = pass.Layers;
        for (int depth = layers.Count - 1; depth >= 0; depth--)
        {
            var commands = layers.Values[depth];
            for (int i = commands.Count - 1; i >= 0; i--)
            {
                ref readonly var draw = ref pass.Command(commands[i]);
                if (!filter || draw.AfterScene == afterScene) draw.Submit(gpu);
            }
        }
    }

    public static void DrawNativeView(in NativeViewEnvironment environment, ReadOnlySpan<NativeDraw> draws)
    {
        if (Runtime.Gpu is not { } gpu) return;
        gpu.BeginNativeView(environment);
        for (int i = draws.Length - 1; i >= 0; i--)
            draws[i].Submit(gpu);
    }

    // Retain the standalone SDK entry point for the disc's debug font.
    // Native commands and indexed scenes are submitted only by their passes.
    public static void DrawOTag(CpuContext c, IMemory m)
    {
        var gpu = Runtime.Gpu;
        if (gpu == null) return;

        var addr = c.A0 & Runtime.RamWordMask;
        var custom = GpuPrims.Any && GpuPrims.OtLength > 0;
        var otBase = GpuPrims.OtBase & Runtime.RamWordMask;
        var otEnd = otBase + (uint)GpuPrims.OtLength * 4u;
        var audit = (m as PSMemory)?.DrawAudit;
        for (var guard = 0; guard < 0x100000; guard++)
        {
            if (custom && addr >= otBase && addr < otEnd)
                gpu.EmitCustomOrder((int)((addr - otBase) >> 2));

            var header = m.ReadU32(addr);
            var count = (int)(header >> 24);

            if (count > 0)
            {
                gpu.CountLegacyOrderPacket();
                audit?.RecordPacket(addr, m.ReadU8(addr + 7));
                Submit(gpu, m, addr + 4u, count);
            }

            if ((header & 0x800000u) != 0) break;
            addr = header & Runtime.RamWordMask;
        }

        if (custom) GpuPrims.Clear();
    }

    public static void DrawPrim(CpuContext c, IMemory m)
    {
        if (Runtime.Gpu is not { } gpu) return;
        (m as PSMemory)?.DrawAudit?.RecordPacket(c.A0, m.ReadU8(c.A0 + 7));
        Submit(gpu, m, c.A0 + 4u, (int)(m.ReadU32(c.A0) >> 24));
    }

    private static void Submit(Gpu gpu, IMemory m, uint address, int count)
    {
        if (m is PSMemory ram && ram.TryWords(address, count, out var words))
        {
            gpu.WriteGp0Packet(words, address);
            return;
        }

        Span<uint> packet = stackalloc uint[count];
        for (var i = 0; i < count; i++) packet[i] = m.ReadU32(address + (uint)i * 4u);
        gpu.WriteGp0Packet(packet, address);
    }

    public static void DrawSync(CpuContext c, IMemory m)
    {
        c.V0 = 0;
    }

    public static void PutDrawEnv(CpuContext c, IMemory m)
    {
        var gpu = Runtime.Gpu;
        if (gpu == null)
        {
            c.V0 = c.A0;
            return;
        }

        var env = c.A0;
        short clipX = S16(m, env + 0x00), clipY = S16(m, env + 0x02);
        short clipW = S16(m, env + 0x04), clipH = S16(m, env + 0x06);
        short ofsX = S16(m, env + 0x08), ofsY = S16(m, env + 0x0A);
        short twX = S16(m, env + 0x0C), twY = S16(m, env + 0x0E);
        short twW = S16(m, env + 0x10), twH = S16(m, env + 0x12);
        var tpage = m.ReadU16(env + 0x14);
        var dtd = m.ReadU8(env + 0x16);
        var dfe = m.ReadU8(env + 0x17);
        var isbg = m.ReadU8(env + 0x18);
        byte r0 = m.ReadU8(env + 0x19), g0 = m.ReadU8(env + 0x1A), b0 = m.ReadU8(env + 0x1B);

        _curCs = GetCs(clipX, clipY);
        _curCe = GetCe((short)(clipX + clipW - 1), (short)(clipY + clipH - 1));
        _curOfs = GetOfs(ofsX, ofsY);
        bool native = Gpu.AcceptsNativeDraws;
        if (native)
            gpu.BeginNativeView(NativeViewEnvironment.Read(m, env));
        else gpu.WriteGp0Packet(stackalloc uint[]
        {
            _curCs, _curCe, _curOfs, GetMode(dfe, dtd, tpage), GetTw(twX, twY, twW, twH), 0xE6000000u
        });

        if (isbg != 0)
        {
            var w = Math.Clamp((int)clipW, 0, VramShadow.Width - 1);
            var h = Math.Clamp((int)clipH, 0, VramShadow.Height - 1);
            int x = clipX - ofsX, y = clipY - ofsY;
            if (!native) gpu.WriteGp0Packet(stackalloc uint[]
            {
                0x60000000u | ((uint)b0 << 16) | ((uint)g0 << 8) | r0,
                ((uint)(ushort)y << 16) | (ushort)x,
                ((uint)(ushort)h << 16) | (ushort)w
            });
            GpuHle.Backend?.FillDisplayMargins(clipX, clipY, clipW, clipH,
                (ushort)((r0 >> 3) | ((g0 >> 3) << 5) | ((b0 >> 3) << 10)));
        }

        if (Event.HasAnyListeners<DrawEnvEvent>())
        {
            var e = _drawEnvEvent;
            e.Context = c;
            e.Memory = m;
            e.ClipX = clipX;
            e.ClipY = clipY;
            e.ClipW = clipW;
            e.ClipH = clipH;
            e.OfsX = ofsX;
            e.OfsY = ofsY;
            e.IsBackground = isbg != 0;
            Event.Dispatch(e);
        }

        c.V0 = c.A0;
    }
    
    private static int _videoMode = -1;
    
    public static bool Pal
    {
        get
        {
            if (_videoMode < 0)
            {
                if (Runtime.Cd == null) return false;
                _videoMode = European() ? 1 : 0;
            }

            return _videoMode == 1;
        }
    }
    
    private static bool European()
    {
        var id = Assets.AssetApi.GameId;
        return id.StartsWith("SCES", StringComparison.Ordinal) 
               || id.StartsWith("SLES", StringComparison.Ordinal)
               || id.StartsWith("SCED", StringComparison.Ordinal) 
               || id.StartsWith("SLED", StringComparison.Ordinal);
    }
    
    public static void SetVideoMode(CpuContext c, IMemory m)
    {
        c.V0 = Pal ? 1u : 0u;
        _videoMode = c.A0 != 0 ? 1 : 0;
    }
    
    public static void GetVideoMode(CpuContext c, IMemory m)
    {
        c.V0 = Pal ? 1u : 0u;
    }
    
    public static void PutDispEnv(CpuContext c, IMemory m)
    {
        var gpu = Runtime.Gpu;
        if (gpu == null)
        {
            c.V0 = c.A0;
            return;
        }

        var env = c.A0;
        short dispX = S16(m, env + 0x00), dispY = S16(m, env + 0x02);
        short dispW = S16(m, env + 0x04), dispH = S16(m, env + 0x06);
        short scrX = S16(m, env + 0x08), scrY = S16(m, env + 0x0A);
        short scrW = S16(m, env + 0x0C), scrH = S16(m, env + 0x0E);
        var isinter = m.ReadU8(env + 0x10);
        var isrgb24 = m.ReadU8(env + 0x11);
        var pal = Pal;
        
        gpu.WriteGp1(0x05000000u | (((uint)dispY & 0x3FF) << 10) | ((uint)dispX & 0x3FF));

        var hStart = scrX * 10 + 0x260;
        var vStart = scrY + (pal ? 0x13 : 0x10);
        var hEnd = hStart + (scrW != 0 ? scrW * 10 : 2560);
        var vEnd = vStart + (scrH != 0 ? scrH : 240);
        hStart = Math.Clamp(hStart, 500, 3290);
        hEnd = Math.Clamp(hEnd, hStart + 0x50, 3290);
        vStart = Math.Clamp(vStart, 0x10, pal ? 310 : 256);
        vEnd = Math.Clamp(vEnd, vStart + 2, pal ? 312 : 258);
        gpu.WriteGp1(0x06000000u | (((uint)hEnd & 0xFFF) << 12) | ((uint)hStart & 0xFFF));
        gpu.WriteGp1(0x07000000u | (((uint)vEnd & 0x3FF) << 10) | ((uint)vStart & 0x3FF));

        var mode = 0x08000000u;
        if (pal) mode |= 0x8;
        if (isrgb24 != 0) mode |= 0x10;
        if (isinter != 0) mode |= 0x20;
        if (dispW <= 280)
        {
        }
        else if (dispW <= 352)
        {
            mode |= 1;
        }
        else if (dispW <= 400)
        {
            mode |= 0x40;
        }
        else if (dispW <= 560)
        {
            mode |= 2;
        }
        else
        {
            mode |= 3;
        }

        if (dispH > (pal ? 288 : 256)) mode |= 0x24;
        gpu.WriteGp1(mode);

        GpuHle.NotifyDisplay(dispX, dispY, dispW, dispH);

        FlipFrame(dispX, dispY);

        if (Event.HasAnyListeners<DispEnvEvent>())
        {
            var e = _dispEnvEvent;
            e.Context = c;
            e.Memory = m;
            e.X = dispX;
            e.Y = dispY;
            e.W = dispW;
            e.H = dispH;
            Event.Dispatch(e);
        }

        c.V0 = c.A0;
    }

    private static short S16(IMemory m, uint addr)
    {
        return (short)m.ReadU16(addr);
    }

    private static uint GetCs(short x, short y)
    {
        x = short.Clamp(x, 0, VramShadow.Width - 1);
        y = short.Clamp(y, 0, VramShadow.Height - 1);
        return 0xE3000000u | (((uint)y & 0x3FF) << 10) | ((uint)x & 0x3FF);
    }

    private static uint GetCe(short x, short y)
    {
        x = short.Clamp(x, 0, VramShadow.Width - 1);
        y = short.Clamp(y, 0, VramShadow.Height - 1);
        return 0xE4000000u | (((uint)y & 0x3FF) << 10) | ((uint)x & 0x3FF);
    }

    private static int _flipX = -1, _flipY = -1;
    private static double _autoMark;

    //this is not the best method probably, but some games get stuck on this and i havent found a better way
    private const double FlipGrace = 100.0;

    private static void FlipFrame(int x, int y)
    {
        if (x == _flipX && y == _flipY) return;

        _flipX = x;
        _flipY = y;
        AutoPresent();
    }

    private static void AutoPresent()
    {
        var now = Interrupts.ClockMs;
        if (now - LibEtc.LastWaitMs < FlipGrace) return;
        if (now - _autoMark < Host.FrameClock.FrameMs * 0.5)
        {
            // A slow tick can be followed by a short one. The guest IRQ
            // guard still applies, but two completed race views must never
            // become one split-screen graph. Publish only the graphics.
            if (!Interrupts.Turbo && Interp.Interp.EffectiveTarget > 64)
                Interp.Interp.Backend?.PublishShortRaceFrame();
            return;
        }

        _autoMark = now;
        Runtime.PresentFrame();
    }

    private static uint _curCs = 0xE3000000u, _curCe = 0xE4000000u, _curOfs = 0xE5000000u;

    private static (short X, short Y, short W, short H) ReadRect(IMemory m, uint p)
    {
        return (S16(m, p), S16(m, p + 2), S16(m, p + 4), S16(m, p + 6));
    }


    private static short Clamp(short v, int max)
    {
        return (short)Math.Clamp((int)v, 0, max);
    }

    private const int VramW = 1024;
    private const int VramH = 512;

    private static uint Pack(short lo, short hi)
    {
        return ((uint)(ushort)hi << 16) | (ushort)lo;
    }

    public static void LoadImage(CpuContext c, IMemory m)
    {
        var gpu = Runtime.Gpu;
        if (gpu == null)
        {
            c.V0 = 0xFFFFFFFFu;
            return;
        }

        var r = ReadRect(m, c.A0);
        var src = c.A1;
        short w = Clamp(r.W, VramW), h = Clamp(r.H, VramH);
        var words = (w * h + 1) / 2;
        if (words <= 0)
        {
            c.V0 = 0xFFFFFFFFu;
            return;
        }

        if (Gpu.AcceptsNativeDraws)
        {
            if (m is not PSMemory ram || !ram.TryWords(src, words, out var texture) ||
                !gpu.TryUploadNativeImage(r.X, r.Y, w, h, texture))
            {
                gpu.BeginImageUpload(r.X, r.Y, w, h);
                for (var i = 0; i < words; i++)
                    gpu.UploadImageWord(m.ReadU32(src + (uint)i * 4u));
            }
            c.V0 = 0u;
            return;
        }

        gpu.WriteGp0(0x01000000u);
        gpu.WriteGp0(0xA0000000u);
        gpu.WriteGp0(Pack(r.X, r.Y));
        gpu.WriteGp0(Pack(w, h));
        for (var i = 0; i < words; i++)
            gpu.WriteGp0(m.ReadU32(src + (uint)i * 4u));

        c.V0 = 0u;
    }

    public static void StoreImage(CpuContext c, IMemory m)
    {
        var gpu = Runtime.Gpu;
        if (gpu == null)
        {
            c.V0 = 0xFFFFFFFFu;
            return;
        }

        var r = ReadRect(m, c.A0);
        var dst = c.A1;
        short w = Clamp(r.W, VramW), h = Clamp(r.H, VramH);
        var words = (w * h + 1) / 2;
        if (words <= 0)
        {
            c.V0 = 0xFFFFFFFFu;
            return;
        }

        if (Gpu.AcceptsNativeDraws) gpu.BeginImageReadback(r.X, r.Y, w, h);
        else
        {
            gpu.WriteGp0(0x01000000u);
            gpu.WriteGp0(0xC0000000u);
            gpu.WriteGp0(Pack(r.X, r.Y));
            gpu.WriteGp0(Pack(w, h));
        }
        for (var i = 0; i < words; i++)
            m.WriteU32(dst + (uint)i * 4u, gpu.ReadData());

        c.V0 = 0u;
    }

    public static void MoveImage(CpuContext c, IMemory m)
    {
        var gpu = Runtime.Gpu;
        if (gpu == null)
        {
            c.V0 = 0xFFFFFFFFu;
            return;
        }

        var r = ReadRect(m, c.A0);
        if (r.W == 0 || r.H == 0)
        {
            c.V0 = 0xFFFFFFFFu;
            return;
        }

        if (Gpu.AcceptsNativeDraws) gpu.CopyImage(r.X, r.Y, (short)c.A1, (short)c.A2, r.W, r.H);
        else gpu.WriteGp0Packet(stackalloc uint[]
        {
            0x80000000u, Pack(r.X, r.Y), Pack((short)c.A1, (short)c.A2), Pack(r.W, r.H)
        });

        c.V0 = 0u;
    }

    public static void ClearImage(CpuContext c, IMemory m)
    {
        var gpu = Runtime.Gpu;
        if (gpu == null)
        {
            c.V0 = 0xFFFFFFFFu;
            return;
        }

        var r = ReadRect(m, c.A0);
        short w = Clamp(r.W, VramW - 1), h = Clamp(r.H, VramH - 1);
        var color = ((c.A3 & 0xFFu) << 16) | ((c.A2 & 0xFFu) << 8) | (c.A1 & 0xFFu);

        if (Gpu.AcceptsNativeDraws) gpu.ClearNativeImage(r.X, r.Y, w, h, color);
        else if ((r.X & 0x3F) != 0 || (w & 0x3F) != 0)
        {
            gpu.WriteGp0(0xE3000000u);
            gpu.WriteGp0(0xE4FFFFFFu);
            gpu.WriteGp0(0xE5000000u);
            gpu.WriteGp0(0xE6000000u);
            gpu.WriteGp0(0x60000000u | color);
            gpu.WriteGp0(Pack(r.X, r.Y));
            gpu.WriteGp0(Pack(w, h));
            gpu.WriteGp0(_curCs);
            gpu.WriteGp0(_curCe);
            gpu.WriteGp0(_curOfs);
        }
        else
        {
            gpu.WriteGp0(0xE6000000u);
            gpu.WriteGp0(0x02000000u | color);
            gpu.WriteGp0(Pack(r.X, r.Y));
            gpu.WriteGp0(Pack(w, h));
        }

        c.V0 = 0u;
    }

    private static uint GetOfs(short x, short y)
    {
        return 0xE5000000u | (((uint)y & 0x7FF) << 11) | ((uint)x & 0x7FF);
    }

    private static uint GetMode(int dfe, int dtd, ushort tpage)
    {
        return (dtd != 0 ? 0xE1000200u : 0xE1000000u) | (dfe != 0 ? 0x400u : 0u) | ((uint)tpage & 0x9FF);
    }

    private static uint GetTw(short x, short y, short w, short h)
    {
        var c0 = ((uint)x & 0xFF) >> 3;
        var c1 = ((uint)y & 0xFF) >> 3;
        var c2 = ((uint)-w & 0xFF) >> 3;
        var c3 = ((uint)-h & 0xFF) >> 3;
        return 0xE2000000u | (c1 << 15) | (c0 << 10) | (c3 << 5) | c2;
    }
}
