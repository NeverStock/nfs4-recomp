using Silk.NET.OpenGL;

namespace RecompOne.Runtime.Hle;

public sealed class GlDisplayRt
{
    public int X, Y, W, H;
    public int Margin;
    public uint Tex, Fbo;
    // Each camera can be filtered once. Restored pages may already include UI.
    internal bool SceneAaPending;
    private uint _depth;
    private long _depthScene = -1;
    public bool Dirty;
    public bool MenuModelFrame;
    // Full clears and CPU uploads contain only logical-resolution pixels.
    internal bool BitmapOnly;
    public long Stamp;
    public long LastDrawFrame;
    public long LastMarginFrame = -1;

    public int Wide1x => W + Margin * 2;
    public int TexW => Wide1x * GlVram.Scale;
    public int TexH => H * GlVram.Scale;

    public bool Contains(int cx0, int cy0, int cx1, int cy1)
    {
        return cx0 >= X && cx1 <= X + W - 1 && cy0 >= Y && cy1 <= Y + H - 1;
    }

    public bool Covers(int cx0, int cy0, int cx1, int cy1)
    {
        return cx0 <= X && cx1 >= X + W - 1 && cy0 <= Y && cy1 >= Y + H - 1;
    }

    public bool Intersects(int rx, int ry, int rw, int rh)
    {
        return rx < X + W && X < rx + rw && ry < Y + H && Y < ry + rh;
    }

    public unsafe void Create(GL gl)
    {
        Tex = gl.GenTexture();
        gl.BindTexture(TextureTarget.Texture2D, Tex);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Nearest);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Nearest);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        gl.TexImage2D(TextureTarget.Texture2D, 0, InternalFormat.Rgba8, (uint)TexW, (uint)TexH, 0,
            PixelFormat.Rgba, PixelType.UnsignedByte, null);

        Fbo = gl.GenFramebuffer();
        gl.BindFramebuffer(FramebufferTarget.Framebuffer, Fbo);
        gl.FramebufferTexture2D(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0,
            TextureTarget.Texture2D, Tex, 0);
        gl.ClearColor(0f, 0f, 0f, 0f);
        gl.Disable(EnableCap.ScissorTest);
        gl.Clear(ClearBufferMask.ColorBufferBit);
    }

    public void PrepareDepth(GL gl, long scene, bool beginView = false)
    {
        if (_depth == 0)
        {
            _depth = gl.GenRenderbuffer();
            gl.BindRenderbuffer(RenderbufferTarget.Renderbuffer, _depth);
            gl.RenderbufferStorage(RenderbufferTarget.Renderbuffer, InternalFormat.Depth24Stencil8, (uint)TexW, (uint)TexH);
            gl.FramebufferRenderbuffer(FramebufferTarget.Framebuffer, FramebufferAttachment.DepthStencilAttachment,
                RenderbufferTarget.Renderbuffer, _depth);
            _depthScene = -1;
        }
        // An indexed world owns its view, including the depth and stencil
        // used by cars and decals that follow it. Replaying another view in
        // the same graph must not inherit the previous camera's occluders.
        if (_depthScene == scene && !beginView) return;
        SceneAaPending = true;
        if (!beginView) gl.Disable(EnableCap.ScissorTest);
        gl.DepthMask(true);
        gl.ClearDepth(1.0);
        gl.StencilMask(0xff);
        gl.ClearStencil(0);
        gl.Clear(ClearBufferMask.DepthBufferBit | ClearBufferMask.StencilBufferBit);
        _depthScene = scene;
    }
    
    public void InvalidateDepth() => _depthScene = -1;
    
    public void Destroy(GL gl)
    {
        if (_depth != 0) gl.DeleteRenderbuffer(_depth);
        _depth = 0;
        _depthScene = -1;
        if (Fbo != 0) gl.DeleteFramebuffer(Fbo);
        if (Tex != 0) gl.DeleteTexture(Tex);
        Fbo = Tex = 0;
    }
}
