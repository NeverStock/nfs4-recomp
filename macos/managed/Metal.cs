using System.Runtime.InteropServices;

namespace RecompOne.Runtime.Hle;

// All rendering and resource management lives on the host thread. No GL context
// or GL objects are created for these handles.
internal static unsafe class Metal
{
    private const string Lib = "nfs4-metal";
    [DllImport(Lib)] internal static extern int metal_init(nint window, int scale);
    [DllImport(Lib)] internal static extern void metal_shutdown();
    [DllImport(Lib)] internal static extern void metal_vsync(int enabled);
    [DllImport(Lib)] internal static extern uint metal_texture(int width, int height, int layers = 1);
    [DllImport(Lib)] internal static extern void metal_delete(uint handle);
    [DllImport(Lib)] internal static extern void metal_upload(uint texture, int x, int y, int w, int h, void* bytes, int channels);
    [DllImport(Lib)] internal static extern void metal_fill(uint target, int x, int y, int w, int h, ushort color);
    [DllImport(Lib)] internal static extern void metal_copy(uint src, uint dst, int x, int y, int dx, int dy, int w, int h);
    [DllImport(Lib)] internal static extern void metal_vram(uint texture, int x, int y, int w, int h, ushort* bytes, int read);
    [DllImport(Lib)] internal static extern int metal_probe_submit(uint texture, int x, int y);
    [DllImport(Lib)] internal static extern int metal_probe_collect(ushort* bytes, int wait);
    [DllImport(Lib)] internal static extern void metal_resolve(uint vram, uint pages, int layer, int x, int y, int cx, int cy, int kind, uint palette);
    [DllImport(Lib)] internal static extern void metal_prims(uint target, uint vram, uint pages, uint image, uint replace,
        uint palette, uint previous, void* vertices, int count, void* uniforms, int* edges, int edgeCount,
        int x, int y, int w, int h, int depth, int owner, int decal, int wheel, int reset, void* passes, int passCount, uint vehicle, int hud);
    [DllImport(Lib)] internal static extern uint metal_buffer(void* data, int size);
    [DllImport(Lib)] internal static extern void metal_scene(uint target, int x, int y, int w, int h, uint* lights, int count, int reverse, int fx, void* camera);
    [DllImport(Lib)] internal static extern void metal_mesh(uint atlas, uint vertices, uint indices, uint offset, uint first, uint count, int light, int flags, void* uniforms);
    [DllImport(Lib)] internal static extern void metal_scene_aa(uint target, int mode);
    [DllImport(Lib)] internal static extern void metal_display(uint src, uint dst, int x, int y, int w, int h, int mode);
    internal static uint RaceTexture;
    [DllImport(Lib)] internal static extern int metal_fx_capabilities();
    [DllImport(Lib)] internal static extern void metal_prepare_temporal(int width, int height, int mode);
    [DllImport(Lib)] internal static extern int metal_temporal(uint texture, int width, int height, int outputRate);
    [DllImport(Lib)] internal static extern void metal_present_generated();
    internal static volatile bool Generating;
    internal static bool Midpoint;

    internal static bool CanPair
    {
        get
        {
            int rate = Interp.Interp.OutputTarget;
            return Interp.Interp.VSync && rate >= 100 && (rate & 1) == 0 &&
                   rate <= Interp.Interp.RefreshRate && !Interrupts.Turbo;
        }
    }

    internal static void Scale(uint texture, int w, int h)
    {
        int mode = Host.HostWindow.DisplayModes.MetalFX;
        int result = 0;
        if (mode >= 2)
        {
            // Target is the final display rate. The native race scheduler
            // requires >= 50 real frames/s. Never double the simulation.
            result = metal_temporal(texture, w, h, mode == 3 && CanPair ? Interp.Interp.OutputTarget : 0);
        }
        Generating = result >= 2;
        Midpoint = result == 3;
        if (result == 0 && mode > 0) metal_spatial(texture, w, h);
    }
    [DllImport(Lib)] internal static extern void metal_spatial(uint texture, int width, int height);
    [DllImport(Lib)] internal static extern int metal_begin_ui(int w, int h, float r, float g, float b, int unlocked);
    [DllImport(Lib)] internal static extern void metal_ui_buffers(void* vertices, int count, void* indices, int length);
    [DllImport(Lib)] internal static extern void metal_ui_draw(uint texture, int x, int y, int w, int h, uint vertex, uint index, uint count, float vivid);
    [DllImport(Lib)] internal static extern void metal_present();

    internal static uint Upload(ReadOnlySpan<byte> pixels, int w, int h, int channels = 4, uint texture = 0)
    {
        if (w < 1 || h < 1 || (long)w * h * channels > pixels.Length) throw new ArgumentException("Invalid image size");
        if (texture == 0) texture = metal_texture(w, h);
        fixed (byte* p = pixels) metal_upload(texture, 0, 0, w, h, p, channels);
        return texture;
    }
}

internal sealed unsafe class MetalVram : IGlVram, IVisibilityTransfer
{
    public bool SupportsVisibility => true;
    public void SubmitVisibility(int x, int y)
    {
        if (Metal.metal_probe_submit(Texture, x, y) != 1)
            throw new InvalidOperationException("Cannot submit Metal visibility read.");
    }
    public bool CollectVisibility(Span<ushort> pixels, bool wait)
    {
        if (pixels.Length < 25) throw new ArgumentException("Expected a 5x5 sample.", nameof(pixels));
        fixed (ushort* p = pixels)
        {
            int status = Metal.metal_probe_collect(p, wait ? 1 : 0);
            if (status < 0) throw new InvalidOperationException("Metal visibility read failed.");
            return status == 1;
        }
    }
    public uint Texture { get; private set; }
    public void Init() => Texture = Metal.metal_texture(GlVram.Width, GlVram.Height);
    public void Fill(int x, int y, int w, int h, ushort color) => Metal.metal_fill(Texture, x, y, w, h, color);
    public void CopyRect(int x, int y, int dx, int dy, int w, int h) => Metal.metal_copy(Texture, Texture, x, y, dx, dy, w, h);
    public void WriteRect(int x, int y, int w, int h, ReadOnlySpan<ushort> px)
    {
        if (w <= 0 || h <= 0 || (long)w * h > px.Length) return;
        fixed (ushort* p = px) Metal.metal_vram(Texture, x, y, w, h, p, 0);
    }
    public void ReadRect(int x, int y, int w, int h, Span<ushort> px)
    {
        if (w <= 0 || h <= 0 || (long)w * h > px.Length) return;
        fixed (ushort* p = px) Metal.metal_vram(Texture, x, y, w, h, p, 1);
    }
    public void Dispose() => Metal.metal_delete(Texture);
    public uint Fbo => 0;
    public void BindDraw() => throw new NotSupportedException();
    public void SampleBarrier() => throw new NotSupportedException();
    public uint BeginDestRead(uint t, int tw, int th, int x, int y, int w, int h) => throw new NotSupportedException();
}
