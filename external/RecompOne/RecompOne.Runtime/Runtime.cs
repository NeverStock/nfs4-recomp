using RecompOne.Runtime.Context;
using RecompOne.Runtime.Events;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Memory;

namespace RecompOne.Runtime;

public enum RunMode
{
    Retail,
    Devkit
}

public sealed class HardResetSignal : Exception;

public static class Runtime
{
    public static CpuContext? Cpu { get; private set; }
    public static IMemory? Mem { get; private set; }
    public static Gpu? Gpu;
    public static Spu? Spu;
    public static Mdec? Mdec;
    public static Hardware.Timers? Timers;
    public static Cdrom.CdController? Cd;

    public static RunMode Mode { get; private set; } = RunMode.Retail;

    public static void SetMode(RunMode mode)
    {
        Mode = mode;
        //devkit vs retail, devkits reads from sim and has more ram
    }

    public static uint RamSize { get; internal set; } = MemoryMap.RetailRamSize;
    public static uint RamWordMask => (RamSize - 1) & ~3u;
    public static string CdPath => Config.ConfigManager.Game.CdPath;

    public static Func<string, string?>? DiscValidator;
    public static string? StartupDiscPath;
    public static string? DiscPrompt;

    public static string? ValidateDisc(string path)
    {
        try
        {
            return DiscValidator?.Invoke(path);
        }
        catch (Exception e)
        {
            return e.Message;
        }
    }

    public static Config.ViewConfig View => Config.ConfigManager.View;

    private static readonly List<Action<Config.ViewConfig>> _defaults = [];

    public static void Defaults(Action<Config.ViewConfig> apply)
    {
        _defaults.Add(apply);
    }

    internal static void ApplyDefaults()
    {
        foreach (var apply in _defaults) apply(Config.ConfigManager.View);
    }

    public static void SaveView()
    {
        Config.ConfigManager.SaveView(Host.Window.PanelManager.Panels);
    }

    public static Hardware.MemoryCard CardA = new("carda.sav") { Enabled = true };
    public static Hardware.MemoryCard CardB = new("cardb.sav") { Enabled = true };

    private static void LoadMemoryCards()
    {
        var g = Config.ConfigManager.Game;
        CardA = new MemoryCard(Fallback(g.CardAPath, "carda.sav")) { Enabled = g.CardAEnabled };
        CardB = new MemoryCard(Fallback(g.CardBPath, "cardb.sav")) { Enabled = g.CardBEnabled };

        static string Fallback(string path, string def)
        {
            return string.IsNullOrWhiteSpace(path) ? def : path;
        }
    }

    public static readonly RamLogger RamLog = new();
    public static readonly Dispatch.OverlayEventLog OverlayLog = new();

    private static bool _hostReady;

    public static void Initialize(string title)
    {
        if (!_hostReady)
        {
            _hostReady = true;
            Diagnostics.ConsoleMirror.Install();
            Host.GpuJobs.Run(() => HostWindow.Initialize(title));
            Audio.Initialize();
        }

        LoadMemoryCards();
        Audio.SetMasterVolume(Config.ConfigManager.Game.Muted ? 0f : Config.ConfigManager.Game.MasterVolume);
        if (Event.HasAnyListeners<RuntimeReadyEvent>()) Event.Dispatch(new RuntimeReadyEvent());
    }

    public static void WaitForValidDisc()
    {
        HostWindow.WaitForValidDisc();
    }

    public static string Title
    {
        get => HostWindow.Title;
        set => HostWindow.Title = value;
    }

    public static void SetTitle(string title)
    {
        HostWindow.SetTitle(title);
    }

    public static void SetIcon(byte[] data)
    {
        HostWindow.SetIcon(data);
    }

    public static void SetIcon(byte[] rgba, int width, int height)
    {
        HostWindow.SetIcon(rgba, width, height);
    }

    public static void ClearIcon()
    {
        HostWindow.ClearIcon();
    }

    public static void ShowNotice(string message)
    {
        Host.Window.NoticePopup.Show(message);
    }

    public static void SetStartupNotice(string message, string title = "common.notice",
        string ackKey = "StartupNoticeAck")
    {
        Host.Window.StartupNoticePopup.Set(message, title, ackKey);
    }

    public static void AddLanguages(string json)
    {
        Host.Window.Localization.Merge(json);
    }

    public static bool AddLanguages(System.Reflection.Assembly assembly, string resourceName)
    {
        return Host.Window.Localization.MergeEmbedded(assembly, resourceName);
    }

    public static void SetContext(CpuContext c, IMemory m)
    {
        Cpu = c;
        Mem = m;
    }

    private static volatile bool _hardResetPending;

    public static bool HardResetPending => _hardResetPending;

    public static void HardReset()
    {
        _hardResetPending = true;
    }

    private static void ResetForBoot()
    {
        Audio.Detach();

        Sdk.LibCd.Reset();
        Sdk.LibCdStream.Reset();
        Assets.Xa.XaRouter.Reset();
        Sdk.LibPad.Reset();
        Sdk.LibGpu.BeginNativeFrame();
        Dispatch.Dispatcher.Reset();
        Bios.BiosB.Reset();
        OverlayLog.Clear();

        Cpu = null;
        Mem = null;
        Gpu = null;
        Spu = null;
        Cd = null;

        if (Hle.GpuHle.Backend is { Ready: true } backend)
        {
            backend.FillRect(0, 0, Gpu.VramWidth, Gpu.VramHeight, 0);
            backend.Flush();
        }
    }

    private static volatile bool _gameDone;
    private static readonly System.Diagnostics.Stopwatch _presentWatch = System.Diagnostics.Stopwatch.StartNew();
    private static double _nextPresentMs;
    private static double _raceDelayMs, _racePeriodMs;
    internal static double RemainingPresentMs => _nextPresentMs > 0
        ? _nextPresentMs - _presentWatch.Elapsed.TotalMilliseconds : double.PositiveInfinity;
    
    public static void Run(Action boot)
    {
        Pgxp.PgxpGpu.Init();
        Host.GpuJobs.Claim();
        
        var thread = new Thread(() => RunGame(boot))
        {
            IsBackground = true,
            Name = "game"
        };
        
        thread.Start();
        
        while (!_gameDone || HostWindow.Ready && (Host.Window.CrashPopup.IsPending ||
                                                   Host.Window.PopupManager.Get<Host.Window.CrashPopup>()?.IsOpen == true))
            PresentLoop();
    }
    
    private static void RunGame(Action boot)
    {
        while (true)
            try
            {
                boot();
                break;
            }
            catch (HardResetSignal)
            {
                Console.WriteLine("[Runtime] hard reset, game restarting");
                ResetForBoot();
            }
            catch (Exception e)
            {
                Console.Error.WriteLine($"[Runtime] runtime has crashed: {e}");
                Host.GpuJobs.Run(() => Host.Window.CrashPopup.Report(e));
                break;
            }
        
        _gameDone = true;
    }
    
    private static double _idleMark;
    
    private static void IdleRedraw()
    {
        var now = FrameClock.Now;
        if (now - _idleMark < FrameClock.FrameMs) return;
        
        _idleMark = now;
        HostWindow.Compose(Gpu, false);
        Host.GpuJobs.Drain();
    }
    
    // Only the presentation thread updates these counters. Accumulate across
    // empty polls and zero-output ticks until the next actual buffer swap.
    internal struct PresentWork
    {
        public double Visibility, Jobs, Events, Acquire, Idle, Replay, Recycle;
    }
    internal static PresentWork OutputWork;

    private static void PresentLoop()
    {
        bool trace = Hle.GpuHle.TraceResolvedMaterials;
        double mark = trace ? _presentWatch.Elapsed.TotalMilliseconds : 0;
        void Measure(ref double total)
        {
            double now = _presentWatch.Elapsed.TotalMilliseconds;
            total += now - mark;
            mark = now;
        }

        SceneProbe.Collect();
        SceneProbe.Drain();
        if (trace) Measure(ref OutputWork.Visibility);
        Host.GpuJobs.Drain();
        if (trace) Measure(ref OutputWork.Jobs);
        
        if (!HostWindow.Ready)
        {
            SceneProbe.Collect(true);
            Thread.Sleep(1);
            return;
        }
        
        HostWindow.PumpEvents();
        
        if (trace) Measure(ref OutputWork.Events);
        var interp = Interp.Interp.Backend;

        if (interp == null || !interp.Acquire())
        {
            SceneProbe.Collect(true);
            if (_nextPresentMs <= 0 || _presentWatch.Elapsed.TotalMilliseconds - _nextPresentMs > 30)
                IdleRedraw();
            GpuJobs.WaitForWork();
            if (trace) Measure(ref OutputWork.Idle);
            return;
        }
        
        HostWindow.AdvanceFrame();
        
        if (trace) Measure(ref OutputWork.Acquire);
        var frames = interp.BeginPresent();
        
        for (var i = 0; i < frames; i++)
        {
            i = interp.DuePose(i);
            // Replacing the final scheduled pose by the tick endpoint saves
            // no draw and advances the camera too far at fractional rates.
            bool last = i + 1 < frames && !interp.Affordable(i);
            if (last) interp.ComposeEndpoint();
            else interp.Compose(i);
            HostWindow.ComposePaced(Gpu, interp);
            interp.CountPresentation();
            SceneProbe.Collect();
            if (trace)
            {
                OutputWork = default;
                mark = _presentWatch.Elapsed.TotalMilliseconds;
            }
            Host.GpuJobs.Drain();
            if (trace) Measure(ref OutputWork.Jobs);
            if (last) break;
        }
        
        if (frames == 0)
        {
            interp.Compose(0);
            if (trace) Measure(ref OutputWork.Replay);
        }
        
        interp.EndPresent();
        if (trace) Measure(ref OutputWork.Recycle);
        _idleMark = FrameClock.Now;
    }
    
    // Only the presentation thread owns this deadline.
    private static double _previousMenuDeadline;

    internal static void BeforeSwap(Interp.InterpBackend backend)
    {
        backend.Composed();
        // At an exact tick endpoint the window and visibility buffer are
        // complete. Reading after SwapBuffers can stall for another refresh.
        if (backend.EndpointReady && backend.PaceMs > 0 && backend.PaceMs < 1000.0 / Hle.FrameTiming.RaceHz &&
            SceneProbe.PendingFor(backend))
            SceneProbe.Drain();
        Pace(backend.PaceMs, backend.FirstDelayMs, backend);
        double deadline = Interrupts.Turbo ? 0 : backend.MenuDeadlineMs;
        double previous = _previousMenuDeadline;
        _previousMenuDeadline = deadline;
        if (deadline > 0)
        {
            // Both threads can wake late on the same tick. A publication just
            // across a field boundary then carries the next frame's deadline.
            // Present the ready frame now and retain the original clock phase
            // for its successor. Never shift the clock across a load or pause.
            double frame = FrameClock.FrameMs;
            double wait = deadline - FrameClock.Now;
            bool crossed = previous > 0 && Math.Abs(deadline - previous - 2 * frame) < .01
                && wait > frame * .5;
            if (!crossed && wait > 0 && wait <= frame)
            {
                // The timer can wake a few tenths of a millisecond late.
                if (wait > .65) TickWait.Delay(wait - .55);
                while (FrameClock.Now < deadline) Thread.SpinWait(32);
            }
        }
        backend.Paced();
    }

    private static void Pace(double intervalMs, double firstDelayMs, Interp.InterpBackend backend)
    {
        bool fastRace = backend is { SourceRate: Hle.FrameTiming.RaceHz } &&
                        intervalMs > 0 && intervalMs < 1000.0 / Hle.FrameTiming.RaceHz;
        if (!fastRace || intervalMs != _racePeriodMs || Interrupts.Turbo)
        {
            _raceDelayMs = 0;
            _racePeriodMs = fastRace ? intervalMs : 0;
        }
        if (Interrupts.Turbo || intervalMs <= 0)
        {
            // An unpaced menu frame must not leave an expired deadline in
            // the race clock. At 64 -> 60 Hz even one stale tick persists.
            _nextPresentMs = 0;
            return;
        }

        var now = _presentWatch.Elapsed.TotalMilliseconds;
        if (_nextPresentMs <= 0 || now - _nextPresentMs > 100 || _nextPresentMs - now > intervalMs + 2)
        {
            _raceDelayMs = 0;
            _nextPresentMs = now + firstDelayMs;
        }
        else if (fastRace)
            _nextPresentMs = backend.AlignRaceDeadline(_nextPresentMs, now, _raceDelayMs);
        else if (now - _nextPresentMs > Math.Min(4.0, intervalMs))
            _nextPresentMs = now; // A late frame is ready. Do not add another partial interval.
        
        var wait = _nextPresentMs - now;

        // The game can request flare visibility during this sleep. Never
        // shorten the normal swap deadline or wait for a request to arrive.
        const double reserve = Interp.InterpClock.ComposeReserveMs;
        if (backend is { FinalRacePose: true } && intervalMs < 1000.0 / Hle.FrameTiming.RaceHz && wait > 3.75 &&
            SceneProbe.PendingFor(backend))
        {
            SceneProbe.Drain();
            wait = RemainingPresentMs;
        }
        else if (wait > reserve && backend is { CanPrepareProbe: true })
        {
            if (wait > reserve + 1.5 && !SceneProbe.PendingFor(backend))
                TickWait.Delay(wait - reserve - .75);
            if (RemainingPresentMs >= reserve) backend.PrepareProbe();
            wait = RemainingPresentMs;
        }
        
        if (SceneProbe.InFlight && wait > .8)
        {
            TickWait.Delay(wait - .65);
            SceneProbe.Collect();
            wait = RemainingPresentMs;
        }
        // Windows can resume the high-resolution timer half a millisecond
        // late. Leave its last quantum to the existing deadline spin.
        double margin = fastRace && OperatingSystem.IsWindows() ? .60 : .15;
        if (wait > margin + .1) TickWait.Delay(wait - margin);
        while ((now = _presentWatch.Elapsed.TotalMilliseconds) < _nextPresentMs) Thread.SpinWait(32);

        _nextPresentMs = fastRace
            ? Interp.InterpClock.NextDeadline(_nextPresentMs, now, intervalMs, ref _raceDelayMs)
            : _nextPresentMs + intervalMs;
    }
    
    private static bool _presentedSinceVBlank;

    internal static bool TakeIdleVBlank()
    {
        var idle = !_presentedSinceVBlank;
        _presentedSinceVBlank = false;
        return idle;
    }

    internal static void RefreshPadsIdle(IMemory mem)
    {
        Bios.BiosB.RefreshPad(mem);
        Sdk.LibPad.Refresh(mem);
    }

    private static double _lastPublishMs;
    private const double StallPublishMs = 100.0;

    internal static void PublishIfStalled()
    {
        var backend = Interp.Interp.Backend;
        if (backend == null) return;
        var now = Interrupts.ClockMs;
        if (now - _lastPublishMs < StallPublishMs || !backend.HasPending) return;
        _lastPublishMs = now;
        backend.Publish();
    }

    public static void PresentFrame()
    {
        if (_hardResetPending)
        {
            _hardResetPending = false;
            throw new HardResetSignal();
        }

        _lastPublishMs = Interrupts.ClockMs;
        Interp.Interp.Backend?.Publish();
        
        Audio.Attach(Spu);
        FrameClock.MarkFrame();
        _presentedSinceVBlank = true;
        Sdk.LibCd.Tick();
        if (Cpu != null && Mem != null) Sdk.LibMcrd.Tick(Cpu, Mem);
        if (Mem != null)
        {
            Bios.BiosB.RefreshPad(Mem);
            Sdk.LibPad.Refresh(Mem);
        } //is this correct?

        Interrupts.Raise(0);
    }

    public static void DispatchIrq(int irq)
    {
        if (Cpu != null && Mem != null)
            Interrupts.Deliver(irq, Cpu, Mem);
    }

    public static void Shutdown()
    {
        Audio.Shutdown();
        HostWindow.Shutdown();
    }
}
