using System.Runtime.InteropServices;
using RecompOne.Runtime.Hle;

namespace RecompOne.Runtime.Interp;

public sealed class InterpBackend : IGpuBackend
{
    private readonly IGpuBackend _inner;
    private readonly InterpClock _clock = new();
    private MenuUploadBatch? _menuUploads;
    private readonly System.Diagnostics.Stopwatch _watch = System.Diagnostics.Stopwatch.StartNew();
    
    private double _frameStartMs;
    private bool _lastPose;
    private double _budgetMs;
    private double _renderedMs;
    private int _rendered;
    private int _source;
    private double _lastBeginMs;
    private double _sourceMs;
    private bool _resync;
    private readonly TransformInterp _transforms = new();
    
    // Only publication/recycling needs the producer lock. OpenGL replay can
    // run for an entire display interval without blocking the game thread.
    private readonly Lock _gate = new();
    private readonly Lock _queueLock = new();
    private int _skipped;
    private int _sampleCount, _sampleShown, _sampleMixed, _sampleSkipped, _sampleGroups, _sampleMatches;
    private double _sampleStart, _lastPresent;
    // Independent of the optional timing log and of complete sample windows.
    private double _lastSceneSwap;
    private double _lastSource, _sourceGap, _acquired, _composed, _paced;
    internal void Composed()
    {
        _composed = _watch.Elapsed.TotalMilliseconds;
        // The startup deadline is relative to acquisition, not the end
        // of HUD composition. Never charge the first scene's cost twice.
        if (_source == FrameTiming.RaceHz && FirstDelayMs > 0)
            FirstDelayMs = Math.Max(0, FirstDelayMs - (_composed - _acquired));
    }
    internal void Paced() => _paced = _watch.Elapsed.TotalMilliseconds;
    private static string FrontTrace = Environment.GetEnvironmentVariable("NFS4_FRONT_TRACE");
    private StreamWriter _frontLog;
    private int _frontSamples;

    // Opt-in. Record the actual window swaps as well as the originating
    // game frame. An interpolated UI frame can have several swaps.
    private void TraceFrontEnd(double now)
    {
        if (_current.Scenes.Count != 0 && _current.Scenes[0].Camera.Generation != 0) return;
        if (_frontLog == null)
        {
            _frontLog = new StreamWriter(FrontTrace);
            _frontLog.WriteLine("swap,publish,acquire,compose,pace,mode,tick,width,page,rate,skips,sectors,lba,drive,model,gc0,gc1,gc2");
        }
        _frontLog.WriteLine(FormattableString.Invariant(
            $"{now:F3},{_current.PublishedMs:F3},{_acquired:F3},{_composed:F3},{_paced:F3},{_current.FrontMode},{_current.FrontVBlank},{_current.MovieWidth},{_current.MoviePage},{_source},{_skipped},{_current.FrontSectors},{_current.FrontLba},{_current.FrontDrive},{_current.FrontModel},{GC.CollectionCount(0)},{GC.CollectionCount(1)},{GC.CollectionCount(2)}"));
        if ((++_frontSamples & 31) == 0 || _current.MovieWidth > 0 && _current.FrontMode != 0) _frontLog.Flush();
    }

    private int _intervalCount;
    private readonly double[] _intervals = new double[120 * InterpClock.MaxDisplayFrames];
    private bool _sampleEnabled => GpuHle.TraceResolvedMaterials && _current.Scenes.Count > 0;

    internal void CountPresentation()
    {
        double now = _watch.Elapsed.TotalMilliseconds;
        if (!string.IsNullOrEmpty(FrontTrace))
        {
            try { TraceFrontEnd(now); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
            {
                Console.Error.WriteLine($"[Front trace] {e.Message}");
                FrontTrace = null;
            }
        }
        _lastSceneSwap = _current.Scenes.Count > 0 ? now : 0;
        if (!_sampleEnabled) return;
        if (_lastPresent > 0 && _intervalCount < _intervals.Length)
        {
            double gap = now - _lastPresent;
            _intervals[_intervalCount++] = gap;
            if (gap > 1250.0 / Math.Max(1, Interp.EffectiveTarget))
            {
                Console.WriteLine(FormattableString.Invariant(
                    $"[Long frame] at {now:F2} gap {gap:F2} source {_sourceGap:F2} queued {_acquired - _current.PublishedMs:F2} before {_acquired - _lastPresent:F2} draw {_composed - Math.Max(_lastPresent, _acquired):F2} wait {_paced - _composed:F2} swap {now - _paced:F2} mix {_interpolating} skip {_skipped} gc {GC.CollectionCount(0)}"));
                var work = Runtime.OutputWork;
                Console.WriteLine(FormattableString.Invariant(
                    $"[Output phases] at {now:F2} visibility {work.Visibility:F2} jobs {work.Jobs:F2} events {work.Events:F2} acquire {work.Acquire:F2} idle {work.Idle:F2} replay {work.Replay:F2} recycle {work.Recycle:F2}"));
            }
        }
        _lastPresent = now;
        _sampleShown++;
        if (_preparedProbe || _interpolating && _lastWeight < 1f)
        {
            _sampleMixed++;
            _sampleGroups += _transforms.Groups;
            _sampleMatches += _transforms.Matched;
        }
    }
    private readonly Stack<FrameGraph> _free = new();
    
    private FrameGraph _recording = new();
    private readonly Queue<FrameGraph> _ready = new();
    private FrameGraph _current = new();
    private FrameGraph _previous = new();
    
    private readonly Dictionary<(int Serial, uint Owner, byte Part, float Scale), int> _groups = new();
    private readonly HashSet<(int Group, uint Material)> _materials = [];
    
    private bool _active;
    private bool _interpolating;
    private int _frames = 1;
    private float _lastWeight;
    private bool _preparedProbe;
    private bool _recentProbe;
    private int _probeReads, _earlyReads;
    private double _probeReadMs;
    
    public InterpBackend(IGpuBackend inner)
    {
        _inner = inner;
        _active = inner.Ready;
        Interp.Backend = this;
    }
    
    public bool Ready => _inner.Ready;
    public bool SupportsIndexedScenes => _inner.SupportsIndexedScenes;

    public void DrawIndexedScene(IndexedScene scene)
    {
        if (!_active)
        {
            try { _inner.DrawIndexedScene(scene); }
            finally { scene.Retire(); }
            return;
        }

        if (scene.Camera.Generation != 0) _recording.SceneAspect = Display.RaceAspect;
        _recording.Scenes.Add(scene);
        _recording.Add(GraphOp.IndexedScene, _recording.Scenes.Count - 1);
        if (scene.Camera.Generation == 0) _recording.Interpolatable = false;
    }
    
    public int SourceRate => _source;
    internal HleDispEnv? DisplayPage => _current.DisplayPage;
    internal float SceneAspect => _current.SceneAspect;
    
    public void SetDrawEnv(in HleDrawEnv env)
    {
        if (!_active)
        {
            _inner.SetDrawEnv(env);
            return;
        }
        if (_recording.Envs.Count > 0)
        {
            var last = _recording.Envs[^1];
            if (last.FitHud == env.FitHud && last.HorizontalAnchor == env.HorizontalAnchor && last.MenuModelFrame == env.MenuModelFrame &&
                last.ClipX0 == env.ClipX0 && last.ClipY0 == env.ClipY0 &&
                last.ClipX1 == env.ClipX1 && last.ClipY1 == env.ClipY1 &&
                last.TwMaskX == env.TwMaskX && last.TwMaskY == env.TwMaskY &&
                last.TwOffX == env.TwOffX && last.TwOffY == env.TwOffY &&
                last.SetMask == env.SetMask && last.CheckMask == env.CheckMask && last.Dither == env.Dither) return;
        }
        _recording.Envs.Add(env);
        _recording.Add(GraphOp.DrawEnv, _recording.Envs.Count - 1);
    }
    
    public void DrawTri(in HleVertex a, in HleVertex b, in HleVertex c, in PrimFlags f)
    {
        if (!_active)
        {
            _inner.DrawTri(in a, in b, in c, in f);
            return;
        }
        
        var offsetX = (float)(Runtime.Gpu?.DrawOffsetX ?? 0);
        var offsetY = (float)(Runtime.Gpu?.DrawOffsetY ?? 0);
        
        var slot = Group(in a, in b, in c);
        Mix(slot, in f, in a, in b, in c);
        if (f.LightKey != 0) _recording.Lights.Track(f.LightKey, GraphOp.Tri, _recording.Tris.Count);
        
        _recording.Tris.Add(new TriRecord
        {
            Transform = slot,
            A = Detach(in a, offsetX, offsetY),
            B = Detach(in b, offsetX, offsetY),
            C = Detach(in c, offsetX, offsetY),
            Flags = f,
            OffsetX = offsetX,
            OffsetY = offsetY
        });
        
        _recording.Add(GraphOp.Tri, _recording.Tris.Count - 1);
    }
    
    private void Mix(int slot, in PrimFlags f, in HleVertex a, in HleVertex b, in HleVertex c)
    {
        if (slot <= 0) return;
        
        var held = _recording.Transforms[slot - 1];
        var material = (uint)f.TPage | ((uint)f.Clut << 16);
        var key = (material ^ (f.Textured ? 0x9E3779B9u : 0u)) * 16777619u;
        if (_materials.Add((slot, key))) held.Key = unchecked(held.Key + key);
        held.Pages |= 1u << (int)(f.TPage & 0x1Fu);
        
        if (f.Textured)
        {
            held.U0 = MathF.Min(held.U0, MathF.Min(a.U, MathF.Min(b.U, c.U)));
            held.U1 = MathF.Max(held.U1, MathF.Max(a.U, MathF.Max(b.U, c.U)));
            held.V0 = MathF.Min(held.V0, MathF.Min(a.V, MathF.Min(b.V, c.V)));
            held.V1 = MathF.Max(held.V1, MathF.Max(a.V, MathF.Max(b.V, c.V)));
        }
        
        _recording.Transforms[slot - 1] = held;
    }
    
    private int Group(in HleVertex a, in HleVertex b, in HleVertex c)
    {
        var serial = a.Transform > 0 ? a.Transform : b.Transform > 0 ? b.Transform : c.Transform;
        if (serial <= 0 || a.Transform != serial || b.Transform != serial || c.Transform != serial) return 0;
        
        if (a.DepthOwner != b.DepthOwner || a.DepthOwner != c.DepthOwner ||
            a.ModelPart != b.ModelPart || a.ModelPart != c.ModelPart ||
            a.WorldDepthScale != b.WorldDepthScale || a.WorldDepthScale != c.WorldDepthScale) return 0;
        var groupKey = (serial, a.DepthOwner, a.ModelPart, a.WorldDepthScale);
        if (_groups.TryGetValue(groupKey, out var index))
        {
            var held = _recording.Transforms[index];
            held.Tris++;
            _recording.Transforms[index] = held;
            return index + 1;
        }
        
        Span<short> rotation = stackalloc short[9];
        Span<int> translation = stackalloc int[3];
        Span<int> view = stackalloc int[3];
        if (!Gte.Snapshot(serial, rotation, translation, view)) return 0;
        
        index = _recording.Transforms.Count;
        _recording.Transforms.Add(new TransformRecord
        {
            Serial = serial,
            DepthOwner = a.DepthOwner, ModelPart = a.ModelPart, WorldDepthScale = a.WorldDepthScale,
            R0 = rotation[0], R1 = rotation[1], R2 = rotation[2],
            R3 = rotation[3], R4 = rotation[4], R5 = rotation[5],
            R6 = rotation[6], R7 = rotation[7], R8 = rotation[8],
            TX = translation[0], TY = translation[1], TZ = translation[2],
            H = view[0], OFX = view[1], OFY = view[2],
            Tris = 1,
            Match = -1,
            U0 = float.MaxValue, U1 = float.MinValue,
            V0 = float.MaxValue, V1 = float.MinValue
        });
        
        _groups[groupKey] = index;
        return index + 1;
    }
    
    public void DrawRect(in HleRect r, in PrimFlags f)
    {
        if (!_active)
        {
            _inner.DrawRect(in r, in f);
            return;
        }
        var rec = new RectRecord { Rect = r, Flags = f };
        if (f.LightKey != 0)
        {
            rec.OffsetX = Runtime.Gpu?.DrawOffsetX ?? 0;
            rec.OffsetY = Runtime.Gpu?.DrawOffsetY ?? 0;
            _recording.Lights.Track(f.LightKey, GraphOp.Rect, _recording.Rects.Count);
        }
        _recording.Rects.Add(rec);
        _recording.Add(GraphOp.Rect, _recording.Rects.Count - 1);
    }
    
    public void DrawLine(in HleVertex a, in HleVertex b, in PrimFlags f)
    {
        if (!_active)
        {
            _inner.DrawLine(in a, in b, in f);
            return;
        }
        
        var rec = new LineRecord { A = a, B = b, Flags = f };
        if (f.LightKey != 0 || f.LampView != 0)
        {
            rec.OffsetX = Runtime.Gpu?.DrawOffsetX ?? 0;
            rec.OffsetY = Runtime.Gpu?.DrawOffsetY ?? 0;
            if (f.LightKey != 0) _recording.Lights.Track(f.LightKey, GraphOp.Line, _recording.Lines.Count);
        }
        _recording.Lines.Add(rec);
        _recording.Add(GraphOp.Line, _recording.Lines.Count - 1);
    }
    
    public void FillRect(int x, int y, int w, int h, ushort color15)
    {
        if (!_active)
        {
            _inner.FillRect(x, y, w, h, color15);
            return;
        }
        _recording.Fills.Add(new FillRecord { X = x, Y = y, W = w, H = h, Color = color15 });
        _recording.Add(GraphOp.Fill, _recording.Fills.Count - 1);
    }
    
    public void FillDisplayMargins(int x, int y, int w, int h, ushort color15)
    {
        if (!_active)
        {
            _inner.FillDisplayMargins(x, y, w, h, color15);
            return;
        }
        _recording.Fills.Add(new FillRecord { X = x, Y = y, W = w, H = h, Color = color15 });
        _recording.Add(GraphOp.DisplayMargins, _recording.Fills.Count - 1);
    }
    
    public void CopyVram(int sx, int sy, int dx, int dy, int w, int h)
    {
        if (!_active)
        {
            _inner.CopyVram(sx, sy, dx, dy, w, h);
            return;
        }
        _recording.Copies.Add(new CopyRecord { Sx = sx, Sy = sy, Dx = dx, Dy = dy, W = w, H = h });
        _recording.Add(GraphOp.CopyVram, _recording.Copies.Count - 1);
    }
    
    public void WriteVram(int x, int y, int w, int h, ReadOnlySpan<ushort> px)
    {
        if (!_active)
        {
            _inner.WriteVram(x, y, w, h, px);
            return;
        }
        var offset = _recording.AddPixels(px);
        _recording.Writes.Add(new WriteRecord { X = x, Y = y, W = w, H = h, Offset = offset, Length = px.Length });
        _recording.Add(GraphOp.WriteVram, _recording.Writes.Count - 1);
    }
    
    // The window already contains the final pose for this presentation.
    // Submit the exact offscreen endpoint while waiting for the swap. Leave
    // the blocking read and signalling in SceneProbe.Drain, after the swap.
    internal bool CanPrepareProbe => _source == FrameTiming.RaceHz && _interpolating && _lastPose &&
        _lastWeight < 1f && _recentProbe && _inner is GlCore { CanSubmitProbePass: true };

    internal void PrepareProbe()
    {
        if (!CanPrepareProbe || !SceneProbe.PendingFor(this)) return;
        ComposeEndpoint();
        ((GlCore)_inner).SubmitProbePass();
        _preparedProbe = true;
    }

    // Observation of a completed frame does not invalidate either source
    // graph. Keep both so that the next frame can still interpolate.
    internal bool CanWrapProbe => _inner is GlCore { HasVisibilityTransfer: true } && Interp.EffectiveTarget > FrameTiming.RaceHz;

    internal IVisibilityTransfer? ReadSceneRegion(int x, int y, int w, int h, Span<ushort> px)
    {
        _recentProbe = true;
        bool trace = _sampleEnabled;
        double start = trace ? _watch.Elapsed.TotalMilliseconds : 0;
        ComposeEndpoint();
        IVisibilityTransfer? transfer = null;
        if (_inner is GlCore gl && (_source == FrameTiming.RaceHz && Interp.EffectiveTarget > FrameTiming.RaceHz ||
            x + w > Gpu.VramWidth || y + h > Gpu.VramHeight))
            transfer = gl.ReadVisibility(x, y, w, h, px);
        else _inner.ReadVram(x, y, w, h, px);
        if (trace)
        {
            _probeReadMs += _watch.Elapsed.TotalMilliseconds - start;
            ++_probeReads;
            if (_preparedProbe) ++_earlyReads;
        }
        return transfer;
    }

    public void ReadVram(int x, int y, int w, int h, Span<ushort> px)
    {
        Settle();
        
        _inner.ReadVram(x, y, w, h, px);
    }
    
    public int RegisterImage(ReadOnlySpan<byte> rgba, int width, int height)
    {
        return _inner.RegisterImage(rgba, width, height);
    }
    
    public void Flush()
    {
        Settle();
        _inner.Flush();
    }
    
    public void Present(in HleDispEnv disp)
    {
        _inner.Present(in disp);
    }
    
    private const double StallMs = 100.0;
    
    public double PaceMs { get; private set; }
    internal double MenuDeadlineMs => PaceMs == 0 && _source == 60 && Interp.EffectiveTarget == 60
        ? _current.MenuDeadlineMs : 0;
    internal double FirstDelayMs { get; private set; }
    
    public bool HasPending
    {
        get
        {
            lock (_queueLock)
            {
                return _active && !_recording.IsEmpty;
            }
        }
    }

    internal void PublishShortRaceFrame()
    {
        // Called by the producer only, at a real change of display buffer.
        if (_active && _recording.Scenes.Count > 0 && _recording.Scenes[0].Camera.Generation != 0)
            Publish();
    }

    public void Publish()
    {
        if (!_active) return;
        // Queue the display registers with the commands that filled the page.
        // A masked display keeps the previous image, even if the producer
        // has already enabled the next screen by the time we present it.
        if (Runtime.Gpu is { } output && (Display.RacePageSize != default ||
            (_recording.SceneAspect > 0 && output.DisplayEnabled && !output.Display24Bit)))
            _recording.DisplayPage = output.DisplayEnabled ? new HleDispEnv {
                X = output.DisplayX, Y = output.DisplayY,
                W = output.DisplayWidth, H = output.DisplayHeight, Rgb24 = output.Display24Bit
            } : default(HleDispEnv);
        if (Runtime.Gpu is { DisplayEnabled: true, Display24Bit: true } gpu)
            _recording.CaptureMovie(gpu);

        // Prepare the texture and CLUT runs on the producer, before the
        // render thread sees the graph. Never coalesce across another op.
        if (!Display.RaceActive && _recording.MovieWidth == 0 &&
            _recording.Writes.Count >= MenuUploadBatch.Minimum)
        {
            (_menuUploads ??= new MenuUploadBatch()).Prepare(_recording);
            if (Display.MenuModelFrame) _menuUploads.CollectPages(_recording);
        }
        
        lock (_queueLock)
        {
            // Use the phase of this guest VBlank, not the previous swap.
            // The front-end thread continues preparing the next frame.
            // A late frame, stalled load or resumed window has no debt.
            _recording.MenuDeadlineMs = !Display.RaceActive &&
                _recording.MovieWidth == 0 && Sdk.LibEtc.PresentMode == 0 &&
                (_recording.Scenes.Count == 0 || _recording.Scenes[0].Camera.Generation == 0)
                ? Host.FrameClock.Due - 1.0 : 0;
            if (!string.IsNullOrEmpty(FrontTrace))
            {
                _recording.MoviePage = Runtime.Gpu?.DisplayY ?? 0;
                _recording.FrontMode = Sdk.LibEtc.PresentMode;
                _recording.FrontModel = Display.MenuModelFrame ? 1 : 0;
                _recording.FrontSectors = Sdk.LibCd.FrontDataSectors;
                _recording.FrontLba = Sdk.LibCd.CurrentLba;
                _recording.FrontDrive = Sdk.LibCd.ModeByte;
                _recording.FrontVBlank = Interrupts.VBlankCount;
            }
            _recording.PublishedMs = _watch.Elapsed.TotalMilliseconds;
            _ready.Enqueue(_recording);
            _recording = _free.Count > 0 ? _free.Pop() : new FrameGraph();
            _recording.Clear();
            _groups.Clear();
            _materials.Clear();
        }
        Host.GpuJobs.Wake();
    }
    
    public bool Acquire()
    {
        if (!_active) return false;
        
        int pending;
        lock (_queueLock)
        {
            pending = _ready.Count;
            // At 64 -> 60 Hz the next two ticks can both be ready when
            // there's a planned zero-output tick. Advance the clock for
            // each one instead of skipping past the next interpolation pair.
            // Also keep a pair separated by less than half a simulation
            // tick when the first is still fresh. Never build up a backlog.
            if (pending == 2 && !Interrupts.Turbo && _source == FrameTiming.RaceHz &&
                (Interp.EffectiveTarget is >= 50 and < FrameTiming.RaceHz ||
                 Interp.EffectiveTarget > FrameTiming.RaceHz &&
                 _watch.Elapsed.TotalMilliseconds - _ready.Peek().PublishedMs < 500.0 / FrameTiming.RaceHz) &&
                _ready.Peek().Scenes.Count != 0 && _ready.Peek().Scenes[0].Camera.Generation != 0)
                pending = 1;
        }
        if (pending == 0) return false;
        // Consume a bounded snapshot. A newly published frame belongs to the
        // next acquisition. Skipped frames can contain essential texture writes.
        for (int i = 0; i < pending; i++)
        {
            FrameGraph next;
            lock (_queueLock) next = _ready.Dequeue();
            if (i + 1 < pending)
            {
                _resync = true;
                ++_skipped;
                Replay(next, null, 1f);
            }
            Recycle(_previous);
            _previous = _current;
            _current = next;
        }
        _lastWeight = 0f;
        return true;
    }

    private void Recycle(FrameGraph graph)
    {
        graph.Clear();
        lock (_queueLock) _free.Push(graph);
    }

    public int BeginPresent()
    {
        _preparedProbe = false;
        if (!_active) return 1;
        
        // Race scenes are published on the game's 64 Hz timer. VSync
        // history belongs to movies and menus and can be stale in a race.
        bool race = _current.Scenes.Count > 0 && _current.Scenes[0].Camera.Generation != 0;
        _source = race ? FrameTiming.RaceHz : VideoRate.Rate;
        if (_sampleEnabled && _sampleCount == 0)
            _sampleStart = _lastPresent > 0 ? _lastPresent : _watch.Elapsed.TotalMilliseconds;
        
        var now = _watch.Elapsed.TotalMilliseconds;
        _acquired = now;
        _sourceGap = _current.PublishedMs - _lastSource;
        _lastSource = _current.PublishedMs;
        var gap = _lastBeginMs > 0.0 ? now - _lastBeginMs : 0.0;
        _lastBeginMs = now;
        
        if (gap > StallMs)
        {
            _resync = true;
            _sourceMs = _source > 0 ? 1000.0 / _source : 0.0;
        }
        else if (gap > 0.0) _sourceMs = _sourceMs > 0.0 ? _sourceMs * 0.75 + gap * 0.25 : gap;
        
        bool scheduled = race && Interp.EffectiveTarget >= 50 && !Interrupts.Turbo;
        bool cut = _resync;
        if (_resync && (!scheduled || gap > StallMs))
        {
            _resync = false;
            _clock.Reset();
            _interpolating = false;
            _budgetMs = 0.0;
            PaceMs = 0.0;
            _frameStartMs = now;
            _rendered = 0;
            _renderedMs = 0.0;
            return 1;
        }
        
        _resync = false;
        var frames = _clock.Advance(_source, Interp.EffectiveTarget);
        if (scheduled && frames == 0)
        {
            lock (_queueLock)
            {
                // Use publication time. The host may have been pacing the
                // previous swap when this sample became available.
                double lead = Runtime.RemainingPresentMs + (_watch.Elapsed.TotalMilliseconds - _current.PublishedMs);
                if (double.IsPositiveInfinity(lead) && _lastSceneSwap > 0)
                    lead = InterpClock.FirstBudget(1000.0 / Interp.EffectiveTarget,
                        Math.Max(0, _current.PublishedMs - _lastSceneSwap), lead);
                if (_ready.Count == 0 && _clock.RecoverLateSkip(lead))
                    frames = 1;
            }
        }
        
        _budgetMs = _sourceMs > 0.0 ? _sourceMs : _source > 0 ? 1000.0 / _source : 0.0;
        
        var target = Interp.EffectiveTarget;
        // Align a new presentation train with the first sample's position
        // within the source interval, even after a camera cut or a stall.
        // Budget from publication, including time already spent queued.
        double reserve = target < _source ? InterpClock.ComposeReserveMs : 2.0;
        FirstDelayMs = scheduled && frames > 0
            ? Math.Max(0, _clock.Weights(frames)[0] * 1000.0 / _source + reserve - (now - _current.PublishedMs)) : 0;
        PaceMs = (scheduled || frames > 1 && !race) && target > 0 ? 1000.0 / target : 0.0;
        if (scheduled && _lastSceneSwap > 0)
            FirstDelayMs = InterpClock.FirstBudget(PaceMs, now - _lastSceneSwap, FirstDelayMs);
        _frameStartMs = _watch.Elapsed.TotalMilliseconds;
        _rendered = 0;
        _renderedMs = 0.0;
        
        lock (_gate)
        {
            _interpolating = !cut && (scheduled || !race && frames > 1) && frames > 0 && _current.Interpolatable && _previous.Interpolatable &&
                             !_current.IsEmpty && (_previous.Tris.Count > 0 || _previous.Scenes.Count > 0) &&
                             CompatibleViews();
            
            if (!_interpolating)
            {
                // A cut disables blending. Keep the display deadline independent
                // from camera compatibility and synchronous readbacks.
                return scheduled && frames == 0 ? 0 : 1;
            }
            
            _frames = frames;
            Hle.GpuHle.Hold();
            Prepare();
            
        }
        
        return frames;
    }
    
    private bool CompatibleViews()
    {
        if (_current.Scenes.Count != _previous.Scenes.Count) return false;
        for (int i = 0; i < _current.Scenes.Count; i++)
            if (!_current.Scenes[i].CanBlend(_previous.Scenes[i])) return false;
        return true;
    }

    private void Prepare()
    {
        _transforms.Match(_current, _previous);
    }
    
    public void Compose(int index)
    {
        if (!_active) return;
        _lastPose = index + 1 == _frames;
        
        var start = _watch.Elapsed.TotalMilliseconds;
        
        lock (_gate)
        {
            if (_current.IsEmpty) return;
            var weight = _interpolating && index >= 0 && index < _frames ? _clock.Weights(_frames)[index] : 1f;
            // Event selection draws the old trophy, then replaces its atlas and
            // palette for the next tick. Replaying that draw would sample the
            // new data with the old UVs. With no motion to interpolate, render
            // once and present the completed surface at every scheduled swap.
            if (_current.Scenes.Count == 0 && _current.Ops[^1] == GraphOp.WriteVram &&
                _current.Transforms.Count == 0 && _current.Lights.IsEmpty)
            {
                if (_lastWeight >= 1f) return;
                weight = 1f;
            }
            weight = Math.Max(weight, _lastWeight);
            if (_interpolating && weight < 1f) _transforms.Build(_current, _previous, weight);

            Replay(_current, _interpolating ? _previous : null, weight);
            _lastWeight = weight;
        }

        _renderedMs += _watch.Elapsed.TotalMilliseconds - start;
        _rendered++;
    }
    
    public void ComposeEndpoint()
    {
        if (!_active) return;
        lock (_gate)
        {
            if (_current.IsEmpty || _lastWeight >= 1f) return;
            Replay(_current, null, 1f);
            _lastWeight = 1f;
            _interpolating = false;
        }
    }

    internal int DuePose(int index)
    {
        if (_source != FrameTiming.RaceHz || !_interpolating || PaceMs <= 0 || _frames < 3) return index;
        // Include time spent waiting behind the preceding swap. At lower
        // rates preserve the fractional schedule relative to acquisition.
        double start = _frames >= 4 ? _current.PublishedMs : _frameStartMs;
        return InterpClock.DuePose(index, _frames, _watch.Elapsed.TotalMilliseconds - start, PaceMs);
    }

    internal double AlignRaceDeadline(double deadline, double now, double debt)
    {
        // At 64 -> 120 Hz the cadence is one single pose followed by
        // seven pairs. Skipping pairs leaves the clock uncorrected and
        // can starve the next early pose once every eight ticks.
        if (_rendered != 1 || !_interpolating || _frames < 2 || _lastWeight >= 1 || _skipped != 0)
            return deadline;
        double age = _watch.Elapsed.TotalMilliseconds - _current.PublishedMs + (deadline - now);
        return InterpClock.AlignFirstPose(deadline, PaceMs, debt, age, _lastWeight);
    }

    public bool Affordable(int index)
    {
        if (!_active || !_interpolating || index == 0 || _budgetMs <= 0.0) return true;
        if (_rendered == 0) return true;
        if (_current.Scenes.Count > 0)
        {
            // Jitter in the producer interval alone is not a missed deadline.
            // Only fall back to the endpoint when another frame is queued.
            lock (_queueLock) if (_ready.Count == 0) return true;
        }
        
        var elapsed = _watch.Elapsed.TotalMilliseconds - _frameStartMs;
        return elapsed + _renderedMs / _rendered <= _budgetMs;
    }

    internal bool EndpointReady => _source == FrameTiming.RaceHz && _lastWeight >= 1f && _inner is GlCore;
    internal bool FinalRacePose => _source == FrameTiming.RaceHz && _lastPose && _interpolating && _inner is GlCore;
    
    public void EndPresent()
    {
        _recentProbe = false;
        if (_sampleEnabled)
        {
            _sampleSkipped += _skipped;
            if (++_sampleCount == 120)
            {
                double elapsed = _lastPresent - _sampleStart;
                Array.Sort(_intervals, 0, _intervalCount);
                double Quantile(double p) => _intervalCount > 0 ? _intervals[(int)Math.Ceiling(p * _intervalCount) - 1] : 0;
                Console.WriteLine(FormattableString.Invariant(
                    $"[Race timing] sources {_sampleCount}, shown {_sampleShown}, intermediate {_sampleMixed}, skipped {_sampleSkipped}, matched {_sampleMatches}/{_sampleGroups}, elapsed {elapsed:F2} ms, target {Interp.EffectiveTarget}, p95 {Quantile(.95):F2}, p99 {Quantile(.99):F2}, max {Quantile(1):F2}"));
                if (_probeReads > 0)
                    Console.WriteLine(FormattableString.Invariant(
                        $"[Race probes] samples {_probeReads}, prepared {_earlyReads}, post-swap total {_probeReadMs:F3} ms"));
                _probeReads = _earlyReads = 0;
                _probeReadMs = 0;
                _intervalCount = 0;
                _sampleCount = _sampleShown = _sampleMixed = _sampleSkipped = _sampleMatches = _sampleGroups = 0;
            }
        }
        else if (_lastPresent > 0)
        {
            _probeReads = _earlyReads = 0;
            _probeReadMs = 0;
            _lastPresent = 0;
            _intervalCount = _sampleCount = _sampleShown = _sampleMixed = _sampleSkipped = _sampleMatches = _sampleGroups = 0;
        }
        _skipped = 0;
        Hle.GpuHle.Release();
        Begin();
    }
    
    private void Begin()
    {
        var wanted = _inner.Ready;
        if (wanted == _active) return;
        
        _active = wanted;
        _lastSceneSwap = 0;
        _clock.Reset();
        lock (_queueLock)
            while (_ready.Count > 0) Recycle(_ready.Dequeue());
        _recording.Clear();
        _groups.Clear();
        _materials.Clear();
        _current.Clear();
        _previous.Clear();
    }
    
    private void Settle()
    {
        if (!_active) return;
        
        lock (_gate)
        {
            if (_current.IsEmpty) return;
            
            if (_lastWeight < 1f) Replay(_current, null, 1f);
            _current.Clear();
            _current.Interpolatable = false;
            _lastWeight = 1f;
            _interpolating = false;
            _resync = true;
        }
    }
    
    private void Replay(FrameGraph graph, FrameGraph? previous, float weight)
    {
        // A sky or lamp pass can precede the indexed geometry for its view.
        for (int j = 0; j < graph.Scenes.Count; ++j)
            graph.Scenes[j].Pose(previous?.Scenes[j], weight);
        _inner.BeginScene();
        if (_inner is GlCore core) core.PrimeUpscaler(graph.Scenes.Count == 1 ? graph.Scenes[0] : null);
        _inner.SetMovieFrame(graph.MovieWidth, graph.MovieHeight,
            graph.MoviePixels.AsSpan(0, graph.MovieWidth * graph.MovieHeight * 3));
        var pixels = CollectionsMarshal.AsSpan(graph.Pixels);
        var ops = CollectionsMarshal.AsSpan(graph.Ops);
        var slots = CollectionsMarshal.AsSpan(graph.Slots);
        var envs = CollectionsMarshal.AsSpan(graph.Envs);
        var rects = CollectionsMarshal.AsSpan(graph.Rects);
        var fills = CollectionsMarshal.AsSpan(graph.Fills);
        var copies = CollectionsMarshal.AsSpan(graph.Copies);
        var writes = CollectionsMarshal.AsSpan(graph.Writes);
        
        for (var i = 0; i < ops.Length; i++)
        {
            if (i == graph.MenuPageStart && _inner is GlCore gl)
                gl.PrepareMenuPages(CollectionsMarshal.AsSpan(graph.MenuPages));
            var slot = slots[i];

            switch (ops[i])
            {
                case GraphOp.DrawEnv:
                    _inner.SetDrawEnv(envs[slot]);
                    break;
                
                case GraphOp.Tri:
                    ReplayTri(graph, previous, slot, weight);
                    break;
                case GraphOp.IndexedScene:
                    var scene = graph.Scenes[slot];
                    _inner.DrawIndexedScene(scene);
                    break;
                case GraphOp.Rect:
                {
                    ref var rect = ref rects[slot];
                    if (rect.Flags.LightKey != 0 && weight < 1 && previous != null)
                    {
                        var star = LightMotion.Star(in rect, previous, weight);
                        _inner.DrawRect(in star, in rect.Flags);
                    }
                    else _inner.DrawRect(in rect.Rect, in rect.Flags);
                    break;
                }
                case GraphOp.Line:
                {
                    var line = graph.Lines[slot];
                    if (weight < 1 && previous != null && (line.Flags.LampView != 0 || line.Flags.LightKey != 0))
                        LightMotion.Line(ref line, graph, previous, weight);
                    _inner.DrawLine(in line.A, in line.B, in line.Flags);
                    break;
                }
                case GraphOp.Fill:
                {
                    ref var fill = ref fills[slot];
                    _inner.FillRect(fill.X, fill.Y, fill.W, fill.H, fill.Color);
                    break;
                }
                case GraphOp.DisplayMargins:
                {
                    ref var margin = ref fills[slot];
                    _inner.FillDisplayMargins(margin.X, margin.Y, margin.W, margin.H, margin.Color);
                    break;
                }
                case GraphOp.CopyVram:
                {
                    ref var copy = ref copies[slot];
                    _inner.CopyVram(copy.Sx, copy.Sy, copy.Dx, copy.Dy, copy.W, copy.H);
                    break;
                }
                case GraphOp.WriteVram:
                {
                    ref var write = ref writes[slot];
                    _inner.WriteVram(write.X, write.Y, write.W, write.H, pixels.Slice(write.Offset, write.Length));
                    break;
                }
            }
        }
    }
    
    private void ReplayTri(FrameGraph graph, FrameGraph? previous, int slot, float weight)
    {
        var tri = graph.Tris[slot];
        
        if (previous == null || weight >= 1f)
        {
            Emit(in tri, in tri.A, in tri.B, in tri.C);
            return;
        }
        
        if (tri.Flags.LampView != 0 || tri.Flags.LightKey != 0)
        {
            LightMotion.Triangle(ref tri, graph, previous, weight);
            Emit(in tri, in tri.A, in tri.B, in tri.C);
            return;
        }

        if (tri.Transform > 0 &&  _transforms.Warp(tri.Transform, in tri.A, in tri.B, in tri.C, out var wa, out var wb, out var wc))
        {
            Emit(in tri, in wa, in wb, in wc);
            return;
        }
        
        Emit(in tri, in tri.A, in tri.B, in tri.C);
    }
    
    private void Emit(in TriRecord tri, in HleVertex a, in HleVertex b, in HleVertex c)
    {
        var va = Attach(in a, tri.OffsetX, tri.OffsetY);
        var vb = Attach(in b, tri.OffsetX, tri.OffsetY);
        var vc = Attach(in c, tri.OffsetX, tri.OffsetY);
        
        _inner.DrawTri(in va, in vb, in vc, in tri.Flags); //send interpolated tri to backend
    }
    
    private static HleVertex Detach(in HleVertex v, float offsetX, float offsetY)
    {
        var d = v;
        d.X -= offsetX;
        d.Y -= offsetY;
        return d;
    }
    
    private static HleVertex Attach(in HleVertex v, float offsetX, float offsetY)
    {
        var a = v;
        a.X += offsetX;
        a.Y += offsetY;
        return a;
    }
    
    private static bool HasDepth(in TriRecord from, in TriRecord to)
    {
        return from.A.HasGteZ && from.B.HasGteZ && from.C.HasGteZ && to.A.HasGteZ && to.B.HasGteZ && to.C.HasGteZ;
    }
}
