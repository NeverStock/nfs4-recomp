namespace RecompOne.Runtime.Hle;

public readonly struct NativeDraw
{
    private enum Kind { Rectangle, Quad, Triangle, Line, DrawMode, ViewSetup, Clip, WriteMask }

    private readonly Kind _kind;
    private readonly HleRect _rect;
    private readonly NativeViewEnvironment _environment;
    private readonly HleVertex _a, _b, _c, _d;
    private readonly PrimFlags _material;
    private readonly ushort _mode;
    private readonly bool _hasTextureWindow;
    private readonly byte _maskX, _maskY, _windowX, _windowY;
    public bool AfterScene { get; }
    public int HudAnchor { get; }

    public NativeDraw(in HleRect rect, in PrimFlags material, int hudAnchor)
    {
        _kind = Kind.Rectangle;
        _rect = rect;
        _material = material;
        HudAnchor = hudAnchor;
    }

    public NativeDraw(in HleVertex a, in HleVertex b, in HleVertex c, in HleVertex d,
        in PrimFlags material, int hudAnchor = 0, bool afterScene = false)
    {
        _kind = Kind.Quad;
        _a = a;
        _b = b;
        _c = c;
        _d = d;
        _material = material;
        HudAnchor = hudAnchor;
        AfterScene = afterScene;
    }

    public NativeDraw(ushort mode, bool afterScene = false) : this(Kind.DrawMode, mode, afterScene) { }

    public NativeDraw(in NativeViewEnvironment environment)
    {
        _kind = Kind.ViewSetup;
        _environment = environment;
    }

    public NativeDraw(int clipX, int clipY, int clipWidth, int clipHeight)
    {
        _kind = Kind.Clip;
        _rect = new HleRect { X = clipX, Y = clipY, W = clipWidth, H = clipHeight };
    }

    public NativeDraw(ushort mode, byte maskX, byte maskY, byte windowX, byte windowY, bool afterScene = false)
        : this(mode, afterScene)
    {
        _hasTextureWindow = true;
        (_maskX, _maskY, _windowX, _windowY) = (maskX, maskY, windowX, windowY);
    }

    private NativeDraw(Kind kind, in HleVertex a, in HleVertex b, in HleVertex c,
        in PrimFlags material, bool afterScene)
    {
        _kind = kind;
        _a = a;
        _b = b;
        _c = c;
        _material = material;
        AfterScene = afterScene;
    }

    public static NativeDraw Triangle(in HleVertex a, in HleVertex b, in HleVertex c,
        in PrimFlags material, bool afterScene = false) =>
        new(Kind.Triangle, a, b, c, material, afterScene);

    public static NativeDraw Line(in HleVertex a, in HleVertex b, in PrimFlags material, bool afterScene = false) =>
        new(Kind.Line, a, b, default, material, afterScene);

    private NativeDraw(Kind kind, ushort mode, bool afterScene)
    {
        _kind = kind;
        _mode = mode;
        AfterScene = afterScene;
    }

    public static NativeDraw WriteMask(bool set, bool check, bool afterScene = false) =>
        new(Kind.WriteMask, (ushort)((set ? 1 : 0) | (check ? 2 : 0)), afterScene);

    internal void Submit(Gpu gpu)
    {
        switch (_kind)
        {
            case Kind.Rectangle:
                gpu.DrawNativeRectangle(_rect, _material, HudAnchor);
                break;
            case Kind.Quad:
                gpu.DrawNativeQuad(_a, _b, _c, _d, _material, HudAnchor);
                break;
            case Kind.Triangle:
                gpu.DrawNativeTriangle(_a, _b, _c, _material);
                break;
            case Kind.Line:
                gpu.DrawNativeLine(_a, _b, _material);
                break;
            case Kind.DrawMode:
                gpu.SetNativeDrawMode(_mode);
                if (_hasTextureWindow)
                    gpu.SetNativeTextureWindow(_maskX, _maskY, _windowX, _windowY);
                break;
            case Kind.ViewSetup:
                gpu.BeginNativeView(_environment);
                break;
            case Kind.Clip:
                gpu.SetNativeClip((int)_rect.X, (int)_rect.Y, _rect.W, _rect.H);
                break;
            case Kind.WriteMask:
                gpu.SetNativeWriteMask(_mode);
                break;
        }
    }
}
