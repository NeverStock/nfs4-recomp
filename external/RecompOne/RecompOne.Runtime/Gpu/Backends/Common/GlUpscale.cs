using System.Diagnostics;
using System.Numerics;
using System.Runtime.InteropServices;
using Silk.NET.OpenGL;
using Options = RecompOne.Runtime.Host.HostWindow.GraphicsOptions;

namespace RecompOne.Runtime.Hle;

// Owned by one GL context. No CPU readback or changes to simulation time,
// game camera coordinates, render scale, videos or frontend rendering.
internal sealed unsafe class GlUpscale : IDisposable
{
    private const TextureTarget Tex = TextureTarget.Texture2D;
    private const FramebufferTarget Fb = FramebufferTarget.Framebuffer;
    private const string Bridge = "nfs4-upscale";
    [DllImport(Bridge, CallingConvention = CallingConvention.Cdecl)]
    private static extern int nfs4_upscale_init();
    [DllImport(Bridge, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint nfs4_upscale_probe();
    [DllImport(Bridge, CallingConvention = CallingConvention.Cdecl)]
    private static extern int nfs4_upscale_begin(int mode, uint w, uint h, uint ow, uint oh, uint* names);
    [DllImport(Bridge, CallingConvention = CallingConvention.Cdecl)]
    private static extern int nfs4_upscale_end(float jitterX, float jitterY, float ms, float fovY, int reset);
    [DllImport(Bridge, CallingConvention = CallingConvention.Cdecl)]
    private static extern void nfs4_upscale_release();
    [DllImport(Bridge, CallingConvention = CallingConvention.Cdecl)]
    private static extern void nfs4_upscale_shutdown();
    private readonly bool probed;
    private Task<uint>? pending;

    private readonly GL gl;
    private readonly uint vao, present, easu, rcas, prepare, temporal, composite;
    private readonly bool trace = Environment.GetEnvironmentVariable("NFS4_UPSCALE_TRACE") == "1";
    private readonly List<uint> textures = new(), targets = new();
    private uint fbo, output, intermediate, depth, stencil, depthFbo, inputsFbo, cars;
    private uint color, z, motion, history, next;
    private uint world, hud, hudFbo;
    private int worldW, worldH;
    private bool captured, vendor, valid, bypass;
    private int mode, iw, ih, ow, oh, sequence, frames, resets, matches, overlays;
    private long time;
    private GlDisplayRt? target;
    private Vector2 jitter, priorOrigin;
    private bool beforeScene;
    private readonly record struct View(SceneCamera Camera, Vector4 Projection, uint Id, bool Reverse);
    private View view, prior;
    private struct Box { public uint Owner; public Vector2 Min, Max; }
    private Box[] current = new Box[256], old = new Box[256];

    public GlUpscale(GL gl, uint vao, uint present)
    {
        this.gl = gl;
        this.vao = vao;
        this.present = present;
        uint Shader(string code, string name) => GlShaders.BuildFullscreen(gl, GlShaders.FullscreenVs, code, name);
        easu = Shader(GlFsr1.Easu, "FSR 1 EASU");
        rcas = Shader(GlFsr1.Rcas, "FSR 1 RCAS");
        int mask = easu != 0 && rcas != 0 ? 2 : 0;
        if (10 * gl.GetInteger(GLEnum.MajorVersion) + gl.GetInteger(GLEnum.MinorVersion) >= 43)
        {
            prepare = Shader(GlUpscaleShaders.Prepare, "Upscaler inputs");
            temporal = Shader(GlUpscaleShaders.Temporal, "Temporal");
            composite = Shader(GlUpscaleShaders.Composite, "Upscaler HUD");
            if (prepare != 0 && composite != 0)
            {
                if (temporal != 0) mask |= 4;
                try
                {
                    // Streamline verifies DLL signatures on first use.
                    // Overlap this with startup instead of blocking input.
                    if (nfs4_upscale_init() != 0)
                    {
                        probed = true;
                        pending = Task.Run(nfs4_upscale_probe);
                    }
                }
                catch (Exception e) when (e is DllNotFoundException or BadImageFormatException or EntryPointNotFoundException)
                {
                    Console.WriteLine($"[Upscale] Optional bridge unavailable: {e.Message}");
                }
            }
        }
        Options.RaceUpscalerMask = mask;
        if (pending == null) Console.WriteLine($"[Upscale] supported mask=0x{mask:X}");
    }

    internal void Poll()
    {
        if (pending is not { IsCompleted: true }) return;
        if (pending.IsCompletedSuccessfully) Options.RaceUpscalerMask |= (int)pending.Result & 0x78;
        else Console.WriteLine($"[Upscale] Vendor probe failed: {pending.Exception}");
        pending = null;
        Console.WriteLine($"[Upscale] supported mask=0x{Options.RaceUpscalerMask:X}");
    }

    private static float Halton(int index, int radix)
    {
        float value = -.5f;
        for (float step = 1f / radix; index > 0; index /= radix, step /= radix)
            value += step * (index % radix);
        return value;
    }

    // A pose starts with sky, horizon and some lights, before the
    // indexed track. All of those draws need the same projection phase.
    internal void Prime(IndexedScene? scene)
    {
        beforeScene = valid && scene is { ClipToView: false, Camera.Generation: not 0 } &&
            Display.RaceActive && Options.RaceUpscaler >= 2;
        if (beforeScene) jitter = Phase();
    }

    private Vector2 Phase()
    {
        int phase = 1 + sequence % 32;
        return new(Halton(phase,2), Halton(phase,3));
    }

    internal Vector2 Begin(IndexedScene scene, GlDisplayRt rt)
    {
        beforeScene = false;
        var camera = scene.Camera;
        int requested = Options.RaceUpscaler;
        // Spatial FSR can use the page after the final split-screen view.
        // Two cameras must never share a temporal projection or history.
        if (!Display.RaceActive || requested == 0 || camera.Generation == 0 || (scene.ClipToView && requested >= 2))
        {
            if (target == rt) target = null;
            return default;
        }
        target = rt;
        captured = false;
        Array.Clear(current);
        float x = 320f / rt.Wide1x, y = -240f / rt.H;
        var projection = new Vector4(camera.Lens.X * x, camera.Lens.Y * y,
            camera.Lens.Z * x + (2f * (scene.OffsetX - rt.X + rt.Margin) + 320f) / rt.Wide1x - 1f,
            camera.Lens.W * y + (2f * (scene.OffsetY - rt.Y) + 240f) / rt.H - 1f);
        if (scene.Weight < 1f) camera = camera with { Axes = camera.Axes * scene.Delta };
        view = new(camera, projection, scene.ViewId, scene.ReverseWinding);
        return jitter = valid && requested >= 2 ? Phase() : default;
    }

    internal Vector2 Raster(GlDisplayRt rt) => beforeScene || (target == rt && !captured) ? jitter : default;

    // Pause restores a game page by blit, then draws a new UI without
    // submitting a camera. The old scene and HUD no longer describe it.
    internal void InvalidatePage(GlDisplayRt rt, bool full)
    {
        if (target != rt || (!full && !captured)) return;
        captured = false;
        target = null;
    }

    internal void BeforeHud(GlDisplayRt rt)
    {
        if (target != rt || captured || bypass) return;
        gl.ActiveTexture(TextureUnit.Texture0);
        if (world == 0 || worldW != rt.TexW || worldH != rt.TexH)
        {
            ReleaseHud();
            worldW = rt.TexW;
            worldH = rt.TexH;
            // FSR 1 also needs this pass on GL 3.3. Signed channels retain
            // subtractive contributions until the scene is added back.
            world = gl.GenTexture();
            gl.BindTexture(Tex, world);
            gl.TexImage2D(Tex,0,InternalFormat.Rgba8,(uint)worldW,(uint)worldH,0,PixelFormat.Rgba,PixelType.UnsignedByte,null);
            Sampling(true);
            hud = gl.GenTexture();
            gl.BindTexture(Tex, hud);
            gl.TexImage2D(Tex,0,InternalFormat.Rgba16f,(uint)worldW,(uint)worldH,0,PixelFormat.Rgba,PixelType.Float,null);
            Sampling(true);
            hudFbo = gl.GenFramebuffer();
            gl.BindFramebuffer(Fb, hudFbo);
            Attach(hud);
            bool complete = Complete();
            gl.BindFramebuffer(Fb, rt.Fbo);
            if (!complete)
            {
                ReleaseHud();
                target = null;
                return;
            }
        }
        gl.BindTexture(Tex, world);
        gl.CopyTexSubImage2D(Tex,0,0,0,0,0,(uint)worldW,(uint)worldH);
        gl.BindFramebuffer(Fb, hudFbo);
        gl.Disable(EnableCap.ScissorTest);
        gl.ClearColor(0f,0f,0f,1f);
        gl.Clear(ClearBufferMask.ColorBufferBit);
        gl.BindFramebuffer(Fb, rt.Fbo);
        captured = true;
    }

    // The original draw still updates the game page for VRAM reads and
    // fallback presentation. Replay with the same coverage, clip and RGB
    // equation. Alpha accumulates the fraction of the scene still visible.
    internal void DrawHud(GlDisplayRt rt, int first, uint count)
    {
        if (!captured || target != rt) return;
        gl.BindFramebuffer(Fb, hudFbo);
        gl.BlendFuncSeparate(BlendingFactor.Src1Color, BlendingFactor.Src1Alpha, BlendingFactor.Zero, BlendingFactor.Src1Alpha);
        gl.DrawArrays(PrimitiveType.Triangles, first, count);
        gl.BlendFuncSeparate(BlendingFactor.Src1Color, BlendingFactor.Src1Alpha, BlendingFactor.One, BlendingFactor.Zero);
        gl.BindFramebuffer(Fb, rt.Fbo);
    }

    private void ReleaseHud()
    {
        if (hudFbo != 0) gl.DeleteFramebuffer(hudFbo);
        if (hud != 0) gl.DeleteTexture(hud);
        if (world != 0) gl.DeleteTexture(world);
        world = hud = hudFbo = 0;
        captured = false;
    }

    internal void Car(GlDisplayRt rt, int id, uint owner, float left, float top, float right, float bottom)
    {
        if (target != rt || captured) return;
        ref Box box = ref current[id];
        var min = new Vector2(left, top);
        var max = new Vector2(right, bottom);
        box.Min = box.Owner == 0 ? min : Vector2.Min(min,box.Min);
        box.Max = box.Owner == 0 ? max : Vector2.Max(max,box.Max);
        box.Owner = owner;
    }

    // Stencil IDs are assigned in draw order and can change every frame.
    // Match stable vehicle handles instead. The previous screen rectangle
    // accounts for moving objects independently of camera reprojection.
    private void UploadCars(Vector2 origin, bool reset)
    {
        Vector4* data = stackalloc Vector4[256];
        for (int i = 0; i < 256; i++)
        {
            data[i] = default;
            ref var a = ref current[i];
            if (a.Owner == 0 || reset) continue;
            foreach (ref var b in old.AsSpan())
            {
                if (b.Owner != a.Owner) continue;
                var ratio = Vector2.Clamp((b.Max-b.Min) / Vector2.Max(a.Max-a.Min,Vector2.One),new(.8f),new(1.25f));
                // Display pages alternate. Each bound is relative to its
                // own page, including when the same pose is replayed.
                var delta = .5f * GlVram.Scale * (b.Min+b.Max - (a.Min+a.Max)*ratio) + priorOrigin - origin*ratio;
                data[i] = new(ratio.X, ratio.Y, delta.X, delta.Y);
                matches++;
                break;
            }
        }
        gl.BindTexture(Tex, cars);
        gl.TexSubImage2D(Tex,0,0,0,256,1,PixelFormat.Rgba,PixelType.Float,data);
    }

    private void Sampling(bool linear)
    {
        int filter = (int)(linear ? GLEnum.Linear : GLEnum.Nearest);
        gl.TexParameter(Tex,TextureParameterName.TextureMinFilter,filter);
        gl.TexParameter(Tex,TextureParameterName.TextureMagFilter,filter);
        gl.TexParameter(Tex,TextureParameterName.TextureWrapS,(int)GLEnum.ClampToEdge);
        gl.TexParameter(Tex,TextureParameterName.TextureWrapT,(int)GLEnum.ClampToEdge);
    }

    private uint Image(int w, int h, GLEnum format, bool linear = false)
    {
        uint id = gl.GenTexture();
        textures.Add(id);
        gl.BindTexture(Tex,id);
        // FSR 1 also runs on GL 3.3, before immutable storage.
        if (mode == 1)
            gl.TexImage2D(Tex,0,InternalFormat.Rgba8,(uint)w,(uint)h,0,PixelFormat.Rgba,PixelType.UnsignedByte,null);
        else gl.TexStorage2D(Tex,1,format,(uint)w,(uint)h);
        Sampling(linear);
        return id;
    }

    private uint Target()
    {
        uint id = gl.GenFramebuffer();
        targets.Add(id);
        gl.BindFramebuffer(Fb,id);
        return id;
    }

    private void Attach(uint tex, int index = 0) =>
        gl.FramebufferTexture2D(Fb,FramebufferAttachment.ColorAttachment0 + index,Tex,tex,0);

    private bool Complete() => gl.CheckFramebufferStatus(Fb) == GLEnum.FramebufferComplete;

    private bool Allocate()
    {
        gl.ActiveTexture(TextureUnit.Texture0);
        fbo = Target();
        output = Image(ow,oh,GLEnum.Rgba8,true);
        Attach(output);
        if (!Complete()) return false;
        if (mode == 1)
        {
            intermediate = Image(ow,oh,GLEnum.Rgba8,true);
            return true;
        }

        depthFbo = Target();
        depth = Image(iw,ih,GLEnum.Depth24Stencil8);
        gl.FramebufferTexture2D(Fb,FramebufferAttachment.DepthStencilAttachment,Tex,depth,0);
        gl.ReadBuffer(ReadBufferMode.None);
        gl.DrawBuffer(DrawBufferMode.None);
        if (!Complete()) return false;
        stencil = gl.GenTexture();
        textures.Add(stencil);
        gl.TextureView(stencil,Tex,depth,GLEnum.Depth24Stencil8,0,1,0,1);
        gl.BindTexture(Tex,stencil);
        gl.TexParameter(Tex,(TextureParameterName)0x90EA,(int)GLEnum.StencilIndex);
        Sampling(false);
        cars = Image(256,1,GLEnum.Rgba32f);
        inputsFbo = Target();
        if (mode == 2)
        {
            color = Image(iw,ih,GLEnum.Rgba16f,true);
            z = Image(iw,ih,GLEnum.R32f);
            motion = Image(iw,ih,GLEnum.RG16f);
            history = Image(ow,oh,GLEnum.Rgba16f,true);
            next = Image(ow,oh,GLEnum.Rgba16f,true);
        }
        else vendor = true;
        return true;
    }

    private void Bind(uint program, string name, int unit, uint tex)
    {
        gl.ActiveTexture(TextureUnit.Texture0 + unit);
        gl.BindTexture(Tex,tex);
        gl.Uniform1(gl.GetUniformLocation(program,name),unit);
    }

    private void Start(uint program, uint tex)
    {
        gl.BindFramebuffer(Fb,fbo);
        Attach(tex);
        gl.Viewport(0,0,(uint)ow,(uint)oh);
        gl.UseProgram(program);
    }

    private void Draw() => gl.DrawArrays(PrimitiveType.TriangleStrip,0,4);

    private void BindHud(uint program, GlDisplayRt src, int x, int y)
    {
        Bind(program,"uOverlay",1,captured ? hud : src.Tex);
        gl.Uniform4(gl.GetUniformLocation(program,"uHudRect"),
            (x-src.X)*GlVram.Scale/(float)src.TexW, (y-src.Y)*GlVram.Scale/(float)src.TexH,
            captured ? iw/(float)src.TexW : 0f, ih/(float)src.TexH);
        if (captured) overlays++;
    }

    private void Spatial(GlDisplayRt src, int x, int y, int aa, uint input)
    {
        Start(present,input);
        gl.Viewport(0,0,(uint)iw,(uint)ih);
        Bind(present,"uVram",0,captured ? world : src.Tex);
        if (!captured && aa != 0) Sampling(true);
        gl.Uniform1(gl.GetUniformLocation(present,"uRaceAA"),aa);
        gl.Uniform2(gl.GetUniformLocation(present,"uPixel"),1f/src.TexW,1f/src.TexH);
        gl.Uniform2(gl.GetUniformLocation(present,"uOrigin"),(x-src.X)*(float)GlVram.Scale,(y-src.Y)*GlVram.Scale);
        gl.Uniform2(gl.GetUniformLocation(present,"uSize"),(float)iw,ih);
        gl.Uniform2(gl.GetUniformLocation(present,"uTexSize"),(float)src.TexW,src.TexH);
        Draw();
        if (!captured && aa != 0) Sampling(false);
        Start(easu,intermediate);
        Bind(easu,"uInput",0,input);
        gl.Uniform2(gl.GetUniformLocation(easu,"uOutputSize"),(float)ow,oh);
        Draw();
        Start(rcas,output);
        Bind(rcas,"uInput",0,intermediate);
        BindHud(rcas,src,x,y);
        Draw();
    }

    private bool Temporal(GlDisplayRt src, int x, int y, int aa)
    {
        long now = Stopwatch.GetTimestamp();
        float ms = (float)Stopwatch.GetElapsedTime(time, now).TotalMilliseconds;
        time = now;
        var camera = view.Camera;
        var last = prior.Camera;
        var inverse = Matrix4x4.Identity;
        bool reset = !valid || ms > 100 || prior.Id != view.Id || prior.Reverse != view.Reverse ||
            !camera.CanBlend(last) || !Matrix4x4.Invert(camera.Axes, out inverse);
        Matrix4x4 toOld = Matrix4x4.Identity;
        if (!reset)
        {
            Vector3 shift = new(((long)camera.X-last.X)/1024f, ((long)camera.Y-last.Y)/1024f, ((long)camera.Z-last.Z)/1024f);
            toOld = inverse * Matrix4x4.CreateTranslation(shift) * last.Axes;
        }
        else { resets++; ms = 16.667f; }
        var projection = view.Projection;
        var previous = reset ? projection : prior.Projection;
        int sx = (x-src.X)*GlVram.Scale, sy = (y-src.Y)*GlVram.Scale;
        gl.BindFramebuffer(FramebufferTarget.ReadFramebuffer,src.Fbo);
        gl.BindFramebuffer(FramebufferTarget.DrawFramebuffer,depthFbo);
        gl.BlitFramebuffer(sx,sy,sx+iw,sy+ih,0,0,iw,ih,
            ClearBufferMask.DepthBufferBit | ClearBufferMask.StencilBufferBit, BlitFramebufferFilter.Nearest);
        gl.BindFramebuffer(Fb,inputsFbo);
        gl.ActiveTexture(TextureUnit.Texture0);
        Vector2 origin = new Vector2(src.Margin-x,-y)*GlVram.Scale;
        UploadCars(origin,reset);
        if (vendor)
        {
            uint* ids = stackalloc uint[4];
            if (nfs4_upscale_begin(mode,(uint)iw,(uint)ih,(uint)ow,(uint)oh,ids) == 0) return false;
            color = ids[0]; z = ids[1]; motion = ids[2]; history = ids[3];
        }
        if (frames == 0)
        {
            Attach(color); Attach(z,1); Attach(motion,2);
            gl.DrawBuffers((ReadOnlySpan<DrawBufferMode>)[DrawBufferMode.ColorAttachment0,DrawBufferMode.ColorAttachment1,
                DrawBufferMode.ColorAttachment2]);
            if (!Complete()) return false;
        }
        gl.Viewport(0,0,(uint)iw,(uint)ih);
        gl.UseProgram(prepare);
        Bind(prepare,"uDepth",1,depth);
        Bind(prepare,"uOwner",2,stencil);
        Bind(prepare,"uCars",3,cars);
        Bind(prepare,"uWorld",0,captured ? world : src.Tex);
        if (!captured && aa != 0) Sampling(true);
        gl.Uniform1(gl.GetUniformLocation(prepare,"uRaceAA"),aa);
        gl.Uniform2(gl.GetUniformLocation(prepare,"uPixel"),1f/src.TexW,1f/src.TexH);
        gl.Uniform2(gl.GetUniformLocation(prepare,"uOrigin"),(float)sx,sy);
        gl.Uniform2(gl.GetUniformLocation(prepare,"uJitter"),jitter.X,jitter.Y);
        gl.UniformMatrix4(gl.GetUniformLocation(prepare,"uPrevious"),1,false,&toOld.M11);
        gl.Uniform4(gl.GetUniformLocation(prepare,"uProjection"),projection);
        gl.Uniform4(gl.GetUniformLocation(prepare,"uOldProjection"),previous);
        Draw();
        if (!captured && aa != 0) Sampling(false);
        gl.BindFramebuffer(Fb,fbo);
        if (vendor)
        {
            float fov = 2*MathF.Atan(1f/Math.Abs(projection.Y));
            if (nfs4_upscale_end(-jitter.X,-jitter.Y,ms,fov,reset ? 1 : 0) == 0) return false;
        }
        else
        {
            Start(temporal,next);
            Bind(temporal,"uInput",0,color);
            Bind(temporal,"uDepth",1,z);
            Bind(temporal,"uMotion",2,motion);
            Bind(temporal,"uHistory",3,history);
            gl.Uniform2(gl.GetUniformLocation(temporal,"uJitter"),jitter.X,jitter.Y);
            gl.Uniform1(gl.GetUniformLocation(temporal,"uReset"),reset ? 1 : 0);
            Draw();
            (history,next) = (next,history);
        }
        Start(composite,output);
        Bind(composite,"uResult",0,history);
        BindHud(composite,src,x,y);
        Draw();
        (old,current) = (current,old);
        prior = view;
        priorOrigin = origin;
        valid = true;
        sequence++;
        return true;
    }

    internal uint Resolve(int requested, GlDisplayRt src, int x, int y, uint input, ref int w, ref int h,
        float aspect, int width, int height, int aa)
    {
        int destW = Math.Min(width,(int)MathF.Round(height*aspect));
        int destH = Math.Min(height,(int)MathF.Round(width/aspect));
        if (destW < w || destH < h || (destW == w && destH == h))
        {
            Idle();
            bypass = true;
            return 0;
        }
        bypass = false;
        captured &= target == src;
        if (requested >= 2 && (target != src || view.Projection.X == 0 || view.Projection.Y == 0))
        {
            // Repeated presentation, transition or split screen. Never
            // accumulate a different viewport into an existing history.
            valid = false;
            target = null;
            return 0;
        }
        gl.Disable(EnableCap.StencilTest);
        gl.BindVertexArray(vao);
        bool ok = true;
        if (mode != requested || iw != w || ih != h || ow != destW || oh != destH)
        {
            Release();
            (mode,iw,ih,ow,oh) = (requested,w,h,destW,destH);
            ok = Allocate();
        }
        if (ok)
        {
            if (mode == 1) Spatial(src,x,y,aa,input);
            else ok = Temporal(src,x,y,aa);
        }
        target = null;
        captured = false;
        gl.ActiveTexture(TextureUnit.Texture0);
        if (!ok)
        {
            Console.WriteLine($"[Upscale] mode {mode} failed at {iw}x{ih} -> {ow}x{oh}. Using native presentation.");
            Options.RaceUpscalerMask &= ~(1 << mode);
            Idle();
            return 0;
        }
        (w,h) = (ow,oh);
        frames++;
        if (trace && (frames == 1 || frames % 240 == 0)) Report();
        return output;
    }

    private void Report() => Console.WriteLine($"[Upscale] mode={mode} {iw}x{ih}->{ow}x{oh} frames={frames} resets={resets} cars={matches} hud={overlays} GL={gl.GetError()}");

    private void Release()
    {
        if (mode == 0) return;
        if (trace) Report();
        foreach (uint name in targets) gl.DeleteFramebuffer(name);
        foreach (uint name in textures) gl.DeleteTexture(name);
        targets.Clear();
        textures.Clear();
        if (vendor) nfs4_upscale_release();
        vendor = valid = false;
        mode = frames = sequence = resets = matches = overlays = 0;
    }

    internal void Idle()
    {
        bypass = beforeScene = false;
        target = null;
        Release();
        ReleaseHud();
    }

    public void Dispose()
    {
        Idle();
        if (pending != null) ((Task)pending).ConfigureAwait(ConfigureAwaitOptions.SuppressThrowing).GetAwaiter().GetResult();
        if (probed) nfs4_upscale_shutdown();
        Options.RaceUpscalerMask = 0;
        foreach (uint shader in new[] { easu,rcas,prepare,temporal,composite })
            if (shader != 0) gl.DeleteProgram(shader);
    }
}
