using ImGuiNET;
using Silk.NET.Input;
using Silk.NET.Maths;
using Silk.NET.OpenGL;
using Silk.NET.OpenGL.Extensions.ImGui;
using Silk.NET.Windowing;
using RecompOne.Runtime.Config;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host.Window;

namespace RecompOne.Runtime.Host;

public static partial class HostWindow
{
    public static event Action? DrawOverlay;
    public static volatile bool ExitRequested;
    private static IWindow? _window;
    private static GL? _gl;
    private static ImGuiController? _imgui;
    private static bool _headless;
    private static Gpu? _gpu;

    private static uint _displayTex;
    private static Hle.GlCore? _glBackend;

    private static byte[] _rgbDisplay = [];
    private static bool _closed;

    private static float _dpiScale = 1f;

    public static float DpiScale => _dpiScale;

    private static unsafe float QueryDpiScale()
    {
        try
        {
            var glfw = Silk.NET.GLFW.Glfw.GetApi();
            var monitor = glfw.GetPrimaryMonitor();
            if (monitor != null)
            {
                glfw.GetMonitorContentScale(monitor, out var xs, out var ys);
                var s = MathF.Max(xs, ys);
                if (s >= 0.5f && s <= 8f) return s;
            }
        }
        catch (Exception e)
        {
            Console.WriteLine($"[Host] cant read scale: {e.Message}");
        }

        try
        {
            var fb = _window!.FramebufferSize;
            var size = _window.Size;
            if (size.X > 0 && fb.X > 0)
            {
                var s = (float)fb.X / size.X;
                if (s >= 0.5f && s <= 8f) return s;
            }
        }
        catch
        {
        }

        return 1f;
    }

    private static GraphicsAPI[] ApiChain()
    {
        if (OperatingSystem.IsMacOS())
            return
            [
                new GraphicsAPI(ContextAPI.OpenGL, ContextProfile.Core, ContextFlags.ForwardCompatible,
                    new APIVersion(4, 1))
            ];

        var requested = Hle.GpuBackendFactory.Parse(ConfigManager.View.GpuBackend);
        var core45 = new GraphicsAPI(ContextAPI.OpenGL, ContextProfile.Core, ContextFlags.Default,
            new APIVersion(4, 5));
        var core33 = new GraphicsAPI(ContextAPI.OpenGL, ContextProfile.Core, ContextFlags.Default,
            new APIVersion(3, 3));
        var compat21 = new GraphicsAPI(ContextAPI.OpenGL, ContextProfile.Compatability, ContextFlags.Default,
            new APIVersion(2, 1));

        return requested switch
        {
            Hle.GlBackendKind.Gl21 => [compat21],
            Hle.GlBackendKind.Gl33 => [core33, compat21],
            _ => [core45, core33, compat21]
        };
    }

    public static void Initialize(string title)
    {
        ConfigManager.Load();
        Runtime.ApplyDefaults();
        Pgxp.Pgxp.Load();
        Interp.Interp.Load();

        foreach (var api in ApiChain())
            try
            {
                var options = WindowOptions.Default with
                {
                    Size = new Vector2D<int>(1280, 720),
                    Title = title,
                    VSync = ConfigManager.View.VSync,
                    UpdatesPerSecond = 0,
                    FramesPerSecond = 0,
                    WindowState = WindowState.Normal,
                    API = api
                };
                _window = Silk.NET.Windowing.Window.Create(options);
                FrameClock.VSync = ConfigManager.View.VSync;
                Interp.Interp.VSync = ConfigManager.View.VSync;
                Interp.Interp.RefreshRate = QueryRefreshRate();
                Console.WriteLine($"[Host] monitor refresh: {Interp.Interp.RefreshRate} hz");
                _window.FocusChanged += InputManager.SetFocus;
                _window.Load += OnLoad;
                _window.Render += OnRender;
                _window.Closing += OnClosing;
                _window.Initialize();
                Console.WriteLine($"[Host] gl context {api.Version.MajorVersion}.{api.Version.MinorVersion} {api.Profile}");
                return;
            }
            catch (Exception e)
            {
                Console.Error.WriteLine(
                    $"[Host] context {api.Version.MajorVersion}.{api.Version.MinorVersion} unavailable: {e.Message}");
                _window = null;
            }

        Console.Error.WriteLine("[Host] no usable gl context were found");
        _headless = true;
    }

    public static string Title
    {
        get => _window?.Title ?? "";
        set
        {
            if (_window != null) _window.Title = value ?? "";
        }
    }

    public static void SetTitle(string title)
    {
        Title = title;
    }

    private static Silk.NET.Core.RawImage? _pendingIcon;

    public static void SetIcon(byte[] data)
    {
        try
        {
            var rgba = Decode(data, out var w, out var h);
            if (rgba == null)
            {
                Console.Error.WriteLine("[Host] icon format not supported");
                return;
            }

            SetIcon(rgba, w, h);
        }
        catch (Exception e)
        {
            Console.Error.WriteLine($"[Host] failed to set icon: {e.Message}");
        }
    }

    public static void SetIcon(byte[] rgba, int width, int height)
    {
        if (width <= 0 || height <= 0 || rgba.Length < width * height * 4)
        {
            Console.Error.WriteLine("[Host] icon pixel buffer does not match its size");
            return;
        }

        var image = new Silk.NET.Core.RawImage(width, height, rgba);
        _pendingIcon = image;
        Apply(image);
    }

    public static void ClearIcon()
    {
        _pendingIcon = null;
        if (_window == null) return;
        try
        {
            _window.SetWindowIcon(ReadOnlySpan<Silk.NET.Core.RawImage>.Empty);
        }
        catch (Exception e)
        {
            Console.Error.WriteLine($"[Host] failed to clear icon: {e.Message}");
        }
    }

    private static void Apply(Silk.NET.Core.RawImage image)
    {
        if (_window == null) return;
        try
        {
            var icons = new[] { image };
            _window.SetWindowIcon(icons);
        }
        catch (Exception e)
        {
            Console.Error.WriteLine($"[Host] failed to set icon: {e.Message}");
        }
    }

    private static byte[]? Decode(byte[] data, out int width, out int height)
    {
        width = height = 0;
        if (data.Length < 4) return null;

        if (data[0] == 0 && data[1] == 0 && data[2] == 1 && data[3] == 0)
        {
            var best = LargestIcoEntry(data);
            if (best == null) return null;
            data = best;
        }

        var img = StbImageSharp.ImageResult.FromMemory(data, StbImageSharp.ColorComponents.RedGreenBlueAlpha);
        if (img == null) return null;
        width = img.Width;
        height = img.Height;
        return img.Data;
    }

    private static byte[]? LargestIcoEntry(byte[] ico)
    {
        int count = BitConverter.ToUInt16(ico, 4);
        var bestArea = -1;
        byte[]? best = null;

        for (var i = 0; i < count; i++)
        {
            var e = 6 + i * 16;
            if (e + 16 > ico.Length) break;

            var w = ico[e] == 0 ? 256 : ico[e];
            var h = ico[e + 1] == 0 ? 256 : ico[e + 1];
            var size = BitConverter.ToInt32(ico, e + 8);
            var offset = BitConverter.ToInt32(ico, e + 12);
            if (size <= 0 || offset < 0 || offset + size > ico.Length) continue;

            var png = size > 8 && ico[offset] == 0x89 && ico[offset + 1] == 0x50 &&
                      ico[offset + 2] == 0x4E && ico[offset + 3] == 0x47;
            if (!png) continue;

            var area = w * h;
            if (area <= bestArea) continue;
            bestArea = area;
            best = ico.AsSpan(offset, size).ToArray();
        }

        return best;
    }

    public static void Present(Gpu? gpu)
    {
        _gpu = gpu;
        if (_headless || _window == null) return;
        try
        {
            _window.DoEvents();
        }
        catch (Exception e)
        {
            Console.WriteLine(e.Message);
        }

        if (ExitRequested || _window.IsClosing)
        {
            Runtime.Shutdown();
            Environment.Exit(0);
        }

        InputManager.Poll();
        if (InputManager.ConsumeFullscreenToggle())
        {
            ConfigManager.View.Fullscreen = !ConfigManager.View.Fullscreen;
            SetFullscreen(ConfigManager.View.Fullscreen);
            ConfigManager.SaveView(PanelManager.Panels);
        }

        _window.DoRender();
        FrameClock.MarkPresent();
    }

    public static bool Ready => !_headless && _window != null;
    
    public static void PumpEvents()
    {
        if (_headless || _window == null) return;
        bool trace = Hle.GpuHle.TraceResolvedMaterials;
        long start = trace ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
        
        try
        {
            _window.DoEvents();
        }
        catch (Exception e)
        {
            Console.WriteLine(e.Message);
        }
        
        if (ExitRequested || _window.IsClosing)
        {
            Runtime.Shutdown();
            Environment.Exit(0);
        }
        
        long polled = trace ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
        InputManager.Poll();
        if (trace)
        {
            long end = System.Diagnostics.Stopwatch.GetTimestamp();
            if (System.Diagnostics.Stopwatch.GetElapsedTime(start, end).TotalMilliseconds >= 4)
                Console.WriteLine(FormattableString.Invariant(
                    $"[Slow events] window {System.Diagnostics.Stopwatch.GetElapsedTime(start, polled).TotalMilliseconds:F2} input {System.Diagnostics.Stopwatch.GetElapsedTime(polled, end).TotalMilliseconds:F2}"));
        }

        if (InputManager.ConsumeFullscreenToggle())
        {
            ConfigManager.View.Fullscreen = !ConfigManager.View.Fullscreen;
            SetFullscreen(ConfigManager.View.Fullscreen);
            ConfigManager.SaveView(PanelManager.Panels);
        }
    }
    
    private static Interp.InterpBackend? _scheduled;

    internal static void ComposePaced(Gpu? gpu, Interp.InterpBackend backend)
    {
        _scheduled = backend;
        try { Compose(gpu); }
        finally { _scheduled = null; }
    }

    public static void Compose(Gpu? gpu, bool counts = true)
    {
        _gpu = gpu;
        if (_headless || _window == null) return;
        
        try
        {
            _window.DoRender();
        }
        catch (NotImplementedException) //doesnt fucking work
        {
        }
        
        if (counts) FrameClock.MarkPresent();
    }
    
    internal static void Pump()
    {
        if (_headless || _window == null) return;
        try
        {
            _window.DoEvents();
        }
        catch
        {
        }

        if (ExitRequested || _window.IsClosing)
        {
            Runtime.Shutdown();
            Environment.Exit(0);
        }

        _window.DoRender();
    }

    public static void Shutdown()
    {
        if (!_headless && _window != null && !_window.IsClosing)
            _window.Close();
        InputManager.Shutdown();
    }

    public static void SetFullscreen(bool on)
    {
        if (_window == null) return;
        DisplayModes.Toggle(on);
    }

    private static unsafe void SetAutoIconify(bool on)
    {
        try
        {
            var handle = _window?.Native?.Glfw;
            if (handle is not { } h) return;
            Silk.NET.GLFW.Glfw.GetApi().SetWindowAttrib(
                (Silk.NET.GLFW.WindowHandle*)h,
                Silk.NET.GLFW.WindowAttributeSetter.AutoIconify, on);
        }
        catch (Exception e)
        {
            Console.WriteLine($"[Host] auto-iconify unavailable: {e.Message}");
        }
    }

    public static bool IsKeyDown(Key k)
    {
        return InputManager.IsKeyDown(k);
    }

    public static void RequestDiscPath()
    {
        PopupManager.Open<DiscPickerPopup>();
    }

    public static void WaitForValidDisc()
    {
        var path = Runtime.StartupDiscPath ?? ConfigManager.Game.CdPath;
        Runtime.StartupDiscPath = null;
        if (_headless || _window == null)
        {
            if (Runtime.ValidateDisc(path) is { } error)
            {
                Console.Error.WriteLine($"[Disc] {error}");
                Environment.Exit(2);
            }
            ConfigManager.Game.CdPath = path;
            return;
        }

        while (StartupNoticePopup.NeedsAck)
            HandOverFrame();

        // The picker validates each candidate once, even when decoding takes
        // thousands of frames. Never poll a 700 MiB image in the render loop.
        var picker = PopupManager.Get<DiscPickerPopup>()!;
        GpuJobs.Run(() => picker.BeginStartup(path));
        while (picker.IsOpen) HandOverFrame();
        if (picker.Accepted) return;

        Runtime.Shutdown();
        Environment.Exit(0);
    }
    
    private static void HandOverFrame()
    {
        var closing = false;

        GpuJobs.Run(() =>
        {
            try
            {
                _window!.DoEvents();
            }
            catch
            {
            }

            if (ExitRequested || _window!.IsClosing)
            {
                closing = true;
                return;
            }

            InputManager.Poll();
            _window.DoRender();
        });

        if (!closing) return;

        Runtime.Shutdown();
        Environment.Exit(0);
    }

    private static void OnLoad()
    {
        DisplayModes.Initialize();
        var input = _window!.CreateInput();
        InputManager.Initialize(input);

        if (_pendingIcon is { } icon) Apply(icon);

        _gl = GL.GetApi(_window);
        _gl.ClearColor(0.08f, 0.08f, 0.08f, 1f);

        var fb = _window!.FramebufferSize;
        _gl.Viewport(0, 0, (uint)fb.X, (uint)fb.Y);
        _window.FramebufferResize += size => _gl?.Viewport(0, 0, (uint)size.X, (uint)size.Y);
        _displayTex = CreateTexture(_gl);

        Hle.GlVram.Scale = ConfigManager.View.RenderScale;
        _glBackend = (Hle.GlCore)Hle.GpuBackendFactory.Create(_gl,
            Hle.GpuBackendFactory.Parse(ConfigManager.View.GpuBackend));
        _glBackend.InitGl();
        Hle.GpuHle.Active = _glBackend.Ready;
        Hle.GpuHle.Backend = new Interp.InterpBackend(_glBackend);
        ApplySwapInterval();

        _imgui = new ImGuiController(_gl, _window, input, null, ConfigureImGui);

        PanelManager.Register(new OutputPanel());
        PopupManager.Register(new ModLoadingPopup());
        PopupManager.Register(new NoticePopup());
        PopupManager.Register(new CrashPopup());
        PopupManager.Register(new StartupNoticePopup());
        PopupManager.Register(new DiscPickerPopup());
    }

    private static void ConfigureImGui()
    {
        _dpiScale = QueryDpiScale();
        Console.WriteLine($"[Host] display scale: {_dpiScale:0.##}x");

        var io = ImGui.GetIO();
        io.ConfigWindowsMoveFromTitleBarOnly = true;
        io.FontGlobalScale = ConfigManager.View.UiScale;
        unsafe
        {
            io.NativePtr->IniFilename = null;
        }

        FontSet.Load(16f * _dpiScale);
        Localization.Load();
        Theme.Load();

        if (ConfigManager.View.Fullscreen) SetAutoIconify(false);
    }

    public static void SetVSync(bool on)
    {
        if (_window != null) _window.VSync = on;
        FrameClock.VSync = on;
        Interp.Interp.VSync = on;
        ApplySwapInterval();
        FrameClock.Resync();
    }
    
    public static void AdvanceFrame()
    {
        _glBackend?.AdvanceFrame();
    }
    
    public static void RefreshVSync()
    {
        ApplySwapInterval();
    }
    
    private static void ApplySwapInterval()
    {
        if (_headless || _window == null) return;
        
        var refresh = QueryRefreshRate();
        if (refresh > 0 && refresh != Interp.Interp.RefreshRate)
        {
            Interp.Interp.RefreshRate = refresh;
            Console.WriteLine($"[Host] monitor refresh: {refresh} hz");
        }
        
        var interval = Interp.Interp.VSync ? -1 : 0;
        if (!SetSwapInterval(interval)) interval = SetSwapInterval(1) ? 1 : 0;
        
        Console.WriteLine($"[Host] swap interval: {interval}" +
                          (interval == -1 ? " (adaptive)" : ""));
    }
    
    private static bool SetSwapInterval(int interval)
    {
        try
        {
            Silk.NET.GLFW.Glfw.GetApi().SwapInterval(interval);
            return true;
        }
        catch
        {
            return false;
        }
    }
    
    private static unsafe int QueryRefreshRate()
    {
        try
        {
            var glfw = Silk.NET.GLFW.Glfw.GetApi();
            var window = _window?.Native?.Glfw;
            var monitor = window is { } handle ? DisplayModes.CurrentMonitor(glfw, (Silk.NET.GLFW.WindowHandle*)handle) : null;
            if (monitor == null) monitor = glfw.GetPrimaryMonitor();
            if (monitor == null) return 0;
            
            var mode = glfw.GetVideoMode(monitor);
            if (mode == null) return 0;
            
            var rate = mode->RefreshRate;
            return rate is > 0 and <= 1000 ? rate : 0;
        }
        catch (Exception e)
        {
            Console.WriteLine($"[Host] cant read refresh rate: {e.Message}");
            return 0;
        }
    }

    private static void OnRender(double dt)
    {
        var gl = _gl!;
        _imgui!.Update((float)dt);

        gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        var fbDef = _window!.FramebufferSize;
        gl.Viewport(0, 0, (uint)fbDef.X, (uint)fbDef.Y);
        var clear = Theme.Background;
        gl.ClearColor(clear.X, clear.Y, clear.Z, 1f);
        gl.Clear(ClearBufferMask.ColorBufferBit);

        // An idle repaint has no new commands. Keep the completed texture
        // and its layout while the game changes display registers.
        var page = _scheduled?.DisplayPage;
        bool keepFrame = page is { W: <= 0 } ||
            (_scheduled == null && OutputPanel.TextureId != 0 && _glBackend is { Ready: true } &&
             Interp.Interp.Backend != null && Hle.Display.RacePageSize != default);
        if (!keepFrame && _gpu is { } gpu)
        {
            if (Hle.GpuHle.Active && _glBackend is { Ready: true } && (page.HasValue || gpu.DisplayEnabled))
            {
                var wf = _window!.FramebufferSize;
                var (tex, tw, th, aspect) = _glBackend.PresentDisplay(
                    page?.X ?? gpu.DisplayX, page?.Y ?? gpu.DisplayY,
                    page?.W ?? gpu.DisplayWidth, page?.H ?? gpu.DisplayHeight,
                    page?.Rgb24 ?? gpu.Display24Bit,
                    wf.X, wf.Y, _scheduled?.SceneAspect ?? 0);
                if (tex != 0) OutputPanel.SetTexture(tex, tw, th, aspect);
                gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
                gl.Viewport(0, 0, (uint)wf.X, (uint)wf.Y);
            }
            else
            {
                UploadDisplayTexture(gl, gpu);
            }
        }

        PanelManager.DrawPanels();
        PopupManager.Draw();
        DrawOverlay?.Invoke();
        gl.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        gl.Viewport(0, 0, (uint)fbDef.X, (uint)fbDef.Y);
        _imgui.Render();
        // DoRender swaps after this callback. Resolve the game image and HUD
        // before waiting, to keep their variable cost out of the swap interval.
        if (_scheduled is { } scheduled)
        {
            // Give the driver the complete frame while the CPU waits for
            // the deadline. Flush submits work without waiting on a fence.
            if (scheduled.SourceRate == Hle.FrameTiming.RaceHz && scheduled.PaceMs is > 0 and <= 5 &&
                Runtime.RemainingPresentMs > .4)
                gl.Flush();
            Runtime.BeforeSwap(scheduled);
        }
    }

    private static void OnClosing()
    {
        if (_closed) return;
        _closed = true;
        ConfigManager.SaveView(PanelManager.Panels);
        ConfigManager.SaveGame();
        PanelManager.Shutdown();
        PopupManager.Shutdown();
        _glBackend?.Dispose();
        _imgui?.Dispose();
        _gl?.DeleteTexture(_displayTex);
    }

    public static uint UploadPng(byte[] png)
    {
        try
        {
            var img = StbImageSharp.ImageResult.FromMemory(png, StbImageSharp.ColorComponents.RedGreenBlueAlpha);
            if (img == null || img.Width <= 0 || img.Height <= 0) return 0;

            int w = img.Width, h = img.Height;
            if (w == h) return UploadTexture(img.Data, w, h);

            var s = Math.Min(w, h);
            var ox = (w - s) / 2;
            var oy = (h - s) / 2;
            var square = new byte[s * s * 4];
            for (var y = 0; y < s; y++)
                Array.Copy(img.Data, ((oy + y) * w + ox) * 4, square, y * s * 4, s * 4);
            return UploadTexture(square, s, s);
        }
        catch
        {
            return 0;
        }
    }

    public static uint UploadTexture(byte[] rgba, int width, int height)
    {
        if (_gl == null || width <= 0 || height <= 0) return 0;
        var needed = width * height * 4;
        if (rgba.Length < needed) return 0;
        var tex = CreateTexture(_gl);
        _gl.BindTexture(TextureTarget.Texture2D, tex);
        _gl.TexImage2D<byte>(TextureTarget.Texture2D, 0, InternalFormat.Rgba,
            (uint)width, (uint)height, 0, PixelFormat.Rgba, PixelType.UnsignedByte, rgba.AsSpan(0, needed));
        return tex;
    }

    private static uint CreateTexture(GL gl)
    {
        var tex = gl.GenTexture();
        gl.BindTexture(TextureTarget.Texture2D, tex);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Nearest);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Nearest);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
        gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        return tex;
    }

    private static void UploadDisplayTexture(GL gl, Gpu gpu)
    {
        int w = gpu.DisplayWidth, h = gpu.DisplayHeight;
        if (!gpu.DisplayEnabled || w <= 0 || h <= 0) return;
        var needed = w * h * 3;
        if (_rgbDisplay.Length < needed) _rgbDisplay = new byte[needed];
        ConvertDisplay(gpu, w, h);
        gl.BindTexture(TextureTarget.Texture2D, _displayTex);
        gl.TexImage2D<byte>(TextureTarget.Texture2D, 0, InternalFormat.Rgb, (uint)w, (uint)h, 0,
            PixelFormat.Rgb, PixelType.UnsignedByte, _rgbDisplay.AsSpan(0, needed));
        OutputPanel.SetTexture(_displayTex, w, h);
    }

    private static void ConvertDisplay(Gpu gpu, int w, int h)
    {
        var vram = gpu.Vram;
        int dx = gpu.DisplayX, dy = gpu.DisplayY;
        var o = 0;
        if (gpu.Display24Bit)
            for (var y = 0; y < h; y++)
            {
                var lineByte = ((dy + y) * Gpu.VramWidth + dx) * 2;
                for (var x = 0; x < w; x++)
                {
                    var bo = lineByte + x * 3;
                    _rgbDisplay[o++] = VramByte(vram, bo);
                    _rgbDisplay[o++] = VramByte(vram, bo + 1);
                    _rgbDisplay[o++] = VramByte(vram, bo + 2);
                }
            }
        else
            for (var y = 0; y < h; y++)
            {
                var line = ((dy + y) & (Gpu.VramHeight - 1)) * Gpu.VramWidth;
                for (var x = 0; x < w; x++)
                {
                    var px = vram[line + ((dx + x) & (Gpu.VramWidth - 1))];
                    _rgbDisplay[o++] = (byte)((px & 0x1F) << 3);
                    _rgbDisplay[o++] = (byte)(((px >> 5) & 0x1F) << 3);
                    _rgbDisplay[o++] = (byte)(((px >> 10) & 0x1F) << 3);
                }
            }
    }

    private static byte VramByte(ushort[] vram, int byteOffset)
    {
        var idx = (byteOffset >> 1) & (Gpu.VramWidth * Gpu.VramHeight - 1);
        var w = vram[idx];
        return (byte)((byteOffset & 1) == 0 ? w & 0xFF : w >> 8);
    }
}
