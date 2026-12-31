using RecompOne.Runtime.Config;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Interp;

NativeGeometry.Enabled = true;
for (int i = 0; i < 8; i++) VideoRate.Push(1);
foreach (int hz in new[] { 60, 75, 90, 120, 144, 165, 240, 320 })
{
    ConfigManager.View.SetInt(Interp.KeyFps, hz);
    Interp.Load();
    var output = new MenuSurface();
    var gpu = new InterpBackend(output);
    var trophy = new PrimFlags { Textured = true, TPage = 10, Clut = 499 * 64 + 36 };

    // Seed a previous frame, then overwrite the same atlas and palette
    // after each draw. The new data belongs to the following tick.
    void Upload(ushort value)
    {
        // Alternate a single transfer with a run that the menu batcher packs.
        int rows = value % 2 == 0 ? 8 : 1;
        for (int y = 0; y < rows; y++)
            gpu.WriteVram(640, y, 1, 1, [value]);
        gpu.WriteVram(576, 499, 1, 1, [value]);
    }

    int shown = 0;
    for (ushort tick = 1; tick <= 61; tick++)
    {
        if (tick == 1) Upload(tick);
        gpu.DrawTri(default, default, default, trophy);
        Upload((ushort)(tick + 1));
        gpu.Publish();
        if (!gpu.Acquire()) throw new Exception("Missing menu tick");
        int frames = gpu.BeginPresent();
        for (int i = 0; i < frames; i++)
        {
            gpu.Compose(i);
            if (output.Page != (tick, tick))
                throw new Exception($"{hz} Hz, tick {tick}, swap {i + 1}: drew {output.Page}");
        }
        // A synchronous read may request the endpoint after a fractional swap.
        gpu.ComposeEndpoint();
        if (output.Page != (tick, tick))
            throw new Exception($"{hz} Hz, tick {tick}: endpoint drew {output.Page}");
        if (tick > 1) shown += frames;
        gpu.EndPresent();
    }
    if (shown != hz || output.Texture != 62 || output.Palette != 62)
        throw new Exception($"{hz} Hz: lost a presentation or final upload");
    Console.WriteLine($"{hz} Hz: {shown} menu presentations passed");
}

sealed class MenuSurface : IGpuBackend
{
    public bool Ready => true;
    public ushort Texture, Palette;
    public (ushort, ushort) Page;

    public void DrawTri(in HleVertex a, in HleVertex b, in HleVertex c, in PrimFlags f)
        => Page = (Texture, Palette);

    public void WriteVram(int x, int y, int w, int h, ReadOnlySpan<ushort> px)
    {
        if (x == 640 && y == 0) Texture = px[0];
        if (x == 576 && y == 499) Palette = px[0];
    }

    public void SetDrawEnv(in HleDrawEnv env) { }
    public void DrawRect(in HleRect r, in PrimFlags f) { }
    public void DrawLine(in HleVertex a, in HleVertex b, in PrimFlags f) { }
    public void FillRect(int x, int y, int w, int h, ushort color15) { }
    public void CopyVram(int sx, int sy, int dx, int dy, int w, int h) { }
    public void ReadVram(int x, int y, int w, int h, Span<ushort> px) { }
    public int RegisterImage(ReadOnlySpan<byte> rgba, int width, int height) => 0;
    public void Flush() { }
    public void Present(in HleDispEnv disp) { }
}
