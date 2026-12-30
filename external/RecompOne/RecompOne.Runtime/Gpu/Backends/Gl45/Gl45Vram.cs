using Silk.NET.OpenGL;

namespace RecompOne.Runtime.Hle;

public sealed class Gl45Vram : IGlVram, IVisibilityTransfer
{
    private readonly GL _gl;
    private uint _tex, _fbo;
    private uint _stageTex, _stageFbo;
    private uint _scratchTex;
    private uint _probeBuffer, _probeProgram;
    private nint _probeFence;
    private nint _probeAddress;
    private readonly ushort[]? _reference = Environment.GetEnvironmentVariable("NFS4_VERIFY_VISIBILITY") == "1"
        ? new ushort[25] : null;
    private int _verified;
    private int _wrapped;

    public uint Texture => _tex;
    public uint Fbo => _fbo;

    public Gl45Vram(GL gl)
    {
        _gl = gl;
    }

    public void Init()
    {
        _tex = CreateTex(GlVram.Width, GlVram.Height);
        _fbo = CreateFbo(_tex);
        _stageTex = CreateTex(VramShadow.Width, VramShadow.Height);
        _stageFbo = CreateFbo(_stageTex);
        _probeProgram = CreateProbeProgram();
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
    }

    private uint CreateTex(int w, int h)
    {
        var t = _gl.GenTexture();
        _gl.BindTexture(TextureTarget.Texture2D, t);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Nearest);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Nearest);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
        _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        _gl.TexImage2D<ushort>(TextureTarget.Texture2D, 0, InternalFormat.Rgb5A1, (uint)w, (uint)h, 0,
            PixelFormat.Rgba, PixelType.UnsignedShort1555Rev, new ushort[w * h].AsSpan());
        return t;
    }

    private uint CreateFbo(uint tex)
    {
        var f = _gl.GenFramebuffer();
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, f);
        _gl.FramebufferTexture2D(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0,
            TextureTarget.Texture2D, tex, 0);
        return f;
    }

    public void BindDraw()
    {
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
        _gl.Viewport(0, 0, (uint)GlVram.Width, (uint)GlVram.Height);
    }

    public uint BeginDestRead(uint targetTex, int targetW, int targetH, int x, int y, int w, int h)
    {
        _gl.TextureBarrier();
        return targetTex;
    }

    public void SampleBarrier()
    {
        _gl.TextureBarrier();
    }

    public void WriteRect(int x, int y, int w, int h, ReadOnlySpan<ushort> px)
    {
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        _gl.BindTexture(TextureTarget.Texture2D, _stageTex);
        _gl.PixelStore(PixelStoreParameter.UnpackAlignment, 2);
        _gl.TexSubImage2D(TextureTarget.Texture2D, 0, x, y, (uint)w, (uint)h,
            PixelFormat.Rgba, PixelType.UnsignedShort1555Rev, px);

        _gl.Disable(EnableCap.ScissorTest);
        _gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer, _stageFbo);
        _gl.BindFramebuffer(FramebufferTarget.DrawFramebuffer, _fbo);
        _gl.BlitFramebuffer(x, y, x + w, y + h,
            x * GlVram.Scale, y * GlVram.Scale, (x + w) * GlVram.Scale, (y + h) * GlVram.Scale,
            ClearBufferMask.ColorBufferBit, BlitFramebufferFilter.Nearest);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
    }

    public void Fill(int x, int y, int w, int h, ushort color15)
    {
        float r = (color15 & 0x1F) / 31f, g = ((color15 >> 5) & 0x1F) / 31f, b = ((color15 >> 10) & 0x1F) / 31f;
        var a = (color15 & 0x8000) != 0 ? 1f : 0f;
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
        _gl.Enable(EnableCap.ScissorTest);
        _gl.Scissor(x * GlVram.Scale, y * GlVram.Scale, (uint)Math.Max(0, w * GlVram.Scale),
            (uint)Math.Max(0, h * GlVram.Scale));
        _gl.ClearColor(r, g, b, a);
        _gl.Clear(ClearBufferMask.ColorBufferBit);
        _gl.Disable(EnableCap.ScissorTest);
    }

    public void CopyRect(int sx, int sy, int dx, int dy, int w, int h)
    {
        int sw = w * GlVram.Scale, sh = h * GlVram.Scale;
        var overlap = sx < dx + w && dx < sx + w && sy < dy + h && dy < sy + h;
        if (!overlap)
        {
            _gl.CopyImageSubData(_tex, CopyImageSubDataTarget.Texture2D, 0, sx * GlVram.Scale, sy * GlVram.Scale, 0,
                _tex, CopyImageSubDataTarget.Texture2D, 0, dx * GlVram.Scale, dy * GlVram.Scale, 0, (uint)sw, (uint)sh,
                1);
            return;
        }

        EnsureScratch();
        _gl.CopyImageSubData(_tex, CopyImageSubDataTarget.Texture2D, 0, sx * GlVram.Scale, sy * GlVram.Scale, 0,
            _scratchTex, CopyImageSubDataTarget.Texture2D, 0, 0, 0, 0, (uint)sw, (uint)sh, 1);
        _gl.CopyImageSubData(_scratchTex, CopyImageSubDataTarget.Texture2D, 0, 0, 0, 0,
            _tex, CopyImageSubDataTarget.Texture2D, 0, dx * GlVram.Scale, dy * GlVram.Scale, 0, (uint)sw, (uint)sh, 1);
    }

    public void ReadRect(int x, int y, int w, int h, Span<ushort> dst)
    {
        Stage(x, y, w, h);
        _gl.ReadPixels(x, y, (uint)w, (uint)h, PixelFormat.Rgba, PixelType.UnsignedShort1555Rev, dst);
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
    }

    // Preserve the exact samples and RGB5_A1 packing for both readback paths.
    private void Stage(int x, int y, int w, int h)
    {
        _gl.Disable(EnableCap.ScissorTest);
        _gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer, _fbo);
        _gl.BindFramebuffer(FramebufferTarget.DrawFramebuffer, _stageFbo);
        _gl.BlitFramebuffer(x * GlVram.Scale, y * GlVram.Scale, (x + w) * GlVram.Scale, (y + h) * GlVram.Scale,
            x, y, x + w, y + h, ClearBufferMask.ColorBufferBit, BlitFramebufferFilter.Nearest);

        _gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer, _stageFbo);
        _gl.PixelStore(PixelStoreParameter.PackAlignment, 2);
    }

    // Some drivers synchronously finish the entire queue even for a 5x5
    // ReadPixels into a pack buffer when a 1555 format conversion is needed.
    // Read the already quantized staging texture with the same channel order.
    private uint CreateProbeProgram()
    {
        uint shader = _gl.CreateShader(ShaderType.ComputeShader);
        _gl.ShaderSource(shader, """
            #version 450 core
            layout(local_size_x=5, local_size_y=5) in;
            layout(location=0) uniform ivec2 origin;
            layout(binding=14) uniform sampler2D image5;
            layout(std430, binding=0) writeonly buffer Samples { uint pixels[25]; };
            void main() {
                vec4 rgba = texelFetch(image5, origin + ivec2(gl_LocalInvocationID.xy), 0);
                uvec4 c = uvec4(round(rgba * vec4(31,31,31,1)));
                pixels[gl_LocalInvocationIndex] = c.r | (c.g<<5) | (c.b<<10) | (c.a<<15);
            }
            """);
        _gl.CompileShader(shader);
        uint program = _gl.CreateProgram();
        _gl.AttachShader(program, shader);
        _gl.LinkProgram(program);
        _gl.DeleteShader(shader);
        _gl.GetProgram(program, ProgramPropertyARB.LinkStatus, out int linked);
        if (linked != 0) return program;
        Console.Error.WriteLine($"[GL] Fallback to synchronous scene samples: {_gl.GetProgramInfoLog(program)}");
        _gl.DeleteProgram(program);
        return 0;
    }

    bool IVisibilityTransfer.SupportsVisibility => _probeProgram != 0;

    // SceneProbe serializes requests. The game owns its result only after
    // the fence signals, even if another scene has started rendering.
    unsafe void IVisibilityTransfer.SubmitVisibility(int x, int y)
    {
        if (x + 5 <= VramShadow.Width && y + 5 <= VramShadow.Height)
            Stage(x, y, 5, 5);
        else
        {
            // The game subtracts two pixels from the flare centre. At the
            // edge of VRAM the same modulo addressing as CommitReadback
            // applies to each pixel. Gather into one contiguous 5x5 tile.
            _gl.Disable(EnableCap.ScissorTest);
            _gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer, _fbo);
            _gl.BindFramebuffer(FramebufferTarget.DrawFramebuffer, _stageFbo);
            int scale = GlVram.Scale;
            for (int j = 0, h; j < 5; j += h)
            {
                int sy = (y + j) & (VramShadow.Height - 1);
                h = Math.Min(5 - j, VramShadow.Height - sy);
                for (int i = 0, w; i < 5; i += w)
                {
                    int sx = (x + i) & (VramShadow.Width - 1);
                    w = Math.Min(5 - i, VramShadow.Width - sx);
                    _gl.BlitFramebuffer(sx * scale, sy * scale, (sx + w) * scale, (sy + h) * scale,
                        i, j, i + w, j + h, ClearBufferMask.ColorBufferBit, BlitFramebufferFilter.Nearest);
                }
            }
            if (GpuHle.TraceResolvedMaterials && ++_wrapped <= 3)
                Console.WriteLine($"[GL] Wrapped visibility sample at {x},{y}");
            _gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer, _stageFbo);
            _gl.PixelStore(PixelStoreParameter.PackAlignment, 2);
            x = y = 0;
        }
        if (_reference != null)
            _gl.ReadPixels(x, y, 5, 5, PixelFormat.Rgba, PixelType.UnsignedShort1555Rev, _reference.AsSpan());
        _gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        const BufferTargetARB target = BufferTargetARB.ShaderStorageBuffer;
        if (_probeBuffer == 0)
        {
            _probeBuffer = _gl.GenBuffer();
            _gl.BindBuffer(target, _probeBuffer);
            const BufferStorageMask storage = BufferStorageMask.MapReadBit | BufferStorageMask.MapPersistentBit |
                BufferStorageMask.MapCoherentBit;
            _gl.BufferStorage((GLEnum)target, 25 * sizeof(uint), null, (uint)storage);
            _probeAddress = (nint)_gl.MapBufferRange(target, 0, 25 * sizeof(uint), (MapBufferAccessMask)storage);
        }
        _gl.BindBufferBase(target, 0, _probeBuffer);
        _gl.BindTextureUnit(14, _stageTex);
        _gl.UseProgram(_probeProgram);
        _gl.Uniform2(0, x, y);
        _gl.DispatchCompute(1, 1, 1);
        _gl.MemoryBarrier(MemoryBarrierMask.BufferUpdateBarrierBit | MemoryBarrierMask.ClientMappedBufferBarrierBit);
        _gl.UseProgram(0);
        _gl.BindTextureUnit(14, 0);
        _gl.BindBufferBase(target, 0, 0);
        _probeFence = _gl.FenceSync(SyncCondition.SyncGpuCommandsComplete, 0u);
        _gl.Flush();
    }

    unsafe bool IVisibilityTransfer.CollectVisibility(Span<ushort> pixels, bool wait)
    {
        bool mapped = _probeAddress != 0 && _probeFence != 0;
        if (_probeFence != 0)
        {
            var status = _gl.ClientWaitSync(_probeFence, 0u, wait ? ulong.MaxValue : 0);
            if (!wait && status == GLEnum.TimeoutExpired) return false;
            mapped &= status == GLEnum.AlreadySignaled || status == GLEnum.ConditionSatisfied;
            _gl.DeleteSync(_probeFence);
            _probeFence = 0;
        }
        uint* result = stackalloc uint[25];
        if (mapped) result = (uint*)_probeAddress;
        else _gl.GetNamedBufferSubData(_probeBuffer, 0, 25 * sizeof(uint), result);
        for (int i = 0; i < 25; i++) pixels[i] = (ushort)result[i];
        if (_reference != null)
        {
            if (!pixels[..25].SequenceEqual(_reference)) throw new InvalidOperationException("Visibility readback mismatch");
            if (++_verified % 120 == 0) Console.WriteLine($"[GL] Verified {_verified} visibility samples");
        }
        return true;
    }

    private void EnsureScratch()
    {
        if (_scratchTex != 0) return;
        _scratchTex = CreateTex(GlVram.Width, GlVram.Height);
    }

    public void Dispose()
    {
        if (_probeFence != 0) _gl.DeleteSync(_probeFence);
        if (_probeAddress != 0) _gl.UnmapNamedBuffer(_probeBuffer);
        if (_probeBuffer != 0) _gl.DeleteBuffer(_probeBuffer);
        if (_probeProgram != 0) _gl.DeleteProgram(_probeProgram);
        if (_fbo != 0) _gl.DeleteFramebuffer(_fbo);
        if (_stageFbo != 0) _gl.DeleteFramebuffer(_stageFbo);
        if (_tex != 0) _gl.DeleteTexture(_tex);
        if (_stageTex != 0) _gl.DeleteTexture(_stageTex);
        if (_scratchTex != 0) _gl.DeleteTexture(_scratchTex);
    }
}
