using RecompOne.Runtime.Hle;
using System.Runtime.InteropServices;

namespace RecompOne.Runtime.Interp;

internal enum GraphOp : byte
{
    DrawEnv,
    Tri,
    Rect,
    Line,
    Fill,
    DisplayMargins,
    CopyVram,
    WriteVram,
    IndexedScene
}

internal struct TriRecord
{
    public HleVertex A;
    public HleVertex B;
    public HleVertex C;
    public PrimFlags Flags;
    public int Transform;
    public float OffsetX;
    public float OffsetY;
}

internal struct TransformRecord
{
    public int Serial;
    public uint DepthOwner;
    public byte ModelPart; // One-based slot within the owner. Zero means untracked.
    public float WorldDepthScale;
    public uint Key;
    public uint Pages;
    public float U0, U1, V0, V1;
    public int Ord;
    public short R0, R1, R2, R3, R4, R5, R6, R7, R8;
    public int TX, TY, TZ;
    public int H, OFX, OFY;
    public float Vx, Vy, Vz;
    public float Sx, Sy;
    public float Vsx, Vsy;
    public bool Screened;
    public int Tris;
    public int Match;
    public bool Lerp;
    public int Held;
}

internal struct RectRecord
{
    public HleRect Rect;
    public PrimFlags Flags;
    public int OffsetX, OffsetY;
}

internal struct LineRecord
{
    public HleVertex A;
    public HleVertex B;
    public PrimFlags Flags;
    public int OffsetX, OffsetY;
}

internal struct FillRecord
{
    public int X;
    public int Y;
    public int W;
    public int H;
    public ushort Color;
}

internal struct CopyRecord
{
    public int Sx;
    public int Sy;
    public int Dx;
    public int Dy;
    public int W;
    public int H;
}

internal struct WriteRecord
{
    public int X;
    public int Y;
    public int W;
    public int H;
    public int Offset;
    public int Length;
}

internal sealed class FrameGraph
{
    internal double PublishedMs;
    internal HleDispEnv? DisplayPage;
    internal float SceneAspect;
    public readonly List<GraphOp> Ops = [];
    public readonly List<int> Slots = [];
    public readonly List<HleDrawEnv> Envs = [];
    public readonly List<TriRecord> Tris = [];
    public readonly List<TransformRecord> Transforms = [];
    public readonly List<RectRecord> Rects = [];
    public readonly List<LineRecord> Lines = [];
    public readonly List<FillRecord> Fills = [];
    public readonly List<CopyRecord> Copies = [];
    public readonly List<WriteRecord> Writes = [];
    public readonly List<ushort> Pixels = [];
    public readonly List<IndexedScene> Scenes = [];
    public readonly LightMotion Lights = new();
    public byte[] MoviePixels = [];
    public int MovieWidth, MovieHeight;
    internal double MenuDeadlineMs;
    internal int MenuPageStart = -1;
    internal readonly List<PrimFlags> MenuPages = [];
    internal int FrontMode, FrontVBlank, MoviePage, FrontSectors, FrontLba, FrontDrive, FrontModel;

    public void CaptureMovie(Gpu gpu)
    {
        int width = gpu.DisplayWidth, height = gpu.DisplayHeight;
        if (width <= 0 || height <= 0 || height > Gpu.VramHeight || width * 3 > Gpu.VramWidth * 2) return;
        int stride = width * 3, length = stride * height;
        if (MoviePixels.Length < length) MoviePixels = new byte[length];
        var vram = MemoryMarshal.AsBytes(gpu.Vram.AsSpan());
        int origin = (gpu.DisplayY * Gpu.VramWidth + gpu.DisplayX) * 2;
        for (int y = 0; y < height; y++)
        {
            int start = (origin + y * Gpu.VramWidth * 2) & (vram.Length - 1);
            int first = Math.Min(stride, vram.Length - start);
            vram.Slice(start, first).CopyTo(MoviePixels.AsSpan(y * stride));
            if (first < stride) vram[..(stride - first)].CopyTo(MoviePixels.AsSpan(y * stride + first));
        }
        MovieWidth = width;
        MovieHeight = height;
        Interpolatable = false;
    }
    
    public bool Interpolatable = true;
    
    public bool IsEmpty => Ops.Count == 0;
    
    public void Clear()
    {
        DisplayPage = null;
        SceneAspect = 0;
        MenuPageStart = -1;
        MenuPages.Clear();
        Ops.Clear();
        Slots.Clear();
        Envs.Clear();
        Tris.Clear();
        Transforms.Clear();
        Lights.Clear();
        Rects.Clear();
        Lines.Clear();
        Fills.Clear();
        Copies.Clear();
        Writes.Clear();
        Pixels.Clear();
        foreach (var scene in Scenes) scene.Retire();
        Scenes.Clear();
        MovieWidth = MovieHeight = 0;
        Interpolatable = true;
    }
    
    public void Add(GraphOp op, int slot)
    {
        Ops.Add(op);
        Slots.Add(slot);
    }
    
    public int AddPixels(ReadOnlySpan<ushort> pixels)
    {
        var offset = Pixels.Count;
        CollectionsMarshal.SetCount(Pixels, checked(offset + pixels.Length));
        pixels.CopyTo(CollectionsMarshal.AsSpan(Pixels)[offset..]);
        return offset;
    }
}
