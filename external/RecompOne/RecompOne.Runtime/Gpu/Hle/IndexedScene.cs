using System.Numerics;
using System.Runtime.InteropServices;
using System.Collections.Concurrent;

namespace RecompOne.Runtime.Hle;

public sealed class IndexedMesh(byte[] vertices, ushort[] indices)
{
    // Four position components, UV, RGBA8 and four unsigned 16-bit tile bounds.
    public const int VertexStride = 36;
    internal readonly byte[] Vertices = vertices;
    internal readonly ushort[] Indices = indices;
}

public sealed class MeshAtlas(int width, int height)
{
    internal readonly int Width = width, Height = height;
    // Texture conversion runs on the game thread. The producer's source
    // pointer expires on return, and the GL consumer may skip an entire scene.
    // Keep each region alive until upload, even if the frame is recycled.
    internal sealed unsafe class Region : SafeHandle
    {
        internal readonly int X, Y, Width, Height;
        public override bool IsInvalid => handle == 0;
        internal Region(int x, int y, int w, int h, ReadOnlySpan<uint> pixels) : base(0, true)
        {
            (X,Y,Width,Height) = (x,y,w,h);
            SetHandle((nint)NativeMemory.Alloc((nuint)pixels.Length, sizeof(uint)));
            pixels.CopyTo(new Span<uint>((void*)handle, pixels.Length));
        }
        protected override bool ReleaseHandle()
        {
            NativeMemory.Free((void*)handle);
            return true;
        }
    }
    private readonly Lock _gate = new();
    private List<Region> _uploads = [];
    internal bool Pending { get { lock (_gate) return _uploads.Count != 0; } }

    // New regions in a resident atlas never overwrite a region referenced by a queued frame.
    public void Upload(int x, int y, int width, int height, uint[] pixels) =>
        Upload(x, y, width, height, pixels.AsSpan());

    public void Upload(int x, int y, int width, int height, ReadOnlySpan<uint> pixels)
    {
        if (width <= 0 || height <= 0 || x < 0 || x > Width - width || y < 0 || y > Height - height ||
            pixels.Length != (long)width * height) throw new ArgumentOutOfRangeException(nameof(pixels));
        var region = new Region(x, y, width, height, pixels);
        lock (_gate)
            _uploads.Add(region);
    }

    internal List<Region> TakeUploads()
    {
        lock (_gate)
        {
            var result = _uploads;
            _uploads = [];
            return result;
        }
    }
}

public readonly record struct IndexedDraw(IndexedMesh Mesh, MeshAtlas Atlas, uint FirstVertex,
    uint FirstIndex, uint Count, Matrix4x4 Projection, bool TwoSided, bool Cutout, bool DepthWrite, int Blend,
    int LightOffset = 0, float PaletteNear = 0, float PaletteScale = 0);

// Only the recording thread appends. Once submitted, the frame graph owns
// both lists through every replay, including its lifetime as the previous frame.
public sealed class IndexedScene
{
    private static readonly ConcurrentQueue<IndexedScene> Free = new();
    private readonly List<IndexedDraw>? _commands;
    private readonly List<uint>? _lighting;
    private readonly IndexedDraw[]? _fixed;
    private readonly uint[]? _samples;
    public ReadOnlySpan<IndexedDraw> Draws => _commands == null ? _fixed : CollectionsMarshal.AsSpan(_commands);
    public ReadOnlySpan<uint> VertexLights => _lighting == null ? _samples : CollectionsMarshal.AsSpan(_lighting);
    public int OffsetX { get; internal set; }
    public int OffsetY { get; internal set; }
    public bool ClipToView { get; set; }
    public bool ReverseWinding { get; set; }
    public uint ViewId { get; set; }
    public SceneCamera Camera { get; set; }
    internal float Weight = 1f;
    internal Matrix4x4 Delta;

    internal bool CanBlend(IndexedScene old) =>
        ViewId == old.ViewId && ReverseWinding == old.ReverseWinding && ClipToView == old.ClipToView &&
        Camera.CanBlend(old.Camera);

    internal void Pose(IndexedScene? previous, float weight)
    {
        Weight = previous == null ? 1f : weight;
        if (Weight < 1f) Delta = Camera.Relative(previous!.Camera, Weight);
    }

    public IndexedScene(IndexedDraw[] draws, int x, int y, bool clip, bool reversed = false, uint[]? lights = null)
    {
        _fixed = draws;
        _samples = lights;
        OffsetX = x;
        OffsetY = y;
        ClipToView = clip;
        ReverseWinding = reversed;
    }

    private IndexedScene()
    {
        _commands = new(128);
        _lighting = new(4096);
    }

    public static IndexedScene Rent() => Free.TryDequeue(out var scene) ? scene : new();

    public void Append(in IndexedDraw command, ReadOnlySpan<uint> lights)
    {
        _commands!.Add(command with { LightOffset = _lighting!.Count });
        _lighting.AddRange(lights);
    }

    internal void Retire()
    {
        if (_commands == null) return;
        _commands.Clear();
        _lighting!.Clear();
        ClipToView = ReverseWinding = false;
        OffsetX = OffsetY = 0;
        ViewId = 0;
        Camera = default;
        Weight = 1f;
        if (Free.Count < 16) Free.Enqueue(this);
    }
}
