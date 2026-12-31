using System.Numerics;

namespace RecompOne.Runtime.Hle;

public struct HleVertex
{
    public float X, Y;
    public float Z;
    public byte R, G, B;
    public float U, V;
    public bool HasGteZ;
    public float Depth;
    public float WorldDepthScale, WorldDepthBias;
    public float ClipDistance; // Signed model-space distance. Zero keeps unclipped draws unchanged.
    public uint DepthOwner;
    public byte ModelPart; // One-based slot within the owner. Zero means untracked.
    public bool SurfaceDecal;
    public int Transform;
    public bool Native;
    public bool IgnoreDepth;
    public Vector3 Camera;
    // Optical center (including draw offset) and focal length of a tracked world vertex.
    public Vector3 Projection;
}

public struct PrimFlags
{
    public bool Textured, SemiTrans, RawTexture, Gouraud;
    public bool FontGlyph;
    public GlyphAtlas? Atlas;
    public int Cell;
    public ushort TPage;
    public ushort Clut;
    public int OtIndex;
    public bool UseImage;
    public bool QuantizedAlpha;
    public int Image;
    public SpriteDissolve Dissolve;
    public Vector4 InsetBounds;
    // Adjacent columns at minimum and maximum U. Low word = bottom UV,
    // high word = texture page or tagged palette. Zero leaves a boundary open.
    public uint HorizonLeft, HorizonRight;
    // Top/bottom neighbours may change both page and palette. Bit 31 mirrors the row.
    public uint DomeTop, DomeBottom;
    public byte DomeTopPage, DomeBottomPage;

    // Lens geometry retains its own blend when the sky and camera effects
    // are submitted in separate passes. Other primitives inherit the page.
    public bool Additive;
    // One-based scene view for track lamps. Screen effects use a stable
    // source and part id instead, never a position in the sorted draw list.
    public byte LampView;
    public ulong LightKey;
    public readonly int BlendMode => Additive ? 1 : (TPage >> 5) & 3;
}

// Cells contain either a font coverage mask or premultiplied RGBA artwork.
// Both layouts reserve two texels around each cell for bilinear sampling.
public sealed record GlyphAtlas(int Columns, int Rows, int CellSize, Func<byte[]> Rasterize, bool AlwaysVisible = false);

public struct HleRect
{
    // Optional normalized crop within the cell, used for moving instruments.
    public Vector4 AtlasWindow;
    public float X, Y;
    public int W, H;
    public short U, V;
    public byte R, G, B;
}

public struct HleDrawEnv
{
    public bool FitHud;
    public int HorizontalAnchor;
    public bool MenuModelFrame;
    public int ClipX0, ClipY0, ClipX1, ClipY1;
    public int TwMaskX, TwMaskY, TwOffX, TwOffY;
    public bool SetMask, CheckMask, Dither;
}

public struct HleDispEnv
{
    public int X, Y, W, H;
    public bool Rgb24, Interlace;
}
